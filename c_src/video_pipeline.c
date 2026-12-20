#define _POSIX_C_SOURCE 200809L
#include "video_pipeline.h"
#include "adb_monitor.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SX_SDL_INIT_VIDEO 0x00000020u
#define SX_SDL_WINDOWPOS_CENTERED 0x2FFF0000u
#define SX_SDL_WINDOW_SHOWN 0x00000004u
#define SX_SDL_WINDOW_RESIZABLE 0x00000020u
#define SX_SDL_RENDERER_ACCELERATED 0x00000002u
#define SX_SDL_PIXELFORMAT_ABGR8888 0x16762004u
#define SX_SDL_TEXTUREACCESS_STREAMING 1

#define SX_SDL_QUIT 0x100u
#define SX_SDL_KEYDOWN 0x300u
#define SX_SDL_KEYUP 0x301u
#define SX_SDL_MOUSEMOTION 0x400u
#define SX_SDL_MOUSEBUTTONDOWN 0x401u
#define SX_SDL_MOUSEBUTTONUP 0x402u

typedef struct {
    void *lib;
    int (*Init)(uint32_t flags);
    void (*Quit)(void);
    void *(*CreateWindow)(const char *title, int x, int y, int w, int h, uint32_t flags);
    void (*DestroyWindow)(void *win);
    void (*GetWindowSize)(void *win, int *w, int *h);
    void *(*CreateRenderer)(void *win, int index, uint32_t flags);
    void (*DestroyRenderer)(void *ren);
    void *(*CreateTexture)(void *ren, uint32_t fmt, int access, int w, int h);
    void (*DestroyTexture)(void *tex);
    int (*UpdateTexture)(void *tex, const void *rect, const void *pixels, int pitch);
    int (*RenderClear)(void *ren);
    int (*RenderCopy)(void *ren, void *tex, const void *srcrect, const void *dstrect);
    void (*RenderPresent)(void *ren);
    int (*PollEvent)(void *event);
    const char *(*GetKeyName)(int32_t key);
    int (*SetRelativeMouseMode)(int enabled);
} Sdl2Api;

static bool load_sdl2(Sdl2Api *s) {
    memset(s, 0, sizeof(*s));
    s->lib = dlopen("libSDL2-2.0.so.0", RTLD_LAZY);
    if (!s->lib) s->lib = dlopen("libSDL2.so", RTLD_LAZY);
    if (!s->lib) return false;

    s->Init = (int (*)(uint32_t))dlsym(s->lib, "SDL_Init");
    s->Quit = (void (*)(void))dlsym(s->lib, "SDL_Quit");
    s->CreateWindow = (void *(*)(const char *, int, int, int, int, uint32_t))dlsym(s->lib, "SDL_CreateWindow");
    s->DestroyWindow = (void (*)(void *))dlsym(s->lib, "SDL_DestroyWindow");
    s->GetWindowSize = (void (*)(void *, int *, int *))dlsym(s->lib, "SDL_GetWindowSize");
    s->CreateRenderer = (void *(*)(void *, int, uint32_t))dlsym(s->lib, "SDL_CreateRenderer");
    s->DestroyRenderer = (void (*)(void *))dlsym(s->lib, "SDL_DestroyRenderer");
    s->CreateTexture = (void *(*)(void *, uint32_t, int, int, int))dlsym(s->lib, "SDL_CreateTexture");
    s->DestroyTexture = (void (*)(void *))dlsym(s->lib, "SDL_DestroyTexture");
    s->UpdateTexture = (int (*)(void *, const void *, const void *, int))dlsym(s->lib, "SDL_UpdateTexture");
    s->RenderClear = (int (*)(void *))dlsym(s->lib, "SDL_RenderClear");
    s->RenderCopy = (int (*)(void *, void *, const void *, const void *))dlsym(s->lib, "SDL_RenderCopy");
    s->RenderPresent = (void (*)(void *))dlsym(s->lib, "SDL_RenderPresent");
    s->PollEvent = (int (*)(void *))dlsym(s->lib, "SDL_PollEvent");
    s->GetKeyName = (const char *(*)(int32_t))dlsym(s->lib, "SDL_GetKeyName");
    s->SetRelativeMouseMode = (int (*)(int))dlsym(s->lib, "SDL_SetRelativeMouseMode");

    return s->Init && s->Quit && s->CreateWindow && s->CreateRenderer &&
           s->CreateTexture && s->UpdateTexture && s->RenderCopy &&
           s->RenderPresent && s->PollEvent && s->GetKeyName;
}

