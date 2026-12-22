#define _POSIX_C_SOURCE 200809L
#include "video_pipeline.h"
#include "adb_monitor.h"
#include "dg2_vulkan_compute.h"
#include "overlay_draw.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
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
/* Little-endian byte order [R, G, B, A] matches ffmpeg -pix_fmt rgba */
#define SX_SDL_PIXELFORMAT_ABGR8888 0x16762004u
#define SX_SDL_TEXTUREACCESS_STREAMING 1

#define SX_SDL_QUIT 0x100u
#define SX_SDL_KEYDOWN 0x300u
#define SX_SDL_KEYUP 0x301u
#define SX_SDL_MOUSEMOTION 0x400u
#define SX_SDL_MOUSEBUTTONDOWN 0x401u
#define SX_SDL_MOUSEBUTTONUP 0x402u
#define SX_SDL_MOUSEWHEEL 0x403u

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
    int (*SetRenderDrawColor)(void *ren, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    int (*SetRenderDrawBlendMode)(void *ren, int blendMode);
    int (*RenderFillRect)(void *ren, const SxSdlRect *rect);
    int (*RenderDrawRect)(void *ren, const SxSdlRect *rect);
    int (*RenderDrawLine)(void *ren, int x1, int y1, int x2, int y2);
    int (*RenderClear)(void *ren);
    int (*RenderCopy)(void *ren, void *tex, const void *srcrect, const void *dstrect);
    void (*RenderPresent)(void *ren);
    int (*PollEvent)(void *event);
    const char *(*GetKeyName)(int32_t key);
    int (*SetRelativeMouseMode)(int enabled);
    uint32_t (*GetMouseState)(int *x, int *y);
    const char *(*GetError)(void);
} Sdl2Api;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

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
    s->SetRenderDrawColor = (int (*)(void *, uint8_t, uint8_t, uint8_t, uint8_t))dlsym(s->lib, "SDL_SetRenderDrawColor");
    s->SetRenderDrawBlendMode = (int (*)(void *, int))dlsym(s->lib, "SDL_SetRenderDrawBlendMode");
    s->RenderFillRect = (int (*)(void *, const SxSdlRect *))dlsym(s->lib, "SDL_RenderFillRect");
    s->RenderDrawRect = (int (*)(void *, const SxSdlRect *))dlsym(s->lib, "SDL_RenderDrawRect");
    s->RenderDrawLine = (int (*)(void *, int, int, int, int))dlsym(s->lib, "SDL_RenderDrawLine");
    s->RenderClear = (int (*)(void *))dlsym(s->lib, "SDL_RenderClear");
    s->RenderCopy = (int (*)(void *, void *, const void *, const void *))dlsym(s->lib, "SDL_RenderCopy");
    s->RenderPresent = (void (*)(void *))dlsym(s->lib, "SDL_RenderPresent");
    s->PollEvent = (int (*)(void *))dlsym(s->lib, "SDL_PollEvent");
    s->GetKeyName = (const char *(*)(int32_t))dlsym(s->lib, "SDL_GetKeyName");
    s->SetRelativeMouseMode = (int (*)(int))dlsym(s->lib, "SDL_SetRelativeMouseMode");
    s->GetMouseState = (uint32_t (*)(int *, int *))dlsym(s->lib, "SDL_GetMouseState");
    s->GetError = (const char *(*)(void))dlsym(s->lib, "SDL_GetError");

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
    volatile uint64_t packet_count;
    volatile bool stop;
} SocketPumpArgs;

typedef struct {
    int from_ffmpeg_fd;
    size_t frame_bytes;
    uint8_t *shared_frame;
    pthread_mutex_t lock;
    bool has_new_frame;
    uint64_t decoded_frames;
    volatile bool stop;
} FrameReaderArgs;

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
        if (len <= 0) {
            fprintf(stderr, "[Video] Stream scrcpy cerrado tras %llu paquetes.\n",
                    (unsigned long long)p->packet_count);
            fflush(stderr);
            break;
        }
        p->packet_count++;
        bool is_config = ((pts & (1ULL << 63)) != 0);
        if (p->packet_count <= 3) {
            printf("[Video] Paquete #%llu (%d bytes, %s)\n",
                   (unsigned long long)p->packet_count, len,
                   is_config ? "config SPS/PPS" : "frame");
            fflush(stdout);
        }
        if (!write_all_fd(p->to_ffmpeg_fd, pkt, (size_t)len)) break;
    }

    free(pkt);
    close(p->to_ffmpeg_fd);
    return NULL;
}

static void *ffmpeg_frame_reader(void *arg) {
    FrameReaderArgs *r = (FrameReaderArgs *)arg;
    uint8_t *local_buf = (uint8_t *)malloc(r->frame_bytes);
    if (!local_buf) return NULL;

    while (!r->stop) {
        size_t got = 0;
        while (got < r->frame_bytes && !r->stop) {
            ssize_t n = read(r->from_ffmpeg_fd, local_buf + got, r->frame_bytes - got);
            if (n > 0) {
                got += (size_t)n;
            } else if (n == 0) {
                fprintf(stderr, "[Decoder] ffmpeg cerro la salida tras %llu cuadros.\n",
                        (unsigned long long)r->decoded_frames);
                fflush(stderr);
                r->stop = true;
                break;
            } else {
                if (errno == EINTR) continue;
                r->stop = true;
                break;
            }
        }
        if (got == r->frame_bytes) {
            pthread_mutex_lock(&r->lock);
            memcpy(r->shared_frame, local_buf, r->frame_bytes);
            r->has_new_frame = true;
            r->decoded_frames++;
            pthread_mutex_unlock(&r->lock);
        }
    }

    free(local_buf);
    return NULL;
}