bool sx_video_pipeline_available(char *out_reason, size_t reason_size) {
    char ff_path[SX_MAX_PATH];
    if (!sx_find_in_path("ffmpeg", ff_path, sizeof(ff_path))) {
        if (out_reason) {
            snprintf(out_reason, reason_size,
                     "No se encontro 'ffmpeg' en PATH para decodificar H264/H265 en pipeline nativo.");
        }
        return false;
    }

    void *sdl = dlopen("libSDL2-2.0.so.0", RTLD_LAZY);
    if (!sdl) sdl = dlopen("libSDL2.so", RTLD_LAZY);
    if (!sdl) {
        if (out_reason) {
            snprintf(out_reason, reason_size,
                     "No se encontro 'libSDL2-2.0.so.0' en el sistema para ventana nativa.");
        }
        return false;
    }
    dlclose(sdl);
    if (out_reason) snprintf(out_reason, reason_size, "ffmpeg + SDL2 listos.");
    return true;
}

typedef struct {
    ScrcpySession *sess;
    int to_ffmpeg_fd;
    volatile bool stop;
} SocketPumpArgs;

static bool write_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

static void *socket_to_ffmpeg_pump(void *arg) {
    SocketPumpArgs *p = (SocketPumpArgs *)arg;
    size_t cap = 4 * 1024 * 1024;
    uint8_t *pkt = (uint8_t *)malloc(cap);
    if (!pkt) return NULL;

    while (!p->stop) {
        uint64_t pts = 0;
        int len = sx_scrcpy_read_video_packet(p->sess, pkt, cap, &pts);
        if (len <= 0) break;
        if (!write_all_fd(p->to_ffmpeg_fd, pkt, (size_t)len)) break;
    }

    free(pkt);
    close(p->to_ffmpeg_fd);
    return NULL;
}

static bool read_exact_nonblock_check(int fd, uint8_t *dst, size_t len, volatile bool *stop_flag) {
    size_t got = 0;
    while (got < len && !(*stop_flag)) {
        ssize_t n = read(fd, dst + got, len - got);
        if (n > 0) {
            got += (size_t)n;
        } else if (n == 0) {
            return false;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct timespec ts = {0, 1000000};
                nanosleep(&ts, NULL);
                continue;
            }
            return false;
        }
    }
    return got == len;
}

static void normalize_sdl_key(const char *sdl_name, char *out, size_t out_size) {
    if (!sdl_name) {
        out[0] = '\0';
        return;
    }
    if (strcasecmp(sdl_name, "Left Shift") == 0 || strcasecmp(sdl_name, "Right Shift") == 0) {
        sx_safe_strcpy(out, out_size, "SHIFT");
    } else if (strcasecmp(sdl_name, "Left Ctrl") == 0 || strcasecmp(sdl_name, "Right Ctrl") == 0) {
        sx_safe_strcpy(out, out_size, "CTRL");
    } else if (strcasecmp(sdl_name, "Left Alt") == 0 || strcasecmp(sdl_name, "Right Alt") == 0) {
        sx_safe_strcpy(out, out_size, "ALT");
    } else if (strcasecmp(sdl_name, "Return") == 0) {
        sx_safe_strcpy(out, out_size, "ENTER");
    } else {
        sx_safe_strcpy(out, out_size, sdl_name);
    }
}

int sx_video_pipeline_run(ScrcpySession *sess, XessContext *xess,
                          KeymapState *km, const LauncherConfig *cfg) {
    Sdl2Api sdl;
    if (!load_sdl2(&sdl)) return 1;

    char ff_path[SX_MAX_PATH];
    if (!sx_find_in_path("ffmpeg", ff_path, sizeof(ff_path))) {
        dlclose(sdl.lib);
        return 1;
    }

    int in_w = sess->screen_w;
    int in_h = sess->screen_h;

    int in_pipe[2], out_pipe[2];
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
        dlclose(sdl.lib);
        return 1;
    }

    pid_t ff_pid = fork();
    if (ff_pid < 0) {
        dlclose(sdl.lib);
        return 1;
    }
    if (ff_pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);

        char size_arg[32];
        snprintf(size_arg, sizeof(size_arg), "%dx%d", in_w, in_h);
        const char *fmt = (cfg && strcmp(cfg->video_codec, "h265") == 0) ? "hevc" : "h264";
        execl(ff_path, ff_path,
              "-loglevel", "error",
              "-fflags", "nobuffer",
              "-flags", "low_delay",
              "-f", fmt,
              "-i", "pipe:0",
              "-f", "rawvideo",
              "-pix_fmt", "rgba",
              "-s", size_arg,
              "pipe:1",
              (char *)NULL);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    int out_flags = fcntl(out_pipe[0], F_GETFL, 0);
    fcntl(out_pipe[0], F_SETFL, out_flags | O_NONBLOCK);

    if (sdl.Init(SX_SDL_INIT_VIDEO) != 0) {
        close(in_pipe[1]);
        close(out_pipe[0]);
        kill(ff_pid, SIGTERM);
        waitpid(ff_pid, NULL, 0);
        dlclose(sdl.lib);
        return 1;
    }

    int win_w = xess->output_width;
    int win_h = xess->output_height;
    if (win_w > 1280) {
        float r = 1280.0f / (float)win_w;
        win_w = 1280;
        win_h = (int)((float)win_h * r);
    }
    if (win_h > 900) {
        float r = 900.0f / (float)win_h;
        win_h = 900;
        win_w = (int)((float)win_w * r);
    }

    char title[512];
    snprintf(title, sizeof(title), "scrcpy [%s] - %s",
             sess->device_name[0] ? sess->device_name : sess->serial,
             xess->backend_summary);

    void *win = sdl.CreateWindow(title, SX_SDL_WINDOWPOS_CENTERED, SX_SDL_WINDOWPOS_CENTERED,
                                 win_w, win_h, SX_SDL_WINDOW_SHOWN | SX_SDL_WINDOW_RESIZABLE);
    void *ren = win ? sdl.CreateRenderer(win, -1, SX_SDL_RENDERER_ACCELERATED) : NULL;
    void *tex = ren ? sdl.CreateTexture(ren, SX_SDL_PIXELFORMAT_ABGR8888, SX_SDL_TEXTUREACCESS_STREAMING,
                                        xess->output_width, xess->output_height) : NULL;

    if (!win || !ren || !tex) {
        if (tex) sdl.DestroyTexture(tex);
        if (ren) sdl.DestroyRenderer(ren);
        if (win) sdl.DestroyWindow(win);
        sdl.Quit();
        close(in_pipe[1]);
        close(out_pipe[0]);
        kill(ff_pid, SIGTERM);
        waitpid(ff_pid, NULL, 0);
        dlclose(sdl.lib);
        return 1;
    }

    SocketPumpArgs pump_args = {sess, in_pipe[1], false};
    pthread_t pump_tid;
    pthread_create(&pump_tid, NULL, socket_to_ffmpeg_pump, &pump_args);

    size_t in_bytes = (size_t)in_w * (size_t)in_h * 4;
    size_t out_bytes = (size_t)xess->output_width * (size_t)xess->output_height * 4;
    uint8_t *prev_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *curr_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *mid_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *up_frame = (uint8_t *)calloc(1, out_bytes);
    int block_size = 16;
    SxMotionVec *mvs = (SxMotionVec *)calloc((size_t)((in_w / block_size) + 1) * (size_t)((in_h / block_size) + 1), sizeof(SxMotionVec));

    bool has_prev = false;
    bool mouse_down = false;
    uint8_t ev[64];

    while (!pump_args.stop) {
        while (sdl.PollEvent(ev)) {
            uint32_t ev_type = *(uint32_t *)ev;
            if (ev_type == SX_SDL_QUIT) {
                pump_args.stop = true;
                break;
            } else if (ev_type == SX_SDL_KEYDOWN || ev_type == SX_SDL_KEYUP) {
                uint8_t repeat = ev[13];
                if (repeat) continue;
                int32_t sym = *(int32_t *)(ev + 20);
                bool is_down = (ev_type == SX_SDL_KEYDOWN);
                char kname[32];
                normalize_sdl_key(sdl.GetKeyName(sym), kname, sizeof(kname));
                bool prev_aim = km->aim_engaged;
                sx_keymap_handle_key(km, sess, kname, is_down);
                if (km->aim_engaged != prev_aim && sdl.SetRelativeMouseMode) {
                    sdl.SetRelativeMouseMode(km->aim_engaged ? 1 : 0);
                }
            } else if (ev_type == SX_SDL_MOUSEMOTION) {
                int32_t mx = *(int32_t *)(ev + 20);
                int32_t my = *(int32_t *)(ev + 24);
                int32_t dx = *(int32_t *)(ev + 28);
                int32_t dy = *(int32_t *)(ev + 32);
                if (km->aim_engaged) {
                    sx_keymap_handle_mouse_delta(km, sess, (float)dx, (float)dy);
                } else if (mouse_down) {
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    int32_t px = (int32_t)((float)mx / (float)(cw > 0 ? cw : 1) * (float)in_w);
                    int32_t py = (int32_t)((float)my / (float)(ch > 0 ? ch : 1) * (float)in_h);
                    sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_MOVE, 1, px, py, 0xffff);
                }
            } else if (ev_type == SX_SDL_MOUSEBUTTONDOWN || ev_type == SX_SDL_MOUSEBUTTONUP) {
                if (!km->aim_engaged) {
                    int32_t mx = *(int32_t *)(ev + 20);
                    int32_t my = *(int32_t *)(ev + 24);
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    int32_t px = (int32_t)((float)mx / (float)(cw > 0 ? cw : 1) * (float)in_w);
                    int32_t py = (int32_t)((float)my / (float)(ch > 0 ? ch : 1) * (float)in_h);
                    bool down = (ev_type == SX_SDL_MOUSEBUTTONDOWN);
                    mouse_down = down;
                    sx_scrcpy_send_touch(sess, down ? AMOTION_EVENT_ACTION_DOWN : AMOTION_EVENT_ACTION_UP,
                                         1, px, py, down ? 0xffff : 0);
                }
            }
        }

        if (pump_args.stop) break;

        if (!read_exact_nonblock_check(out_pipe[0], curr_frame, in_bytes, &pump_args.stop)) {
            break;
        }

        if (xess->frame_gen_enabled && has_prev) {
            sx_estimate_motion_vectors(prev_frame, curr_frame, in_w, in_h, mvs, block_size, 12);
            sx_xess_interpolate_frame(prev_frame, curr_frame, mvs, in_w, in_h, block_size, 0.5f, mid_frame);
            sx_xess_upscale_rgba(xess, mid_frame, up_frame);
            sdl.UpdateTexture(tex, NULL, up_frame, xess->output_width * 4);
            sdl.RenderClear(ren);
            sdl.RenderCopy(ren, tex, NULL, NULL);
            sdl.RenderPresent(ren);
        }

        sx_xess_upscale_rgba(xess, curr_frame, up_frame);
        sdl.UpdateTexture(tex, NULL, up_frame, xess->output_width * 4);
        sdl.RenderClear(ren);
        sdl.RenderCopy(ren, tex, NULL, NULL);
        sdl.RenderPresent(ren);

        uint8_t *tmp = prev_frame;
        prev_frame = curr_frame;
        curr_frame = tmp;
        has_prev = true;
    }

    pump_args.stop = true;
    shutdown(sess->video_fd, SHUT_RDWR);
    pthread_join(pump_tid, NULL);

    free(mvs);
    free(up_frame);
    free(mid_frame);
    free(curr_frame);
    free(prev_frame);

    sdl.DestroyTexture(tex);
    sdl.DestroyRenderer(ren);
    sdl.DestroyWindow(win);
    sdl.Quit();
    dlclose(sdl.lib);

    close(out_pipe[0]);
    kill(ff_pid, SIGTERM);
    waitpid(ff_pid, NULL, 0);
    return 0;
}