static void drain_fd_logs(int fd, const char *prefix) {
    if (fd < 0) return;
    char buf[1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        fprintf(stderr, "[%s] %s", prefix, buf);
        fflush(stderr);
    }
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

static void overlay_toast(SxOverlayState *ov, const char *msg) {
    if (!ov || !msg) return;
    sx_safe_strcpy(ov->toast, sizeof(ov->toast), msg);
    ov->toast_until_ms = now_ms() + 2000.0;
}

static void save_keymap_and_notify(const KeymapState *km, const char *path,
                                   int in_w, int in_h, SxOverlayState *ov) {
    if (!path || !path[0]) return;
    if (sx_keymap_save_json(km, path, in_w, in_h)) {
        printf("[Keymap] SAVED %s\n", path);
        fflush(stdout);
        overlay_toast(ov, "MAPA GUARDADO EN PANTALLA");
    } else {
        overlay_toast(ov, "ERROR GUARDANDO PERFIL JSON");
    }
}

static void check_stdin_commands(KeymapState *km, ScrcpySession *sess,
                                 SxOverlayState *ov, Sdl2Api *sdl,
                                 const char *keymap_path, int in_w, int in_h,
                                 bool *overlay_dirty, volatile bool *stop_flag) {
    char line[256];
    ssize_t n = read(STDIN_FILENO, line, sizeof(line) - 1);
    if (n <= 0) return;
    line[n] = '\0';

    char *saveptr = NULL;
    char *tok = strtok_r(line, "\r\n", &saveptr);
    while (tok) {
        char cmd[64] = {0}, arg1[128] = {0}, arg2[64] = {0};
        if (sscanf(tok, "%63s %127s %63s", cmd, arg1, arg2) >= 1) {
            if (strcmp(cmd, "QUIT") == 0) {
                *stop_flag = true;
            } else if (strcmp(cmd, "KEY_DOWN") == 0 && arg1[0]) {
                sx_keymap_handle_key(km, sess, arg1, true);
                *overlay_dirty = true;
            } else if (strcmp(cmd, "KEY_UP") == 0 && arg1[0]) {
                sx_keymap_handle_key(km, sess, arg1, false);
                *overlay_dirty = true;
            } else if (strcmp(cmd, "MOUSE_BUTTON_DOWN") == 0 && arg1[0]) {
                sx_keymap_handle_key(km, sess, arg1, true);
                *overlay_dirty = true;
            } else if (strcmp(cmd, "MOUSE_BUTTON_UP") == 0 && arg1[0]) {
                sx_keymap_handle_key(km, sess, arg1, false);
                *overlay_dirty = true;
            } else if (strcmp(cmd, "MOUSE_DELTA") == 0 && arg1[0] && arg2[0]) {
                sx_keymap_handle_mouse_delta(km, sess, strtof(arg1, NULL), strtof(arg2, NULL));
            } else if (strcmp(cmd, "RELOAD_KEYMAP") == 0 && arg1[0]) {
                sx_keymap_load_json(km, arg1);
                overlay_toast(ov, "PERFIL RECARGADO");
                *overlay_dirty = true;
            } else if (strcmp(cmd, "TOGGLE_OVERLAY") == 0) {
                ov->show_overlay = !ov->show_overlay;
                *overlay_dirty = true;
            } else if (strcmp(cmd, "TOGGLE_EDIT") == 0) {
                if (ov->edit_mode) {
                    ov->edit_mode = false;
                    ov->waiting_for_key = false;
                    ov->rebind_idx = -1;
                    ov->edit_tool = EDIT_TOOL_AUTO;
                    ov->drag_idx = -1;
                    ov->resizing_dpad = false;
                    save_keymap_and_notify(km, keymap_path, in_w, in_h, ov);
                } else {
                    sx_keymap_reset_runtime(km);
                    if (sdl->SetRelativeMouseMode) sdl->SetRelativeMouseMode(0);
                    ov->show_overlay = true;
                    ov->edit_mode = true;
                    ov->waiting_for_key = false;
                    ov->rebind_idx = -1;
                    ov->edit_tool = EDIT_TOOL_AUTO;
                    ov->resizing_dpad = false;
                }
                *overlay_dirty = true;
            } else if (strcmp(cmd, "ADD_TAP") == 0) {
                sx_keymap_reset_runtime(km);
                if (sdl->SetRelativeMouseMode) sdl->SetRelativeMouseMode(0);
                ov->show_overlay = true;
                ov->edit_mode = true;
                ov->edit_tool = EDIT_TOOL_PLACE_TAP;
                ov->waiting_for_key = true;
                ov->rebind_idx = -1;
                ov->pending_nx = 0.5f;
                ov->pending_ny = 0.5f;
                *overlay_dirty = true;
            } else if (strcmp(cmd, "ADD_DPAD") == 0) {
                sx_keymap_add_binding(km, BIND_DPAD, NULL, "Mover", 0.16f, 0.72f);
                ov->show_overlay = true;
                ov->edit_mode = true;
                save_keymap_and_notify(km, keymap_path, in_w, in_h, ov);
                *overlay_dirty = true;
            } else if (strcmp(cmd, "ADD_AIM") == 0) {
                sx_keymap_add_binding(km, BIND_AIM, "TAB", "Camara", 0.62f, 0.46f);
                ov->show_overlay = true;
                ov->edit_mode = true;
                save_keymap_and_notify(km, keymap_path, in_w, in_h, ov);
                *overlay_dirty = true;
            }
        }
        tok = strtok_r(NULL, "\r\n", &saveptr);
    }
}

static const char *sdl_button_to_name(uint8_t button) {
    switch (button) {
        case 1: return "LMB";
        case 2: return "MMB";
        case 3: return "RMB";
        case 4: return "MOUSE4";
        case 5: return "MOUSE5";
        default: return NULL;
    }
}

static void cpu_fast_blend_rgba(const uint8_t *prev, const uint8_t *curr,
                                float alpha, size_t total_bytes, uint8_t *out) {
    uint32_t w_curr = (uint32_t)(alpha * 256.0f + 0.5f);
    if (w_curr > 256u) w_curr = 256u;
    uint32_t w_prev = 256u - w_curr;
    for (size_t i = 0; i < total_bytes; i += 4) {
        out[i]     = (uint8_t)((prev[i]     * w_prev + curr[i]     * w_curr) >> 8);
        out[i + 1] = (uint8_t)((prev[i + 1] * w_prev + curr[i + 1] * w_curr) >> 8);
        out[i + 2] = (uint8_t)((prev[i + 2] * w_prev + curr[i + 2] * w_curr) >> 8);
        out[i + 3] = 255;
    }
}

static bool detect_scene_cut(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                             int w, int h, float avg_diff_thresh) {
    size_t total_px = (size_t)w * (size_t)h;
    if (total_px == 0) return false;
    uint32_t sum_diff = 0;
    const int samples = 64;
    for (int s = 0; s < samples; s++) {
        size_t idx = ((total_px * (size_t)(s + 1)) / (size_t)(samples + 1)) * 4;
        int dr = abs((int)curr_rgba[idx]     - (int)prev_rgba[idx]);
        int dg = abs((int)curr_rgba[idx + 1] - (int)prev_rgba[idx + 1]);
        int db = abs((int)curr_rgba[idx + 2] - (int)prev_rgba[idx + 2]);
        sum_diff += (uint32_t)((dr * 77 + dg * 150 + db * 29) >> 8);
    }
    return ((float)sum_diff / (float)samples) > avg_diff_thresh;
}

static void sample_nonblack(const uint8_t *in_rgba, int in_w, int in_h,
                            const uint8_t *out_rgba, int out_w, int out_h,
                            int *out_in_nb, int *out_out_nb) {
    int in_nb = 0, out_nb = 0;
    size_t in_px = (size_t)in_w * (size_t)in_h;
    size_t out_px = (size_t)out_w * (size_t)out_h;
    for (int s = 0; s < 32; s++) {
        size_t si = (in_px * (size_t)(s + 1)) / 33;
        size_t so = (out_px * (size_t)(s + 1)) / 33;
        if (in_rgba[si * 4] | in_rgba[si * 4 + 1] | in_rgba[si * 4 + 2]) in_nb++;
        if (out_rgba[so * 4] | out_rgba[so * 4 + 1] | out_rgba[so * 4 + 2]) out_nb++;
    }
    *out_in_nb = in_nb;
    *out_out_nb = out_nb;
}

static bool present_rgba(Sdl2Api *sdl, void *win, void *ren, void *tex,
                         const uint8_t *rgba, int out_w, bool update_tex,
                         const SxOverlayDrawApi *ov_api,
                         const KeymapState *km, const SxOverlayState *ov,
                         int fallback_w, int fallback_h, double t_now,
                         bool log_err) {
    int urc = 0;
    if (update_tex && rgba) {
        urc = sdl->UpdateTexture(tex, NULL, rgba, out_w * 4);
    }
    if (sdl->SetRenderDrawColor) {
        sdl->SetRenderDrawColor(ren, 12, 16, 22, 255);
    }
    sdl->RenderClear(ren);
    int crc = sdl->RenderCopy(ren, tex, NULL, NULL);
    int cw = fallback_w, ch = fallback_h;
    if (sdl->GetWindowSize) sdl->GetWindowSize(win, &cw, &ch);
    sx_overlay_render(ov_api, ren, km, ov, cw, ch, t_now);
    sdl->RenderPresent(ren);
    if (log_err && (urc != 0 || crc != 0)) {
        fprintf(stderr, "[SDL2 error] Update=%d Copy=%d: %s\n",
                urc, crc, sdl->GetError ? sdl->GetError() : "");
        fflush(stderr);
        return false;
    }
    return (urc == 0 && crc == 0);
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
    bool is_hevc = (cfg && strcmp(cfg->video_codec, "h265") == 0);

    int fg_mult = 1;
    if (xess->frame_gen_enabled) {
        if (cfg && (cfg->fg_multiplier == 2 || cfg->fg_multiplier == 4)) {
            fg_mult = cfg->fg_multiplier;
        } else {
            fg_mult = 4; /* prioritize Frame Gen 4x by default when enabled */
        }
    }

    int fg_profile = cfg ? cfg->fg_profile : 1; /* default CoDM */
    int codm_hud_mode = cfg ? cfg->codm_hud_mode : 0; /* 0 = MP, 1 = BR */
    uint32_t fg_base_flags = 0;
    const char *fg_profile_name = "Standard";
    float cut_thresh = 44.0f;
    float base_sharp = 0.28f;
    if (fg_profile == 1) {
        fg_base_flags = 1u | (codm_hud_mode == 1 ? 8u : 0u); /* CoDM MP/BR HUD Shield */
        fg_profile_name = (codm_hud_mode == 1) ? "CoDM-BR" : "CoDM-MP";
        cut_thresh = 34.0f;
        base_sharp = 0.38f;
    } else if (fg_profile == 2) {
        fg_base_flags = 3u | (codm_hud_mode == 1 ? 8u : 0u); /* CoDM HUD Shield + Ultra-Sharp cutoff */
        fg_profile_name = (codm_hud_mode == 1) ? "UltraSharp-BR" : "UltraSharp-MP";
        cut_thresh = 28.0f;
        base_sharp = 0.42f;
    }

    /* Wake or turn off physical phone screen cleanly via control socket */
    if (cfg && cfg->turn_screen_off) {
        sx_scrcpy_set_screen_power_mode(sess, 0);
    } else {
        sx_scrcpy_set_screen_power_mode(sess, 2);
    }

    /* Initialize Vulkan Compute Shaders directly on Intel DG2 GPU */
    Dg2VulkanCompute vk_comp;
    float sharp = (xess->preset == XESS_PRESET_OFF) ? 0.0f : base_sharp;
    if (sx_dg2_vk_init(&vk_comp, in_w, in_h, xess->output_width, xess->output_height, sharp)) {
        printf("[Vulkan-DG2] Shaders SPIR-V activos en '%s' (%dx%d -> %dx%d) mem=%s FG=%dx perfil=%s\n",
               vk_comp.device_name, in_w, in_h, xess->output_width, xess->output_height,
               vk_comp.out_mem_label, fg_mult, fg_profile_name);
    } else {
        printf("[Vulkan-DG2] Respaldo CPU C (%s) FG=%dx perfil=%s\n",
               vk_comp.last_error, fg_mult, fg_profile_name);
    }
    fflush(stdout);

    int in_pipe[2], out_pipe[2], err_pipe[2];
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0 || pipe(err_pipe) != 0) {
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }

    pid_t ff_pid = fork();
    if (ff_pid < 0) {
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }
    if (ff_pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        char size_arg[32];
        snprintf(size_arg, sizeof(size_arg), "%dx%d", in_w, in_h);
        const char *fmt = is_hevc ? "hevc" : "h264";
        /* Verified low-latency flags without -fflags +nobuffer (which drops raw H.264 frames in ffmpeg 4.x) */
        execl(ff_path, ff_path,
              "-loglevel", "warning",
              "-threads", "1",
              "-probesize", "32",
              "-analyzeduration", "0",
              "-fpsprobesize", "0",
              "-flags", "low_delay",
              "-f", fmt,
              "-i", "pipe:0",
              "-f", "rawvideo",
              "-pix_fmt", "rgba",
              "-s", size_arg,
              "-flush_packets", "1",
              "pipe:1",
              (char *)NULL);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    int err_flags = fcntl(err_pipe[0], F_GETFL, 0);
    if (err_flags >= 0) fcntl(err_pipe[0], F_SETFL, err_flags | O_NONBLOCK);

    int stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (stdin_flags >= 0) fcntl(STDIN_FILENO, F_SETFL, stdin_flags | O_NONBLOCK);

    if (sdl.Init(SX_SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[SDL2 error] SDL_Init fallo: %s\n", sdl.GetError ? sdl.GetError() : "");
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(err_pipe[0]);
        kill(ff_pid, SIGTERM);
        waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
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
    snprintf(title, sizeof(title), "scrcpy [%s] - %s (FG %dx)",
             sess->device_name[0] ? sess->device_name : sess->serial,
             vk_comp.initialized ? "Vulkan-DG2 Compute" : xess->backend_summary,
             fg_mult);

    void *win = sdl.CreateWindow(title, SX_SDL_WINDOWPOS_CENTERED, SX_SDL_WINDOWPOS_CENTERED,
                                 win_w, win_h, SX_SDL_WINDOW_SHOWN | SX_SDL_WINDOW_RESIZABLE);
    void *ren = win ? sdl.CreateRenderer(win, -1, SX_SDL_RENDERER_ACCELERATED) : NULL;
    if (win && !ren) {
        ren = sdl.CreateRenderer(win, -1, 0);
    }
    void *tex = ren ? sdl.CreateTexture(ren, SX_SDL_PIXELFORMAT_ABGR8888, SX_SDL_TEXTUREACCESS_STREAMING,
                                        xess->output_width, xess->output_height) : NULL;

    if (!win || !ren || !tex) {
        fprintf(stderr, "[SDL2 error] No se pudo crear ventana/renderer/textura: %s\n",
                sdl.GetError ? sdl.GetError() : "desconocido");
        if (tex) sdl.DestroyTexture(tex);
        if (ren) sdl.DestroyRenderer(ren);
        if (win) sdl.DestroyWindow(win);
        sdl.Quit();
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(err_pipe[0]);
        kill(ff_pid, SIGTERM);
        waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }

    if (sdl.SetRenderDrawColor) {
        sdl.SetRenderDrawColor(ren, 18, 22, 30, 255);
    }
    sdl.RenderClear(ren);
    sdl.RenderPresent(ren);

    size_t in_bytes = (size_t)in_w * (size_t)in_h * 4;
    size_t out_bytes = (size_t)xess->output_width * (size_t)xess->output_height * 4;
    uint8_t *prev_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *curr_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *mid_frame = (uint8_t *)calloc(1, in_bytes);
    uint8_t *up_frame = (uint8_t *)calloc(1, out_bytes);
    uint8_t *shared_frame = (uint8_t *)calloc(1, in_bytes);

    if (!prev_frame || !curr_frame || !mid_frame || !up_frame || !shared_frame) {
        fprintf(stderr, "[Pipeline error] Sin memoria para buffers de cuadro (%zu + %zu bytes).\n",
                in_bytes, out_bytes);
        free(shared_frame); free(up_frame); free(mid_frame); free(curr_frame); free(prev_frame);
        sdl.DestroyTexture(tex); sdl.DestroyRenderer(ren); sdl.DestroyWindow(win); sdl.Quit(); dlclose(sdl.lib);
        close(in_pipe[1]); close(out_pipe[0]); close(err_pipe[0]);
        kill(ff_pid, SIGTERM); waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
        return 1;
    }

    SocketPumpArgs pump_args = {sess, in_pipe[1], 0, false};
    pthread_t pump_tid;
    pthread_create(&pump_tid, NULL, socket_to_ffmpeg_pump, &pump_args);

    FrameReaderArgs reader_args = {out_pipe[0], in_bytes, shared_frame, PTHREAD_MUTEX_INITIALIZER, false, 0, false};
    pthread_t reader_tid;
    pthread_create(&reader_tid, NULL, ffmpeg_frame_reader, &reader_args);

    bool has_prev = false;
    bool cur_scene_cut = false;
    bool mouse_down = false;
    uint64_t real_rendered = 0;
    uint64_t interp_rendered = 0;

    /* Frame Generation pacer queue: up to 4 sub-frames (0.25, 0.50, 0.75, 1.00) */
    float sub_alphas[4] = {0};
    int sub_count = 0;
    int sub_idx = 0;
    double next_sub_ms = 0.0;
    double sub_step_ms = 4.0;
    double last_real_ms = 0.0;
    double ema_interval_ms = 16.6;

    SxOverlayDrawApi ov_api = {
        sdl.SetRenderDrawBlendMode,
        sdl.SetRenderDrawColor,
        sdl.RenderFillRect,
        sdl.RenderDrawRect,
        sdl.RenderDrawLine,
    };
    SxOverlayState ov;
    sx_overlay_init(&ov);
    const char *keymap_path = (cfg && cfg->keymap_path[0]) ? cfg->keymap_path : "profiles/codm_emulator.json";
    bool overlay_dirty = false;

    double last_wait_log_ms = now_ms();
    double stats_start_ms = last_wait_log_ms;
    uint64_t stats_real_base = 0;
    uint64_t stats_interp_base = 0;
    uint8_t ev[64];

    while (!pump_args.stop && !reader_args.stop) {
        check_stdin_commands(km, sess, &ov, &sdl, keymap_path, in_w, in_h, &overlay_dirty, &pump_args.stop);
        drain_fd_logs(err_pipe[0], "ffmpeg");
        sx_scrcpy_drain_server_logs(sess);
        sx_adb_pipe_drain_logs(&sess->adb_pipe);
        if (sess->scrcpy_inject_denied && !ov.inject_blocked) {
            ov.inject_blocked = true;
            overlay_toast(&ov, "XIAOMI BLOQUEO TOQUE: ACTIVA AJUSTES DE SEGURIDAD");
            overlay_dirty = true;
        }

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

                /* Global overlay hotkeys (on key down) */
                if (is_down && strcasecmp(kname, "F1") == 0) {
                    ov.show_overlay = !ov.show_overlay;
                    overlay_dirty = true;
                    continue;
                }
                if (is_down && strcasecmp(kname, "F2") == 0) {
                    if (ov.edit_mode) {
                        ov.edit_mode = false;
                        ov.waiting_for_key = false;
                        ov.rebind_idx = -1;
                        ov.edit_tool = EDIT_TOOL_AUTO;
                        ov.drag_idx = -1;
                        ov.resizing_dpad = false;
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                    } else {
                        sx_keymap_reset_runtime(km);
                        mouse_down = false;
                        if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(0);
                        ov.show_overlay = true;
                        ov.edit_mode = true;
                        ov.waiting_for_key = false;
                        ov.rebind_idx = -1;
                        ov.edit_tool = EDIT_TOOL_AUTO;
                        ov.resizing_dpad = false;
                    }
                    overlay_dirty = true;
                    continue;
                }

                /* Edit mode keyboard controls */
                if (ov.edit_mode) {
                    if (!is_down) continue;
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    int cur_x = cw / 2, cur_y = ch / 2;
                    if (sdl.GetMouseState) sdl.GetMouseState(&cur_x, &cur_y);
                    float cnx = (cw > 0) ? ((float)cur_x / (float)cw) : 0.5f;
                    float cny = (ch > 0) ? ((float)cur_y / (float)ch) : 0.5f;
                    if (cnx < 0.02f) cnx = 0.02f; else if (cnx > 0.98f) cnx = 0.98f;
                    if (cny < 0.08f) cny = 0.08f; else if (cny > 0.98f) cny = 0.98f;

                    if (ov.waiting_for_key) {
                        if (strcasecmp(kname, "Escape") == 0) {
                            ov.waiting_for_key = false;
                            ov.rebind_idx = -1;
                            overlay_toast(&ov, "CANCELADO");
                        } else if (kname[0]) {
                            if (ov.rebind_idx >= 0 && ov.rebind_idx < km->count) {
                                KeyBinding *rb = &km->bindings[ov.rebind_idx];
                                char old_key[24];
                                sx_safe_strcpy(old_key, sizeof(old_key), rb->key);
                                sx_keymap_canonical_key(rb->key, sizeof(rb->key), kname);
                                if (!rb->label[0] || strcmp(rb->label, "?") == 0 ||
                                    strcmp(rb->label, old_key) == 0) {
                                    sx_safe_strcpy(rb->label, sizeof(rb->label), rb->key);
                                }
                                ov.selected_idx = ov.rebind_idx;
                            } else {
                                int idx = sx_keymap_add_binding(km, BIND_TAP, kname, kname, ov.pending_nx, ov.pending_ny);
                                ov.selected_idx = idx;
                            }
                            ov.waiting_for_key = false;
                            ov.rebind_idx = -1;
                            ov.edit_tool = EDIT_TOOL_AUTO;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        }
                        overlay_dirty = true;
                        continue;
                    }

                    if (strcasecmp(kname, "Escape") == 0 || strcasecmp(kname, "ENTER") == 0) {
                        ov.edit_mode = false;
                        ov.edit_tool = EDIT_TOOL_AUTO;
                        ov.drag_idx = -1;
                        ov.resizing_dpad = false;
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_dirty = true;
                    } else if (strcasecmp(kname, "F3") == 0) {
                        ov.pending_nx = cnx;
                        ov.pending_ny = cny;
                        ov.rebind_idx = -1;
                        ov.waiting_for_key = true;
                        overlay_dirty = true;
                    } else if (strcasecmp(kname, "F4") == 0) {
                        ov.selected_idx = sx_keymap_add_binding(km, BIND_DPAD, NULL, "Mover", cnx, cny);
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_dirty = true;
                    } else if (strcasecmp(kname, "F5") == 0) {
                        ov.selected_idx = sx_keymap_add_binding(km, BIND_AIM, "TAB", "Camara", cnx, cny);
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_dirty = true;
                    } else if (strcasecmp(kname, "Delete") == 0 || strcasecmp(kname, "Backspace") == 0) {
                        if (ov.selected_idx >= 0 && sx_keymap_remove_binding(km, ov.selected_idx)) {
                            ov.selected_idx = -1;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                            overlay_dirty = true;
                        }
                    } else if (ov.selected_idx >= 0 && ov.selected_idx < km->count &&
                               km->bindings[ov.selected_idx].type != BIND_DPAD && kname[0]) {
                        KeyBinding *rb = &km->bindings[ov.selected_idx];
                        char old_key[24];
                        sx_safe_strcpy(old_key, sizeof(old_key), rb->key);
                        sx_keymap_canonical_key(rb->key, sizeof(rb->key), kname);
                        if (!rb->label[0] || strcmp(rb->label, "?") == 0 ||
                            strcmp(rb->label, old_key) == 0) {
                            sx_safe_strcpy(rb->label, sizeof(rb->label), rb->key);
                        }
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_dirty = true;
                    }
                    continue;
                }

                /* Play mode keyboard dispatch */
                bool prev_aim = km->aim_engaged;
                sx_keymap_handle_key(km, sess, kname, is_down);
                overlay_dirty = true;
                if (km->aim_engaged != prev_aim && sdl.SetRelativeMouseMode) {
                    sdl.SetRelativeMouseMode(km->aim_engaged ? 1 : 0);
                }
            } else if (ev_type == SX_SDL_MOUSEMOTION) {
                uint32_t mstate = *(uint32_t *)(ev + 16);
                int32_t mx = *(int32_t *)(ev + 20);
                int32_t my = *(int32_t *)(ev + 24);
                int32_t dx = *(int32_t *)(ev + 28);
                int32_t dy = *(int32_t *)(ev + 32);
                int cw = win_w, ch = win_h;
                sdl.GetWindowSize(win, &cw, &ch);
                float nx = (cw > 0) ? ((float)mx / (float)cw) : 0.5f;
                float ny = (ch > 0) ? ((float)my / (float)ch) : 0.5f;
                if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
                if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;

                if (ov.edit_mode) {
                    if (ov.resizing_dpad && ov.selected_idx >= 0 && ov.selected_idx < km->count &&
                        km->bindings[ov.selected_idx].type == BIND_DPAD) {
                        if ((mstate & 1u) == 0) {
                            ov.resizing_dpad = false;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        } else {
                            KeyBinding *b = &km->bindings[ov.selected_idx];
                            float bcx = b->nx * (float)cw;
                            float bcy = b->ny * (float)ch;
                            float dpx = (float)mx - bcx;
                            float dpy = (float)my - bcy;
                            float dist = sqrtf(dpx * dpx + dpy * dpy);
                            float min_dim = (cw < ch) ? (float)cw : (float)ch;
                            float nr = (min_dim > 1.0f) ? (dist / min_dim) : 0.11f;
                            if (nr < 0.06f) nr = 0.06f;
                            if (nr > 0.28f) nr = 0.28f;
                            b->radius = nr;
                        }
                        overlay_dirty = true;
                        continue;
                    }
                    if (ov.drag_idx >= 0 && ov.drag_idx < km->count) {
                        if ((mstate & 1u) == 0) {
                            ov.drag_idx = -1;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        } else {
                            float cx = nx < 0.02f ? 0.02f : (nx > 0.98f ? 0.98f : nx);
                            float cy = ny < 0.08f ? 0.08f : (ny > 0.98f ? 0.98f : ny);
                            km->bindings[ov.drag_idx].nx = cx;
                            km->bindings[ov.drag_idx].ny = cy;
                        }
                        overlay_dirty = true;
                    }
                    continue;
                }

                if (km->aim_engaged) {
                    sx_keymap_handle_mouse_delta(km, sess, (float)dx, (float)dy);
                } else if (mouse_down) {
                    if ((mstate & 1u) == 0) {
                        /* Safety net: release stuck touch if button-up happened outside window */
                        int32_t px = (int32_t)(nx * (float)(in_w > 1 ? in_w - 1 : 0));
                        int32_t py = (int32_t)(ny * (float)(in_h > 1 ? in_h - 1 : 0));
                        mouse_down = false;
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, px, py, 0);
                    } else {
                        int32_t px = (int32_t)(nx * (float)(in_w > 1 ? in_w - 1 : 0));
                        int32_t py = (int32_t)(ny * (float)(in_h > 1 ? in_h - 1 : 0));
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_MOVE, 1, px, py, 0xffff);
                        ov.has_ripple = true;
                        ov.ripple_nx = nx;
                        ov.ripple_ny = ny;
                        ov.ripple_until_ms = now_ms() + 140.0;
                        overlay_dirty = true;
                    }
                }
            } else if (ev_type == SX_SDL_MOUSEWHEEL) {
                if (ov.edit_mode && ov.selected_idx >= 0 && ov.selected_idx < km->count &&
                    km->bindings[ov.selected_idx].type == BIND_AIM) {
                    int32_t wy = *(int32_t *)(ev + 20);
                    uint32_t dir = *(uint32_t *)(ev + 24);
                    if (dir == 1u) wy = -wy;
                    if (wy != 0) {
                        KeyBinding *ab = &km->bindings[ov.selected_idx];
                        float sens = ab->sensitivity > 0.0f ? ab->sensitivity : 1.35f;
                        sens += (wy > 0) ? 0.1f : -0.1f;
                        if (sens < 0.4f) sens = 0.4f;
                        if (sens > 3.0f) sens = 3.0f;
                        ab->sensitivity = sens;
                        char msg[64];
                        snprintf(msg, sizeof(msg), "SENS AIM %.1fX", sens);
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_toast(&ov, msg);
                        overlay_dirty = true;
                    }
                }
            } else if (ev_type == SX_SDL_MOUSEBUTTONDOWN || ev_type == SX_SDL_MOUSEBUTTONUP) {
                uint8_t btn = ev[16];
                bool down = (ev_type == SX_SDL_MOUSEBUTTONDOWN);
                int32_t mx = *(int32_t *)(ev + 20);
                int32_t my = *(int32_t *)(ev + 24);
                int cw = win_w, ch = win_h;
                sdl.GetWindowSize(win, &cw, &ch);
                float nx = (cw > 0) ? ((float)mx / (float)cw) : 0.5f;
                float ny = (ch > 0) ? ((float)my / (float)ch) : 0.5f;
                if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
                if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;
                float cnx = (nx < 0.02f) ? 0.02f : (nx > 0.98f ? 0.98f : nx);
                float cny = (ny < 0.08f) ? 0.08f : (ny > 0.98f ? 0.98f : ny);
                const char *mname = sdl_button_to_name(btn);

                if (ov.edit_mode) {
                    /* Floating toolbar clicks always take priority */
                    if (btn == 1 && down) {
                        SxToolbarBtn tb = sx_overlay_hit_toolbar(mx, my, cw, ch);
                        if (tb != TB_NONE) {
                            ov.waiting_for_key = false;
                            ov.rebind_idx = -1;
                            ov.drag_idx = -1;
                            ov.resizing_dpad = false;
                            if (tb == TB_ADD_TAP) {
                                ov.edit_tool = EDIT_TOOL_PLACE_TAP;
                                overlay_toast(&ov, "CLICK DONDE QUIERAS + PULSA TECLA");
                            } else if (tb == TB_ADD_FIRE) {
                                ov.edit_tool = EDIT_TOOL_PLACE_FIRE;
                                overlay_toast(&ov, "CLICK EN DISPARO -> LMB");
                            } else if (tb == TB_ADD_ADS) {
                                ov.edit_tool = EDIT_TOOL_PLACE_ADS;
                                overlay_toast(&ov, "CLICK EN APUNTAR -> RMB");
                            } else if (tb == TB_ADD_AIM) {
                                ov.edit_tool = EDIT_TOOL_PLACE_AIM;
                                overlay_toast(&ov, "CLICK ZONA LIBRE -> MIRA 360");
                            } else if (tb == TB_ADD_DPAD) {
                                ov.edit_tool = EDIT_TOOL_PLACE_DPAD;
                                overlay_toast(&ov, "CLICK EN JOYSTICK -> WASD");
                            } else if (tb == TB_DELETE) {
                                if (ov.selected_idx >= 0 && sx_keymap_remove_binding(km, ov.selected_idx)) {
                                    ov.selected_idx = -1;
                                    save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                    overlay_toast(&ov, "BOTON ELIMINADO");
                                } else {
                                    overlay_toast(&ov, "SELECCIONA UN BOTON PRIMERO");
                                }
                            } else if (tb == TB_SAVE) {
                                ov.edit_mode = false;
                                ov.edit_tool = EDIT_TOOL_AUTO;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                            }
                            overlay_dirty = true;
                            continue;
                        }
                    }

                    /* While waiting for a key/mouse button, bind mouse buttons immediately */
                    if (ov.waiting_for_key && down && mname) {
                        const char *def_lbl = (strcmp(mname, "LMB") == 0) ? "Disparo"
                                            : (strcmp(mname, "RMB") == 0) ? "Apuntar" : mname;
                        if (ov.rebind_idx >= 0 && ov.rebind_idx < km->count) {
                            KeyBinding *rb = &km->bindings[ov.rebind_idx];
                            char old_key[24];
                            sx_safe_strcpy(old_key, sizeof(old_key), rb->key);
                            sx_keymap_canonical_key(rb->key, sizeof(rb->key), mname);
                            if (!rb->label[0] || strcmp(rb->label, "?") == 0 ||
                                strcmp(rb->label, old_key) == 0 ||
                                strcmp(rb->key, "LMB") == 0 || strcmp(rb->key, "RMB") == 0) {
                                sx_safe_strcpy(rb->label, sizeof(rb->label), def_lbl);
                            }
                            ov.selected_idx = ov.rebind_idx;
                        } else {
                            int idx = sx_keymap_add_binding(km, BIND_TAP, mname, def_lbl, ov.pending_nx, ov.pending_ny);
                            ov.selected_idx = idx;
                        }
                        ov.waiting_for_key = false;
                        ov.rebind_idx = -1;
                        ov.edit_tool = EDIT_TOOL_AUTO;
                        save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        overlay_dirty = true;
                        continue;
                    }

                    if (btn == 1) {
                        if (down) {
                            if (my <= 34) continue;
                            /* Check red X delete button on selected badge */
                            if (sx_overlay_hit_delete_badge(km, ov.selected_idx, mx, my, cw, ch)) {
                                if (sx_keymap_remove_binding(km, ov.selected_idx)) {
                                    ov.selected_idx = -1;
                                    save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                    overlay_toast(&ov, "BOTON ELIMINADO");
                                }
                                overlay_dirty = true;
                                continue;
                            }
                            /* Check golden resize handle on selected WASD joystick */
                            if (sx_overlay_hit_dpad_resize(km, ov.selected_idx, mx, my, cw, ch)) {
                                ov.resizing_dpad = true;
                                ov.drag_idx = -1;
                                overlay_dirty = true;
                                continue;
                            }
                            /* Active toolbar placement tools */
                            if (ov.edit_tool == EDIT_TOOL_PLACE_FIRE) {
                                ov.selected_idx = sx_keymap_add_binding(km, BIND_TAP, "LMB", "Disparo", cnx, cny);
                                ov.edit_tool = EDIT_TOOL_AUTO;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                overlay_toast(&ov, "LMB DISPARO ASIGNADO");
                                overlay_dirty = true;
                                continue;
                            } else if (ov.edit_tool == EDIT_TOOL_PLACE_ADS) {
                                ov.selected_idx = sx_keymap_add_binding(km, BIND_TAP, "RMB", "Apuntar", cnx, cny);
                                ov.edit_tool = EDIT_TOOL_AUTO;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                overlay_toast(&ov, "RMB APUNTAR ASIGNADO");
                                overlay_dirty = true;
                                continue;
                            } else if (ov.edit_tool == EDIT_TOOL_PLACE_AIM) {
                                ov.selected_idx = sx_keymap_add_binding(km, BIND_AIM, "TAB", "Camara", cnx, cny);
                                ov.edit_tool = EDIT_TOOL_AUTO;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                overlay_toast(&ov, "AIM 360 (TAB) LISTO");
                                overlay_dirty = true;
                                continue;
                            } else if (ov.edit_tool == EDIT_TOOL_PLACE_DPAD) {
                                ov.selected_idx = sx_keymap_add_binding(km, BIND_DPAD, NULL, "Mover", cnx, cny);
                                ov.edit_tool = EDIT_TOOL_AUTO;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                overlay_toast(&ov, "WASD LISTO (ARRASTRA PUNTO DORADO)");
                                overlay_dirty = true;
                                continue;
                            } else if (ov.edit_tool == EDIT_TOOL_PLACE_TAP) {
                                ov.pending_nx = cnx;
                                ov.pending_ny = cny;
                                ov.rebind_idx = -1;
                                ov.waiting_for_key = true;
                                overlay_dirty = true;
                                continue;
                            }

                            /* AUTO mode: drag existing, double-click rebind, click empty -> drop ? & wait */
                            int hit = sx_overlay_hit_test(km, mx, my, cw, ch);
                            double t_click = now_ms();
                            if (hit >= 0) {
                                if (hit == ov.last_click_idx && (t_click - ov.last_click_ms) <= 350.0 &&
                                    km->bindings[hit].type != BIND_DPAD) {
                                    ov.selected_idx = hit;
                                    ov.drag_idx = -1;
                                    ov.rebind_idx = hit;
                                    ov.pending_nx = km->bindings[hit].nx;
                                    ov.pending_ny = km->bindings[hit].ny;
                                    ov.waiting_for_key = true;
                                    ov.last_click_idx = -1;
                                } else {
                                    ov.selected_idx = hit;
                                    ov.drag_idx = hit;
                                    ov.last_click_idx = hit;
                                    ov.last_click_ms = t_click;
                                }
                            } else {
                                ov.selected_idx = -1;
                                ov.drag_idx = -1;
                                ov.last_click_idx = -1;
                                ov.rebind_idx = -1;
                                ov.pending_nx = cnx;
                                ov.pending_ny = cny;
                                ov.waiting_for_key = true;
                            }
                        } else {
                            if (ov.resizing_dpad) {
                                ov.resizing_dpad = false;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                            }
                            if (ov.drag_idx >= 0) {
                                ov.drag_idx = -1;
                                save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                            }
                        }
                        overlay_dirty = true;
                    } else if (btn == 3 && down && my > 34) {
                        if (ov.edit_tool == EDIT_TOOL_PLACE_ADS) {
                            ov.selected_idx = sx_keymap_add_binding(km, BIND_TAP, "RMB", "Apuntar", cnx, cny);
                            ov.edit_tool = EDIT_TOOL_AUTO;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                            overlay_toast(&ov, "RMB APUNTAR ASIGNADO");
                        } else {
                            ov.pending_nx = cnx;
                            ov.pending_ny = cny;
                            ov.rebind_idx = -1;
                            ov.waiting_for_key = true;
                        }
                        overlay_dirty = true;
                    }
                    continue;
                }

                if (km->aim_engaged) {
                    if (mname) {
                        bool prev_aim = km->aim_engaged;
                        sx_keymap_handle_key(km, sess, mname, down);
                        overlay_dirty = true;
                        if (km->aim_engaged != prev_aim && sdl.SetRelativeMouseMode) {
                            sdl.SetRelativeMouseMode(km->aim_engaged ? 1 : 0);
                        }
                    }
                } else if (btn == 1) {
                    int32_t px = (int32_t)(nx * (float)(in_w > 1 ? in_w - 1 : 0));
                    int32_t py = (int32_t)(ny * (float)(in_h > 1 ? in_h - 1 : 0));
                    mouse_down = down;
                    sx_scrcpy_send_touch(sess, down ? AMOTION_EVENT_ACTION_DOWN : AMOTION_EVENT_ACTION_UP,
                                         1, px, py, down ? 0xffff : 0);
                    if (down) {
                        ov.has_ripple = true;
                        ov.ripple_nx = nx;
                        ov.ripple_ny = ny;
                        ov.ripple_until_ms = now_ms() + 220.0;
                        overlay_dirty = true;
                    }
                } else if (mname) {
                    sx_keymap_handle_key(km, sess, mname, down);
                    overlay_dirty = true;
                }
            }
        }

        if (pump_args.stop) break;

        double t_now = now_ms();

        /* Check if a new decoded real frame is ready from ffmpeg */
        bool got_new = false;
        pthread_mutex_lock(&reader_args.lock);
        if (reader_args.has_new_frame) {
            if (has_prev) {
                uint8_t *tmp = prev_frame;
                prev_frame = curr_frame;
                curr_frame = tmp;
            }
            memcpy(curr_frame, reader_args.shared_frame, in_bytes);
            reader_args.has_new_frame = false;
            got_new = true;
        }
        pthread_mutex_unlock(&reader_args.lock);

        /* Frame-level scene-cut flag computed once when a new real frame arrives */
        if (got_new) {
            cur_scene_cut = has_prev && detect_scene_cut(prev_frame, curr_frame, in_w, in_h, cut_thresh);

            /* Update smoothed frame arrival interval for FG pacing (clamped 16..80ms) */
            if (last_real_ms > 0.0) {
                double dt = t_now - last_real_ms;
                if (dt >= 8.0 && dt <= 100.0) {
                    ema_interval_ms = ema_interval_ms * 0.7 + dt * 0.3;
                }
            }
            last_real_ms = t_now;

            /* Upload real frame ONCE into GPU ping-pong slot */
            if (vk_comp.initialized) {
                if (!sx_dg2_vk_upload_frame(&vk_comp, curr_frame)) {
                    fprintf(stderr, "[Vulkan-DG2] Upload fallo; usando respaldo CPU C.\n");
                    fflush(stderr);
                    sx_dg2_vk_shutdown(&vk_comp);
                }
            }

            if (has_prev && fg_mult == 4) {
                sub_alphas[0] = 0.25f;
                sub_alphas[1] = 0.50f;
                sub_alphas[2] = 0.75f;
                sub_alphas[3] = 1.00f;
                sub_count = 4;
            } else if (has_prev && fg_mult == 2) {
                sub_alphas[0] = 0.50f;
                sub_alphas[1] = 1.00f;
                sub_count = 2;
            } else {
                sub_alphas[0] = 1.00f;
                sub_count = 1;
            }
            sub_idx = 0;
            sub_step_ms = ema_interval_ms / (double)sub_count;
            if (sub_step_ms < 2.0) sub_step_ms = 2.0;
            if (sub_step_ms > 20.0) sub_step_ms = 20.0;
            next_sub_ms = t_now;
        }

        /* Emit next paced sub-frame (interpolated 0.25/0.50/0.75 or real 1.00) */
        if (sub_idx < sub_count && t_now >= next_sub_ms) {
            float alpha = sub_alphas[sub_idx];
            bool is_real = (alpha >= 0.999f);
            bool used_vk = false;
            uint32_t cur_fg_flags = fg_base_flags | (cur_scene_cut ? 4u : 0u);

            if (vk_comp.initialized) {
                if (is_real) {
                    used_vk = sx_dg2_vk_upscale_current(&vk_comp, up_frame);
                } else {
                    used_vk = sx_dg2_vk_interp_and_upscale(&vk_comp, alpha, cur_fg_flags, up_frame);
                }
                if (!used_vk) {
                    fprintf(stderr, "[Vulkan-DG2] Fallo dispatch (alpha=%.2f); cambiando a respaldo CPU C.\n", alpha);
                    fflush(stderr);
                    sx_dg2_vk_shutdown(&vk_comp);
                }
            }

            if (!used_vk) {
                if (is_real || (cur_scene_cut && alpha >= 0.5f)) {
                    sx_xess_upscale_rgba(xess, curr_frame, up_frame);
                } else if (cur_scene_cut) {
                    sx_xess_upscale_rgba(xess, prev_frame, up_frame);
                } else {
                    cpu_fast_blend_rgba(prev_frame, curr_frame, alpha, in_bytes, mid_frame);
                    sx_xess_upscale_rgba(xess, mid_frame, up_frame);
                }
            }

            /* Diagnostic check on real Frame 1 & Frame 2 */
            if (is_real && real_rendered < 2) {
                int in_nb = 0, out_nb = 0;
                sample_nonblack(curr_frame, in_w, in_h, up_frame, xess->output_width, xess->output_height,
                                &in_nb, &out_nb);
                printf("[Diag] Frame %llu: in_nonblack=%d/32, out_nonblack=%d/32 (used_vk=%d, fg=%dx, pkts=%llu)\n",
                       (unsigned long long)(real_rendered + 1), in_nb, out_nb,
                       used_vk ? 1 : 0, fg_mult, (unsigned long long)pump_args.packet_count);
                fflush(stdout);
                if (used_vk && in_nb > 0 && out_nb == 0) {
                    printf("[Vulkan-DG2] Salida GPU nula detectada; cambiando a pipeline CPU C CAS.\n");
                    fflush(stdout);
                    sx_dg2_vk_shutdown(&vk_comp);
                    sx_xess_upscale_rgba(xess, curr_frame, up_frame);
                    used_vk = false;
                }
            }

            present_rgba(&sdl, win, ren, tex, up_frame, xess->output_width, true,
                         &ov_api, km, &ov, win_w, win_h, t_now, real_rendered < 2);
            overlay_dirty = false;

            if (is_real) {
                real_rendered++;
                has_prev = true;
                if (real_rendered == 1) {
                    printf("[Pipeline] Primer cuadro decodificado y renderizado (%dx%d -> %dx%d, %s, FG %dx).\n",
                           in_w, in_h, xess->output_width, xess->output_height,
                           used_vk ? "Vulkan-DG2" : "CPU-C", fg_mult);
                    fflush(stdout);
                    stats_start_ms = now_ms();
                }
            } else {
                interp_rendered++;
            }

            sub_idx++;
            next_sub_ms = now_ms() + sub_step_ms;
        } else {
            if (real_rendered > 0 && (overlay_dirty || (ov.has_ripple && t_now < ov.ripple_until_ms))) {
                present_rgba(&sdl, win, ren, tex, NULL, xess->output_width, false,
                             &ov_api, km, &ov, win_w, win_h, t_now, false);
                overlay_dirty = false;
            }
            if (real_rendered == 0 && (t_now - last_wait_log_ms) >= 2000.0) {
                printf("[Pipeline] Esperando primer cuadro (paquetes=%llu)... Toca o desbloquea la pantalla del celular si esta apagada.\n",
                       (unsigned long long)pump_args.packet_count);
                fflush(stdout);
                last_wait_log_ms = t_now;
                sdl.RenderClear(ren);
                sdl.RenderPresent(ren);
            }
            struct timespec ts = {0, 1500000}; /* 1.5ms responsive sleep for smooth 4x FG pacing */
            nanosleep(&ts, NULL);
        }

        /* Periodic live FPS & continuity stats every 2 seconds */
        if (real_rendered > 0 && (t_now - stats_start_ms) >= 2000.0) {
            double secs = (t_now - stats_start_ms) / 1000.0;
            double fps_real = (double)(real_rendered - stats_real_base) / secs;
            double fps_disp = (double)((real_rendered - stats_real_base) + (interp_rendered - stats_interp_base)) / secs;
            printf("[Pipeline] FPS real=%.1f | FPS mostrado=%.1f | real=%llu interp=%llu pkts=%llu (%s FG %dx)\n",
                   fps_real, fps_disp,
                   (unsigned long long)real_rendered,
                   (unsigned long long)interp_rendered,
                   (unsigned long long)pump_args.packet_count,
                   vk_comp.initialized ? "Vulkan-DG2" : "CPU-C", fg_mult);
            fflush(stdout);
            stats_start_ms = t_now;
            stats_real_base = real_rendered;
            stats_interp_base = interp_rendered;
        }
    }

    pump_args.stop = true;
    reader_args.stop = true;
    shutdown(sess->video_fd, SHUT_RDWR);
    close(out_pipe[0]);
    close(err_pipe[0]);
    pthread_join(pump_tid, NULL);
    pthread_join(reader_tid, NULL);
    pthread_mutex_destroy(&reader_args.lock);

    free(shared_frame);
    free(up_frame);
    free(mid_frame);
    free(curr_frame);
    free(prev_frame);

    sdl.DestroyTexture(tex);
    sdl.DestroyRenderer(ren);
    sdl.DestroyWindow(win);
    sdl.Quit();
    dlclose(sdl.lib);

    sx_dg2_vk_shutdown(&vk_comp);

    kill(ff_pid, SIGTERM);
    waitpid(ff_pid, NULL, 0);
    return 0;
}
