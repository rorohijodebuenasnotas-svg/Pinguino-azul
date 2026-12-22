#define _POSIX_C_SOURCE 200809L
#include "video_pipeline.h"
#include "adb_monitor.h"
#include "dg2_vulkan_compute.h"
#include "overlay_draw.h"
#include "sps_parser.h"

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
/* Little-endian byte order [R, G, B, A] matches shader output */
#define SX_SDL_PIXELFORMAT_ABGR8888 0x16762004u
#define SX_SDL_TEXTUREACCESS_STREAMING 1
#define SX_SDL_TEXTUREACCESS_TARGET 2
#define SX_SDL_BLENDMODE_BLEND 1

#define SX_SDL_QUIT 0x100u
#define SX_SDL_WINDOWEVENT 0x200u
#define SX_SDL_WINDOWEVENT_FOCUS_LOST 13u
#define SX_SDL_KEYDOWN 0x300u
#define SX_SDL_KEYUP 0x301u
#define SX_SDL_MOUSEMOTION 0x400u
#define SX_SDL_MOUSEBUTTONDOWN 0x401u
#define SX_SDL_MOUSEBUTTONUP 0x402u
#define SX_SDL_MOUSEWHEEL 0x403u

typedef enum {
    SX_CODEC_H264 = 0,
    SX_CODEC_H265 = 1,
    SX_CODEC_AV1  = 2
} SxVideoCodec;

typedef struct {
    void *lib;
    int (*Init)(uint32_t flags);
    void (*Quit)(void);
    int (*SetHint)(const char *name, const char *value);
    void *(*CreateWindow)(const char *title, int x, int y, int w, int h, uint32_t flags);
    void (*DestroyWindow)(void *win);
    void (*GetWindowSize)(void *win, int *w, int *h);
    void (*SetWindowSize)(void *win, int w, int h);
    void (*SetWindowTitle)(void *win, const char *title);
    void *(*CreateRenderer)(void *win, int index, uint32_t flags);
    void (*DestroyRenderer)(void *ren);
    void *(*CreateTexture)(void *ren, uint32_t fmt, int access, int w, int h);
    void (*DestroyTexture)(void *tex);
    int (*SetTextureBlendMode)(void *tex, int blendMode);
    int (*SetRenderTarget)(void *ren, void *tex);
    int (*UpdateTexture)(void *tex, const void *rect, const void *pixels, int pitch);
    int (*LockTexture)(void *tex, const void *rect, void **pixels, int *pitch);
    void (*UnlockTexture)(void *tex);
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
    s->SetHint = (int (*)(const char *, const char *))dlsym(s->lib, "SDL_SetHint");
    s->CreateWindow = (void *(*)(const char *, int, int, int, int, uint32_t))dlsym(s->lib, "SDL_CreateWindow");
    s->DestroyWindow = (void (*)(void *))dlsym(s->lib, "SDL_DestroyWindow");
    s->GetWindowSize = (void (*)(void *, int *, int *))dlsym(s->lib, "SDL_GetWindowSize");
    s->SetWindowSize = (void (*)(void *, int, int))dlsym(s->lib, "SDL_SetWindowSize");
    s->SetWindowTitle = (void (*)(void *, const char *))dlsym(s->lib, "SDL_SetWindowTitle");
    s->CreateRenderer = (void *(*)(void *, int, uint32_t))dlsym(s->lib, "SDL_CreateRenderer");
    s->DestroyRenderer = (void (*)(void *))dlsym(s->lib, "SDL_DestroyRenderer");
    s->CreateTexture = (void *(*)(void *, uint32_t, int, int, int))dlsym(s->lib, "SDL_CreateTexture");
    s->DestroyTexture = (void (*)(void *))dlsym(s->lib, "SDL_DestroyTexture");
    s->SetTextureBlendMode = (int (*)(void *, int))dlsym(s->lib, "SDL_SetTextureBlendMode");
    s->SetRenderTarget = (int (*)(void *, void *))dlsym(s->lib, "SDL_SetRenderTarget");
    s->UpdateTexture = (int (*)(void *, const void *, const void *, int))dlsym(s->lib, "SDL_UpdateTexture");
    s->LockTexture = (int (*)(void *, const void *, void **, int *))dlsym(s->lib, "SDL_LockTexture");
    s->UnlockTexture = (void (*)(void *))dlsym(s->lib, "SDL_UnlockTexture");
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

static const char *codec_name(SxVideoCodec c) {
    if (c == SX_CODEC_AV1) return "av1";
    if (c == SX_CODEC_H265) return "h265";
    return "h264";
}

static SxVideoCodec detect_codec(const ScrcpySession *sess, const LauncherConfig *cfg) {
    if (sess) {
        if (sess->codec_id == 0x00617631u) return SX_CODEC_AV1;
        if (sess->codec_id == 0x68323635u) return SX_CODEC_H265;
        if (sess->codec_id == 0x68323634u) return SX_CODEC_H264;
    }
    if (cfg && cfg->video_codec[0]) {
        if (strcasecmp(cfg->video_codec, "av1") == 0) return SX_CODEC_AV1;
        if (strcasecmp(cfg->video_codec, "h265") == 0 || strcasecmp(cfg->video_codec, "hevc") == 0) {
            return SX_CODEC_H265;
        }
    }
    return SX_CODEC_H264;
}

static bool probe_vaapi_node(char *out_node, size_t out_size) {
    static const char *const nodes[] = {
        "/dev/dri/renderD128",
        "/dev/dri/renderD129",
        "/dev/dri/renderD130",
        "/dev/dri/renderD131",
        NULL
    };
    for (int i = 0; nodes[i] != NULL; i++) {
        if (access(nodes[i], R_OK | W_OK) == 0) {
            if (out_node && out_size > 0) sx_safe_strcpy(out_node, out_size, nodes[i]);
            return true;
        }
    }
    return false;
}

static bool probe_vaapi_available(void) {
    return probe_vaapi_node(NULL, 0);
}

bool sx_video_pipeline_available(char *out_reason, size_t reason_size) {
    char ff_path[SX_MAX_PATH];
    if (!sx_find_in_path("ffmpeg", ff_path, sizeof(ff_path))) {
        if (out_reason) {
            snprintf(out_reason, reason_size,
                     "No se encontro 'ffmpeg' en PATH para decodificar video en pipeline nativo.");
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

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void write_le64(uint8_t *p, uint64_t v) {
    write_le32(p, (uint32_t)(v & 0xffffffffu));
    write_le32(p + 4, (uint32_t)(v >> 32));
}

static void build_ivf_file_header(uint8_t out[32], int w, int h) {
    memset(out, 0, 32);
    out[0] = 'D'; out[1] = 'K'; out[2] = 'I'; out[3] = 'F';
    write_le16(out + 4, 0);
    write_le16(out + 6, 32);
    out[8] = 'A'; out[9] = 'V'; out[10] = '0'; out[11] = '1';
    write_le16(out + 12, (uint16_t)w);
    write_le16(out + 14, (uint16_t)h);
    write_le32(out + 16, 1000u); /* timebase den */
    write_le32(out + 20, 1u);    /* timebase num */
    write_le32(out + 24, 0u);    /* unknown frame count (streaming) */
}

static void build_ivf_frame_header(uint8_t out[12], uint32_t pkt_len, uint64_t pts) {
    write_le32(out, pkt_len);
    write_le64(out + 4, pts);
}

typedef struct {
    ScrcpySession *sess;
    int to_ffmpeg_fd;
    SxVideoCodec codec;
    int cur_w;
    int cur_h;
    bool ivf_hdr_sent;
    uint64_t ivf_pts;
    uint8_t *av1_cfg_buf;
    size_t av1_cfg_len;
    size_t av1_cfg_cap;
    pthread_mutex_t cfg_lock;
    bool pending_reconfig;
    int pending_w;
    int pending_h;
    uint8_t *pending_cfg_pkt;
    size_t pending_cfg_len;
    size_t pending_cfg_cap;
    /* Saved latest codec config & first keyframe for VAAPI -> CPU respawn */
    uint8_t *last_cfg_pkt;
    size_t last_cfg_len;
    size_t last_cfg_cap;
    uint8_t *last_key_pkt;
    size_t last_key_len;
    size_t last_key_cap;
    volatile bool pause_for_reconfig;
    volatile bool adb_dims_check;
    volatile uint64_t packet_count;
    volatile bool stop;
} SocketPumpArgs;

typedef struct {
    int from_ffmpeg_fd;
    size_t frame_bytes;
    uint8_t *shared_nv12;
    uint8_t *read_nv12;
    pthread_mutex_t lock;
    bool has_new_frame;
    uint64_t decoded_frames;
    volatile bool stop;
} FrameReaderArgs;

#define SX_OUT_SLOTS 6
#define SX_OUT_RING_CAP 4

typedef struct {
    FrameReaderArgs *reader;
    Dg2VulkanCompute *vk;
    int in_w;
    int in_h;
    int ren_w;
    int ren_h;
    size_t nv12_bytes;
    size_t out_bytes;
    int fg_mult;
    uint32_t fg_base_flags;
    float cut_thresh;
    float sharp;

    uint8_t *prev_nv12;
    uint8_t *curr_nv12;
    /* 6-slot paced FIFO ring: 1 write_slot (worker) + 1 disp_slot (main) + up to 4 queued/free */
    uint8_t *out_slots[SX_OUT_SLOTS];
    int write_slot;
    int disp_slot;
    int free_slots[SX_OUT_RING_CAP];
    int free_count;
    int q_slot[SX_OUT_RING_CAP];
    double q_due_ms[SX_OUT_RING_CAP];
    bool q_is_real[SX_OUT_RING_CAP];
    int q_fg_eff[SX_OUT_RING_CAP];
    bool q_turbo[SX_OUT_RING_CAP];
    int q_head;
    int q_count;
    pthread_mutex_t out_lock;

    volatile bool stop;
    volatile bool vk_active;
    volatile int eff_fg;
    volatile bool turbo_active;
    volatile double ema_worker_ms;
    volatile double ema_mv_ms;
    volatile double ema_ren_ms;
    volatile uint64_t real_rendered;
    volatile uint64_t interp_rendered;
    volatile uint64_t dropped_subframes;
    volatile bool diag_pending;
    volatile int diag_in_nb;
    volatile int diag_out_nb;
    volatile bool diag_used_vk;
    uint8_t fg_mid_luma[1024];
    bool fg_mid_valid;
    volatile bool fg_delta_pending;
    volatile float fg_delta_050_vs_real;
} RenderWorkerArgs;

static bool write_all_fd(int fd, const uint8_t *buf, size_t len) {
    if (fd < 0) return false;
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

static bool packet_may_contain_sps(const uint8_t *pkt, int len, bool is_hevc) {
    int scan_lim = (len < 512) ? len : 512;
    for (int i = 0; i + 4 < scan_lim; i++) {
        if (pkt[i] == 0x00 && pkt[i + 1] == 0x00) {
            int hdr_idx = -1;
            if (pkt[i + 2] == 0x01) {
                hdr_idx = i + 3;
            } else if (i + 5 < scan_lim && pkt[i + 2] == 0x00 && pkt[i + 3] == 0x01) {
                hdr_idx = i + 4;
            }
            if (hdr_idx >= 0 && hdr_idx < len) {
                if (!is_hevc) {
                    if ((pkt[hdr_idx] & 0x1Fu) == 7u) return true;
                } else {
                    if (((pkt[hdr_idx] >> 1) & 0x3Fu) == 33u) return true;
                }
            }
        }
    }
    return false;
}

static void save_buf(uint8_t **buf, size_t *cap, size_t *len, const uint8_t *src, size_t n) {
    if (n == 0) { *len = 0; return; }
    if (n > *cap) {
        uint8_t *nb = (uint8_t *)realloc(*buf, n);
        if (!nb) return;
        *buf = nb;
        *cap = n;
    }
    memcpy(*buf, src, n);
    *len = n;
}

static void *socket_to_ffmpeg_pump(void *arg) {
    SocketPumpArgs *p = (SocketPumpArgs *)arg;
    size_t cap = 4 * 1024 * 1024;
    uint8_t *pkt = (uint8_t *)malloc(cap);
    if (!pkt) return NULL;

    bool is_hevc = (p->codec == SX_CODEC_H265);
    bool is_av1 = (p->codec == SX_CODEC_AV1);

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
            printf("[Video] Paquete #%llu (%d bytes, %s, codec=%s)\n",
                   (unsigned long long)p->packet_count, len,
                   is_config ? "config" : "frame", codec_name(p->codec));
            fflush(stdout);
        }

        if (is_config) {
            pthread_mutex_lock(&p->cfg_lock);
            save_buf(&p->last_cfg_pkt, &p->last_cfg_cap, &p->last_cfg_len, pkt, (size_t)len);
            pthread_mutex_unlock(&p->cfg_lock);
        } else if ((size_t)len <= (1024u * 1024u)) {
            pthread_mutex_lock(&p->cfg_lock);
            if (p->last_key_len == 0) {
                save_buf(&p->last_key_pkt, &p->last_key_cap, &p->last_key_len, pkt, (size_t)len);
            }
            pthread_mutex_unlock(&p->cfg_lock);
        }

        if (is_av1) {
            if (is_config) {
                /* Stash AV1 Sequence Header OBU to prepend onto the next frame temporal unit */
                pthread_mutex_lock(&p->cfg_lock);
                save_buf(&p->av1_cfg_buf, &p->av1_cfg_cap, &p->av1_cfg_len, pkt, (size_t)len);
                pthread_mutex_unlock(&p->cfg_lock);
                p->adb_dims_check = true;
                continue;
            }
        } else if (is_config || packet_may_contain_sps(pkt, len, is_hevc)) {
            /* Real-time H.264/HEVC SPS inspection detects phone rotation */
            int nw = 0, nh = 0;
            if (sx_sps_parse_dims(pkt, (size_t)len, is_hevc, &nw, &nh)) {
                nw &= ~1;
                nh &= ~1;
                pthread_mutex_lock(&p->cfg_lock);
                bool changed = (nw >= 16 && nh >= 16 && (nw != p->cur_w || nh != p->cur_h));
                bool copied_cfg = false;
                if (changed) {
                    save_buf(&p->pending_cfg_pkt, &p->pending_cfg_cap, &p->pending_cfg_len, pkt, (size_t)len);
                    copied_cfg = (p->pending_cfg_len == (size_t)len);
                    p->pending_w = nw;
                    p->pending_h = nh;
                    p->pending_reconfig = true;
                    p->pause_for_reconfig = true;
                }
                pthread_mutex_unlock(&p->cfg_lock);

                if (changed) {
                    while (p->pause_for_reconfig && !p->stop) {
                        struct timespec ts = {0, 1000000};
                        nanosleep(&ts, NULL);
                    }
                    if (p->stop) break;
                    if (is_config || copied_cfg) continue;
                }
            } else if (is_config) {
                p->adb_dims_check = true;
            }
        }

        pthread_mutex_lock(&p->cfg_lock);
        while ((p->pause_for_reconfig || p->to_ffmpeg_fd < 0) && !p->stop) {
            pthread_mutex_unlock(&p->cfg_lock);
            struct timespec ts = {0, 1000000};
            nanosleep(&ts, NULL);
            pthread_mutex_lock(&p->cfg_lock);
        }
        if (p->stop) {
            pthread_mutex_unlock(&p->cfg_lock);
            break;
        }
        int fd = p->to_ffmpeg_fd;
        bool need_ivf_hdr = is_av1 && !p->ivf_hdr_sent;
        int cur_w = p->cur_w;
        int cur_h = p->cur_h;
        if (need_ivf_hdr && fd >= 0) {
            p->ivf_hdr_sent = true;
            p->ivf_pts = 0;
        }
        pthread_mutex_unlock(&p->cfg_lock);
        if (fd < 0) break;

        bool ok = true;
        if (is_av1) {
            if (need_ivf_hdr) {
                uint8_t fh[32];
                build_ivf_file_header(fh, cur_w, cur_h);
                ok = write_all_fd(fd, fh, sizeof(fh));
            }
            if (ok) {
                uint8_t fr[12];
                pthread_mutex_lock(&p->cfg_lock);
                uint64_t fpts = p->ivf_pts++;
                size_t cfg_n = p->av1_cfg_len;
                uint32_t total_len = (uint32_t)(len + (int)cfg_n);
                build_ivf_frame_header(fr, total_len, fpts);
                ok = write_all_fd(fd, fr, sizeof(fr));
                if (ok && cfg_n > 0 && p->av1_cfg_buf) {
                    ok = write_all_fd(fd, p->av1_cfg_buf, cfg_n);
                    p->av1_cfg_len = 0;
                }
                pthread_mutex_unlock(&p->cfg_lock);
                if (ok) ok = write_all_fd(fd, pkt, (size_t)len);
            }
        } else {
            ok = write_all_fd(fd, pkt, (size_t)len);
        }

        if (!ok) {
            if (p->pause_for_reconfig || !p->stop) {
                /* Wait briefly in case main loop is swapping ffmpeg pipes (VAAPI fallback / rotation) */
                int waited = 0;
                while (p->pause_for_reconfig && !p->stop) {
                    struct timespec ts = {0, 1000000};
                    nanosleep(&ts, NULL);
                    waited = 1;
                }
                if (waited && !p->stop) continue;
                /* Pipe died unexpectedly before main loop noticed; wait up to 250ms for fallback swap */
                bool recovered = false;
                for (int w = 0; w < 250 && !p->stop; w++) {
                    pthread_mutex_lock(&p->cfg_lock);
                    bool swapping = p->pause_for_reconfig || (p->to_ffmpeg_fd >= 0 && p->to_ffmpeg_fd != fd);
                    pthread_mutex_unlock(&p->cfg_lock);
                    if (swapping) { recovered = true; break; }
                    struct timespec ts = {0, 1000000};
                    nanosleep(&ts, NULL);
                }
                if (recovered && !p->stop) continue;
            }
            break;
        }
    }

    free(pkt);
    pthread_mutex_lock(&p->cfg_lock);
    if (p->to_ffmpeg_fd >= 0) {
        close(p->to_ffmpeg_fd);
        p->to_ffmpeg_fd = -1;
    }
    pthread_mutex_unlock(&p->cfg_lock);
    return NULL;
}

static void *ffmpeg_frame_reader(void *arg) {
    FrameReaderArgs *r = (FrameReaderArgs *)arg;
    if (!r->read_nv12) return NULL;

    while (!r->stop) {
        size_t got = 0;
        while (got < r->frame_bytes && !r->stop) {
            ssize_t n = read(r->from_ffmpeg_fd, r->read_nv12 + got, r->frame_bytes - got);
            if (n > 0) {
                got += (size_t)n;
            } else if (n == 0) {
                if (!r->stop) {
                    fprintf(stderr, "[Decoder] ffmpeg cerro la salida tras %llu cuadros.\n",
                            (unsigned long long)r->decoded_frames);
                    fflush(stderr);
                }
                r->stop = true;
                break;
            } else {
                if (errno == EINTR) continue;
                r->stop = true;
                break;
            }
        }
        if (got == r->frame_bytes && !r->stop) {
            pthread_mutex_lock(&r->lock);
            /* Zero-copy pointer swap instead of 3MB memcpy! */
            uint8_t *tmp = r->shared_nv12;
            r->shared_nv12 = r->read_nv12;
            r->read_nv12 = tmp;
            r->has_new_frame = true;
            r->decoded_frames++;
            pthread_mutex_unlock(&r->lock);
        }
    }
    return NULL;
}

static bool spawn_ffmpeg(const char *ff_path, int in_w, int in_h, SxVideoCodec codec, bool use_vaapi,
                         pid_t *out_pid, int *out_stdin_fd, int *out_stdout_fd, int *out_stderr_fd) {
    int in_pipe[2], out_pipe[2], err_pipe[2];
    if (pipe(in_pipe) != 0) return false;
    if (pipe(out_pipe) != 0) { close(in_pipe[0]); close(in_pipe[1]); return false; }
    if (pipe(err_pipe) != 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        return false;
    }

    if (pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        char size_arg[32];
        snprintf(size_arg, sizeof(size_arg), "%dx%d", in_w, in_h);
        const char *fmt = (codec == SX_CODEC_AV1) ? "ivf"
                        : (codec == SX_CODEC_H265) ? "hevc" : "h264";

        char vaapi_dev[64] = "/dev/dri/renderD128";
        probe_vaapi_node(vaapi_dev, sizeof(vaapi_dev));

        if (use_vaapi) {
            /* Auto-download from VAAPI surfaces straight to system NV12.
             * NOTE: Do NOT pass -fflags nobuffer to ffmpeg 4.4.2 raw H.264/HEVC pipes
             * (it causes "not enough frames to estimate rate" and outputs 0 bytes). */
            execl(ff_path, ff_path,
                  "-loglevel", "warning",
                  "-hwaccel", "vaapi",
                  "-hwaccel_device", vaapi_dev,
                  "-probesize", "4096",
                  "-analyzeduration", "0",
                  "-fpsprobesize", "0",
                  "-flags", "low_delay",
                  "-f", fmt,
                  "-i", "pipe:0",
                  "-f", "rawvideo",
                  "-pix_fmt", "nv12",
                  "-s", size_arg,
                  "-flush_packets", "1",
                  "pipe:1",
                  (char *)NULL);
        } else {
            /* Low-delay slice-threaded CPU NV12 decode tuned for Ryzen 5 8400F (6 Zen 4 cores) */
            execl(ff_path, ff_path,
                  "-loglevel", "warning",
                  "-thread_type", "slice",
                  "-threads", "6",
                  "-probesize", "4096",
                  "-analyzeduration", "0",
                  "-fpsprobesize", "0",
                  "-flags", "low_delay",
                  "-flags2", "+fast",
                  "-f", fmt,
                  "-i", "pipe:0",
                  "-f", "rawvideo",
                  "-pix_fmt", "nv12",
                  "-s", size_arg,
                  "-flush_packets", "1",
                  "pipe:1",
                  (char *)NULL);
        }
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);

    int err_flags = fcntl(err_pipe[0], F_GETFL, 0);
    if (err_flags >= 0) fcntl(err_pipe[0], F_SETFL, err_flags | O_NONBLOCK);

    *out_pid = pid;
    *out_stdin_fd = in_pipe[1];
    *out_stdout_fd = out_pipe[0];
    *out_stderr_fd = err_pipe[0];
    return true;
}

static bool detect_scene_cut_nv12(const uint8_t *prev_nv12, const uint8_t *curr_nv12,
                                  int w, int h, float avg_diff_thresh) {
    size_t y_px = (size_t)w * (size_t)h;
    if (y_px == 0) return false;
    uint32_t sum_diff = 0;
    const int samples = 48;
    for (int s = 0; s < samples; s++) {
        size_t idx = (y_px * (size_t)(s + 1)) / (size_t)(samples + 1);
        sum_diff += (uint32_t)abs((int)curr_nv12[idx] - (int)prev_nv12[idx]);
    }
    return ((float)sum_diff / (float)samples) > avg_diff_thresh;
}

static void sample_nonblack_nv12(const uint8_t *in_nv12, int in_w, int in_h,
                                 const uint8_t *out_rgba, int out_w, int out_h,
                                 int *out_in_nb, int *out_out_nb,
                                 bool *out_in_varied, bool *out_out_varied,
                                 uint8_t out_mid_rgb[3]) {
    int in_nb = 0, out_nb = 0;
    uint8_t y_min = 255, y_max = 0;
    uint8_t r0 = 0, g0 = 0, b0 = 0;
    bool out_var = false;
    size_t y_px = (size_t)in_w * (size_t)in_h;
    size_t out_px = (size_t)out_w * (size_t)out_h;
    for (int s = 0; s < 32; s++) {
        size_t si = (y_px * (size_t)(s + 1)) / 33;
        size_t so = (out_px * (size_t)(s + 1)) / 33;
        uint8_t yv = in_nv12[si];
        if (yv > 20) in_nb++;
        if (yv < y_min) y_min = yv;
        if (yv > y_max) y_max = yv;
        uint8_t r = out_rgba[so * 4];
        uint8_t g = out_rgba[so * 4 + 1];
        uint8_t b = out_rgba[so * 4 + 2];
        if (r | g | b) out_nb++;
        if (s == 0) {
            r0 = r; g0 = g; b0 = b;
        } else if (abs((int)r - (int)r0) > 4 ||
                   abs((int)g - (int)g0) > 4 ||
                   abs((int)b - (int)b0) > 4) {
            out_var = true;
        }
        if (s == 16 && out_mid_rgb) {
            out_mid_rgb[0] = r; out_mid_rgb[1] = g; out_mid_rgb[2] = b;
        }
    }
    *out_in_nb = in_nb;
    *out_out_nb = out_nb;
    if (out_in_varied) *out_in_varied = ((int)y_max - (int)y_min) > 12;
    if (out_out_varied) *out_out_varied = out_var;
}

/* Fast CPU NV12 -> ABGR8888 upscale + optional blend (fallback when Vulkan is unavailable) */
static inline uint8_t clamp_u8(int v) {
    return (v < 0) ? 0 : (v > 255 ? 255 : (uint8_t)v);
}

typedef struct {
    const uint8_t *prev_nv12;
    const uint8_t *curr_nv12;
    int in_w;
    int in_h;
    int out_w;
    int out_h;
    uint32_t wc;
    uint32_t wp;
    bool blend;
    uint8_t *dst_rgba;
    int y_start;
    int y_end;
} CpuNv12Job;

static void sample_rgba_luma_grid(const uint8_t *rgba, int w, int h, uint8_t out[1024]) {
    if (!rgba || w <= 0 || h <= 0) return;
    size_t px = (size_t)w * (size_t)h;
    for (int i = 0; i < 1024; i++) {
        size_t idx = (px * (size_t)(i + 1)) / 1025u;
        const uint8_t *p = rgba + idx * 4u;
        /* Fast integer luma approximation (Rec.601) */
        out[i] = (uint8_t)((p[0] * 77u + p[1] * 150u + p[2] * 29u) >> 8);
    }
}

static float rgba_luma_grid_diff(const uint8_t a[1024], const uint8_t b[1024]) {
    uint32_t sum = 0;
    for (int i = 0; i < 1024; i++) {
        sum += (uint32_t)abs((int)a[i] - (int)b[i]);
    }
    return (float)sum / 1024.0f;
}

static void *cpu_nv12_slice(void *arg) {
    CpuNv12Job *j = (CpuNv12Job *)arg;
    int in_w = j->in_w, in_h = j->in_h;
    int out_w = j->out_w, out_h = j->out_h;
    int uv_w = in_w >> 1;
    int uv_h = in_h >> 1;
    if (uv_w < 1) uv_w = 1;
    if (uv_h < 1) uv_h = 1;
    size_t uv_base = (size_t)in_w * (size_t)in_h;
    uint32_t wc = j->wc, wp = j->wp;
    bool blend = j->blend && j->prev_nv12;

    int64_t denom_y = (out_h > 1) ? (int64_t)(out_h - 1) : 1;
    int64_t denom_x = (out_w > 1) ? (int64_t)(out_w - 1) : 1;

    for (int y = j->y_start; y < j->y_end; y++) {
        int sy_fp = (int)(((int64_t)y * (int64_t)(in_h - 1) * 256) / denom_y);
        int y0 = sy_fp >> 8;
        int y1 = (y0 + 1 < in_h) ? y0 + 1 : y0;
        int fy = sy_fp & 255;
        int ify = 256 - fy;

        /* Half-resolution NV12 UV bilinear row coords with 0.5px center alignment */
        int uy_fp = (sy_fp - 128) >> 1;
        if (uy_fp < 0) uy_fp = 0;
        int max_uy_fp = (uv_h - 1) * 256;
        if (uy_fp > max_uy_fp) uy_fp = max_uy_fp;
        int uy0 = uy_fp >> 8;
        int uy1 = (uy0 + 1 < uv_h) ? uy0 + 1 : uy0;
        int ufy = uy_fp & 255;
        int uify = 256 - ufy;

        const uint8_t *cy0 = j->curr_nv12 + (size_t)y0 * (size_t)in_w;
        const uint8_t *cy1 = j->curr_nv12 + (size_t)y1 * (size_t)in_w;
        const uint8_t *py0 = blend ? (j->prev_nv12 + (size_t)y0 * (size_t)in_w) : NULL;
        const uint8_t *py1 = blend ? (j->prev_nv12 + (size_t)y1 * (size_t)in_w) : NULL;

        const uint8_t *cuv0 = j->curr_nv12 + uv_base + (size_t)uy0 * (size_t)in_w;
        const uint8_t *cuv1 = j->curr_nv12 + uv_base + (size_t)uy1 * (size_t)in_w;
        const uint8_t *puv0 = blend ? (j->prev_nv12 + uv_base + (size_t)uy0 * (size_t)in_w) : NULL;
        const uint8_t *puv1 = blend ? (j->prev_nv12 + uv_base + (size_t)uy1 * (size_t)in_w) : NULL;
        uint8_t *out_row = j->dst_rgba + (size_t)y * (size_t)out_w * 4u;

        int max_ux_fp = (uv_w - 1) * 256;
        for (int x = 0; x < out_w; x++) {
            int sx_fp = (int)(((int64_t)x * (int64_t)(in_w - 1) * 256) / denom_x);
            int x0 = sx_fp >> 8;
            int x1 = (x0 + 1 < in_w) ? x0 + 1 : x0;
            int fx = sx_fp & 255;
            int ifx = 256 - fx;

            int ux_fp = (sx_fp - 128) >> 1;
            if (ux_fp < 0) ux_fp = 0;
            if (ux_fp > max_ux_fp) ux_fp = max_ux_fp;
            int ux0 = ux_fp >> 8;
            int ux1 = (ux0 + 1 < uv_w) ? ux0 + 1 : ux0;
            int ufx = ux_fp & 255;
            int uifx = 256 - ufx;
            int ux0_e = ux0 << 1;
            int ux1_e = ux1 << 1;

            int ctop = cy0[x0] * ifx + cy0[x1] * fx;
            int cbot = cy1[x0] * ifx + cy1[x1] * fx;
            int cy = (ctop * ify + cbot * fy + 32768) >> 16;

            int cut = cuv0[ux0_e] * uifx + cuv0[ux1_e] * ufx;
            int cub = cuv1[ux0_e] * uifx + cuv1[ux1_e] * ufx;
            int cu = (cut * uify + cub * ufy + 32768) >> 16;

            int cvt = cuv0[ux0_e + 1] * uifx + cuv0[ux1_e + 1] * ufx;
            int cvb = cuv1[ux0_e + 1] * uifx + cuv1[ux1_e + 1] * ufx;
            int cv = (cvt * uify + cvb * ufy + 32768) >> 16;

            int yy, uu, vv;
            if (blend) {
                int ptop = py0[x0] * ifx + py0[x1] * fx;
                int pbot = py1[x0] * ifx + py1[x1] * fx;
                int py = (ptop * ify + pbot * fy + 32768) >> 16;

                int put = puv0[ux0_e] * uifx + puv0[ux1_e] * ufx;
                int pub = puv1[ux0_e] * uifx + puv1[ux1_e] * ufx;
                int pu = (put * uify + pub * ufy + 32768) >> 16;

                int pvt = puv0[ux0_e + 1] * uifx + puv0[ux1_e + 1] * ufx;
                int pvb = puv1[ux0_e + 1] * uifx + puv1[ux1_e + 1] * ufx;
                int pv = (pvt * uify + pvb * ufy + 32768) >> 16;

                yy = (int)(((uint32_t)py * wp + (uint32_t)cy * wc) >> 8);
                uu = (int)(((uint32_t)pu * wp + (uint32_t)cu * wc) >> 8);
                vv = (int)(((uint32_t)pv * wp + (uint32_t)cv * wc) >> 8);
            } else {
                yy = cy;
                uu = cu;
                vv = cv;
            }
            int c = yy - 16;
            int d = uu - 128;
            int e = vv - 128;
            out_row[x * 4 + 0] = clamp_u8((298 * c + 409 * e + 128) >> 8);
            out_row[x * 4 + 1] = clamp_u8((298 * c - 100 * d - 208 * e + 128) >> 8);
            out_row[x * 4 + 2] = clamp_u8((298 * c + 516 * d + 128) >> 8);
            out_row[x * 4 + 3] = 255;
        }
    }
    return NULL;
}

static void cpu_nv12_render(const uint8_t *prev_nv12, const uint8_t *curr_nv12,
                            int in_w, int in_h, int out_w, int out_h,
                            float alpha, bool blend, uint8_t *dst_rgba) {
    uint32_t wc = (uint32_t)(alpha * 256.0f + 0.5f);
    if (wc > 256u) wc = 256u;
    uint32_t wp = 256u - wc;

    if (out_h < 256) {
        CpuNv12Job j = {prev_nv12, curr_nv12, in_w, in_h, out_w, out_h, wc, wp, blend, dst_rgba, 0, out_h};
        cpu_nv12_slice(&j);
        return;
    }

    /* Tune to 6 physical Zen 4 cores (Ryzen 5 8400F) without oversubscribing single-channel DDR5 */
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int nthreads = (ncpu >= 6) ? 6 : (ncpu >= 4 ? 4 : (ncpu > 1 ? (int)ncpu : 1));
    if (nthreads <= 1) {
        CpuNv12Job j = {prev_nv12, curr_nv12, in_w, in_h, out_w, out_h, wc, wp, blend, dst_rgba, 0, out_h};
        cpu_nv12_slice(&j);
        return;
    }

    pthread_t tids[6];
    CpuNv12Job jobs[6];
    int step = out_h / nthreads;
    for (int i = 0; i < nthreads; i++) {
        jobs[i] = (CpuNv12Job){
            prev_nv12, curr_nv12, in_w, in_h, out_w, out_h, wc, wp, blend, dst_rgba,
            i * step, (i == nthreads - 1) ? out_h : (i + 1) * step
        };
        pthread_create(&tids[i], NULL, cpu_nv12_slice, &jobs[i]);
    }
    for (int i = 0; i < nthreads; i++) pthread_join(tids[i], NULL);
}

static void *render_worker_thread(void *arg) {
    RenderWorkerArgs *w = (RenderWorkerArgs *)arg;
    bool has_prev = false;
    bool cur_scene_cut = false;
    bool cur_turbo = false;
    float sub_alphas[4] = {0};
    int sub_count = 0;
    int sub_idx = 0;
    int cur_eff_fg = w->fg_mult;
    double pair_base_ms = 0.0;
    double sub_step_ms = 4.0;
    double last_due_ms = 0.0;
    double last_real_ms = 0.0;
    double ema_interval_ms = 16.6;
    double ema_work_ms = 1.5;
    double ema_mv_ms = 0.0;
    double ema_ren_ms = 0.0;
    uint64_t real_cnt = 0;
    uint64_t interp_cnt = 0;
    int fg_checks_done = 0;

    while (!w->stop) {
        double t_now = now_ms();
        bool got_new = false;

        pthread_mutex_lock(&w->reader->lock);
        if (w->reader->has_new_frame) {
            /* Zero-copy 3-way pointer rotation (prev <- curr <- shared <- old prev) */
            uint8_t *old_prev = w->prev_nv12;
            w->prev_nv12 = w->curr_nv12;
            w->curr_nv12 = w->reader->shared_nv12;
            w->reader->shared_nv12 = old_prev;
            w->reader->has_new_frame = false;
            got_new = true;
        }
        pthread_mutex_unlock(&w->reader->lock);

        if (got_new) {
            if (last_real_ms > 0.0) {
                double dt = t_now - last_real_ms;
                if (dt >= 6.0 && dt <= 120.0) {
                    /* Fast attack when FPS drops (e.g. 60 -> 40 in Mercado Negro), smooth recovery on rise */
                    if (dt > ema_interval_ms) {
                        ema_interval_ms = ema_interval_ms * 0.50 + dt * 0.50;
                    } else {
                        ema_interval_ms = ema_interval_ms * 0.80 + dt * 0.20;
                    }
                }
            }
            last_real_ms = t_now;

            /* Mercado Negro / BR Turbo FG: auto-engage locked 4x when real FPS drops <= 48 FPS (interval >= 20.8ms) */
            cur_turbo = (has_prev && w->fg_mult >= 2 && ema_interval_ms >= 20.8);
            w->turbo_active = cur_turbo;

            float eff_cut_thresh = w->cut_thresh + (cur_turbo ? 18.0f : 0.0f);
            cur_scene_cut = has_prev && detect_scene_cut_nv12(w->prev_nv12, w->curr_nv12,
                                                              w->in_w, w->in_h, eff_cut_thresh);

            if (w->vk && w->vk->initialized) {
                if (!sx_dg2_vk_upload_nv12(w->vk, w->curr_nv12)) {
                    fprintf(stderr, "[Vulkan-DG2] Upload NV12 fallo; respaldo CPU 6T.\n");
                    fflush(stderr);
                    sx_dg2_vk_shutdown(w->vk);
                    w->vk_active = false;
                }
            }

            /* Adaptive FG budget: use real MV + render timings so stalls step 4x->2x->1x instead of freezing at 24 FPS */
            cur_eff_fg = 1;
            if (has_prev && w->fg_mult >= 2 && !cur_scene_cut) {
                double mv_est = (ema_mv_ms > 0.0) ? ema_mv_ms : 0.0;
                double ren_est = (ema_ren_ms > 0.0) ? ema_ren_ms : ema_work_ms;
                double budget_4x = mv_est + 4.0 * ren_est;
                double budget_2x = mv_est + 2.0 * ren_est;
                if (ema_work_ms <= ema_interval_ms * 0.42 || real_cnt < 4) {
                    if (cur_turbo && (real_cnt < 4 || budget_4x <= ema_interval_ms * 1.15)) {
                        cur_eff_fg = 4;
                    } else if (w->fg_mult == 4 && (real_cnt < 4 || budget_4x <= ema_interval_ms * 1.05)) {
                        cur_eff_fg = 4;
                    } else if (real_cnt < 4 || budget_2x <= ema_interval_ms * 0.95) {
                        cur_eff_fg = 2;
                    }
                }
            }

            /* Compute coarse 16x16 Block Motion Vectors ONCE per real frame pair */
            if (cur_eff_fg >= 2 && w->vk && w->vk->initialized) {
                double t_mv0 = now_ms();
                if (!sx_dg2_vk_compute_mv(w->vk, w->fg_base_flags)) {
                    fprintf(stderr, "[Vulkan-DG2] Block-ME fallo; respaldo CPU 6T.\n");
                    fflush(stderr);
                    sx_dg2_vk_shutdown(w->vk);
                    w->vk_active = false;
                } else {
                    double dt_mv = now_ms() - t_mv0;
                    if (dt_mv > 0.01 && dt_mv < 250.0) {
                        ema_mv_ms = (ema_mv_ms > 0.0) ? (ema_mv_ms * 0.8 + dt_mv * 0.2) : dt_mv;
                        w->ema_mv_ms = ema_mv_ms;
                    }
                }
            }

            /* Prune only stale overdue intermediate frames if USB bursts arrive faster than display */
            pthread_mutex_lock(&w->out_lock);
            while (w->q_count > 1 && !w->q_is_real[w->q_head] &&
                   (w->q_count >= 3 || (t_now >= w->q_due_ms[w->q_head] - 1.0))) {
                w->free_slots[w->free_count++] = w->q_slot[w->q_head];
                w->q_head = (w->q_head + 1) % SX_OUT_RING_CAP;
                w->q_count--;
                w->dropped_subframes++;
            }
            pthread_mutex_unlock(&w->out_lock);

            w->eff_fg = cur_eff_fg;
            if (cur_eff_fg == 4) {
                sub_alphas[0] = 0.25f; sub_alphas[1] = 0.50f;
                sub_alphas[2] = 0.75f; sub_alphas[3] = 1.00f;
                sub_count = 4;
            } else if (cur_eff_fg == 2) {
                sub_alphas[0] = 0.50f; sub_alphas[1] = 1.00f;
                sub_count = 2;
            } else {
                sub_alphas[0] = 1.00f;
                sub_count = 1;
            }
            sub_idx = 0;

            /* Smoothly pace sub-frames across the FULL real interval (20-50ms supported for Mercado Negro 40 FPS!) */
            double target_span = ema_interval_ms;
            if (target_span < 8.0) target_span = 8.0;
            if (target_span > 50.0) target_span = 50.0;
            sub_step_ms = (sub_count > 1) ? (target_span / (double)sub_count) : 0.0;
            if (last_due_ms > t_now && (last_due_ms - t_now) < target_span * 0.55) {
                pair_base_ms = last_due_ms + sub_step_ms;
            } else {
                pair_base_ms = t_now;
            }
        }

        if (sub_idx < sub_count) {
            /* Wait instead of overwriting unshown frames in the paced FIFO ring */
            bool has_free = false;
            pthread_mutex_lock(&w->out_lock);
            has_free = (w->free_count > 0 && w->q_count < SX_OUT_RING_CAP);
            pthread_mutex_unlock(&w->out_lock);

            if (!has_free) {
                struct timespec ts = {0, 500000};
                nanosleep(&ts, NULL);
                continue;
            }

            float alpha = sub_alphas[sub_idx];
            bool is_real = (alpha >= 0.999f);
            bool used_vk = false;
            uint32_t cur_fg_flags = w->fg_base_flags | (cur_scene_cut ? 4u : 0u);
            uint8_t *dst = w->out_slots[w->write_slot];
            int pitch = w->ren_w * 4;

            double t_w0 = now_ms();
            if (w->vk && w->vk->initialized) {
                if (is_real) {
                    used_vk = sx_dg2_vk_render_real_to(w->vk, dst, pitch);
                } else {
                    used_vk = sx_dg2_vk_render_fg_to(w->vk, alpha, cur_fg_flags, dst, pitch);
                }
                if (!used_vk) {
                    fprintf(stderr, "[Vulkan-DG2] Fallo dispatch NV12 (alpha=%.2f); respaldo CPU C.\n", alpha);
                    fflush(stderr);
                    sx_dg2_vk_shutdown(w->vk);
                    w->vk_active = false;
                }
            }
            if (!used_vk) {
                if (is_real || (cur_scene_cut && alpha >= 0.5f)) {
                    cpu_nv12_render(NULL, w->curr_nv12, w->in_w, w->in_h, w->ren_w, w->ren_h, 1.0f, false, dst);
                } else if (cur_scene_cut) {
                    cpu_nv12_render(NULL, w->prev_nv12, w->in_w, w->in_h, w->ren_w, w->ren_h, 1.0f, false, dst);
                } else {
                    cpu_nv12_render(w->prev_nv12, w->curr_nv12, w->in_w, w->in_h, w->ren_w, w->ren_h, alpha, true, dst);
                }
            }

            double dt_w = now_ms() - t_w0;
            if (dt_w >= 0.01 && dt_w < 250.0) {
                ema_ren_ms = (ema_ren_ms > 0.0) ? (ema_ren_ms * 0.75 + dt_w * 0.25) : dt_w;
                ema_work_ms = ema_work_ms * 0.75 + dt_w * 0.25;
                w->ema_ren_ms = ema_ren_ms;
                w->ema_worker_ms = ema_work_ms;
            }

            if (is_real && real_cnt < 2) {
                int in_nb = 0, out_nb = 0;
                bool in_var = false, out_var = false;
                uint8_t mid_rgb[3] = {0, 0, 0};
                sample_nonblack_nv12(w->curr_nv12, w->in_w, w->in_h, dst, w->ren_w, w->ren_h,
                                     &in_nb, &out_nb, &in_var, &out_var, mid_rgb);
                w->diag_in_nb = in_nb;
                w->diag_out_nb = out_nb;
                w->diag_used_vk = used_vk;
                w->diag_pending = true;
                if (used_vk && ((in_nb > 0 && out_nb == 0) || (in_var && !out_var))) {
                    fprintf(stderr,
                            "[Vulkan-DG2] Salida GPU invalida/uniforme (RGB=%u,%u,%u, in_nb=%d, out_nb=%d, in_var=%d, out_var=%d); respaldo automatico CPU-6T.\n",
                            mid_rgb[0], mid_rgb[1], mid_rgb[2], in_nb, out_nb, in_var ? 1 : 0, out_var ? 1 : 0);
                    fflush(stderr);
                    sx_dg2_vk_shutdown(w->vk);
                    w->vk_active = false;
                    cpu_nv12_render(NULL, w->curr_nv12, w->in_w, w->in_h, w->ren_w, w->ren_h, 1.0f, false, dst);
                }
            }

            /* Prove FG generates genuinely distinct intermediate frames on early moving pairs */
            if (cur_eff_fg >= 2 && fg_checks_done < 8) {
                if (alpha >= 0.45f && alpha <= 0.55f) {
                    sample_rgba_luma_grid(dst, w->ren_w, w->ren_h, w->fg_mid_luma);
                    w->fg_mid_valid = true;
                } else if (is_real && w->fg_mid_valid) {
                    uint8_t real_grid[1024];
                    sample_rgba_luma_grid(dst, w->ren_w, w->ren_h, real_grid);
                    float d = rgba_luma_grid_diff(w->fg_mid_luma, real_grid);
                    w->fg_mid_valid = false;
                    if (d > 0.05f || fg_checks_done == 0) {
                        w->fg_delta_050_vs_real = d;
                        w->fg_delta_pending = true;
                        fg_checks_done++;
                    }
                }
            }

            double due_ms = pair_base_ms + (double)sub_idx * sub_step_ms;
            last_due_ms = due_ms;

            /* Push into paced FIFO ring (zero overwrite!) */
            pthread_mutex_lock(&w->out_lock);
            if (w->free_count > 0 && w->q_count < SX_OUT_RING_CAP) {
                int tail = (w->q_head + w->q_count) % SX_OUT_RING_CAP;
                w->q_slot[tail] = w->write_slot;
                w->q_due_ms[tail] = due_ms;
                w->q_is_real[tail] = is_real;
                w->q_fg_eff[tail] = cur_eff_fg;
                w->q_turbo[tail] = cur_turbo;
                w->q_count++;
                w->write_slot = w->free_slots[--w->free_count];
            }
            pthread_mutex_unlock(&w->out_lock);

            if (is_real) {
                real_cnt++;
                w->real_rendered = real_cnt;
                has_prev = true;
            } else {
                interp_cnt++;
                w->interp_rendered = interp_cnt;
            }
            sub_idx++;
        } else {
            struct timespec ts = {0, 500000};
            nanosleep(&ts, NULL);
        }
    }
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
    ov->toast_until_ms = now_ms() + 2200.0;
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

static void compute_window_size_for_video(int vid_w, int vid_h, int *out_win_w, int *out_win_h) {
    int w = (vid_w > 0) ? vid_w : 1280;
    int h = (vid_h > 0) ? vid_h : 720;
    int max_w = (w >= h) ? 1280 : 600;
    int max_h = (w >= h) ? 760 : 900;
    if (w > max_w) {
        float r = (float)max_w / (float)w;
        w = max_w;
        h = (int)lroundf((float)h * r);
    }
    if (h > max_h) {
        float r = (float)max_h / (float)h;
        h = max_h;
        w = (int)lroundf((float)w * r);
    }
    if (w < 320) w = 320;
    if (h < 240) h = 240;
    *out_win_w = w;
    *out_win_h = h;
}

/* Allow crisp real upscaling even at FG=4x (2560px on Arc A770 16GB/560 GB/s VRAM) */
static void compute_render_dims(const XessContext *xess, int fg_mult, int *out_w, int *out_h) {
    int w = xess->output_width;
    int h = xess->output_height;
    int cap = (fg_mult == 4) ? 2560 : 2560;
    int max_dim = (w > h) ? w : h;
    if (max_dim > cap) {
        float r = (float)cap / (float)max_dim;
        w = (int)lroundf((float)w * r) & ~1;
        h = (int)lroundf((float)h * r) & ~1;
    }
    if (w < xess->input_width) w = xess->input_width;
    if (h < xess->input_height) h = xess->input_height;
    *out_w = w & ~1;
    *out_h = h & ~1;
}

static void compute_video_viewport(int win_w, int win_h, int vid_w, int vid_h, SxSdlRect *out) {
    if (win_w <= 0 || win_h <= 0 || vid_w <= 0 || vid_h <= 0) {
        out->x = 0; out->y = 0; out->w = win_w; out->h = win_h;
        return;
    }
    float win_ar = (float)win_w / (float)win_h;
    float vid_ar = (float)vid_w / (float)vid_h;
    if (fabsf(win_ar - vid_ar) < 0.01f) {
        out->x = 0; out->y = 0; out->w = win_w; out->h = win_h;
        return;
    }
    if (win_ar > vid_ar) {
        out->h = win_h;
        out->w = (int)lroundf((float)win_h * vid_ar);
        out->x = (win_w - out->w) / 2;
        out->y = 0;
    } else {
        out->w = win_w;
        out->h = (int)lroundf((float)win_w / vid_ar);
        out->x = 0;
        out->y = (win_h - out->h) / 2;
    }
}

static void window_to_norm_vp(int mx, int my, const SxSdlRect *vp, float *out_nx, float *out_ny) {
    float nx = (vp->w > 0) ? ((float)(mx - vp->x) / (float)vp->w) : 0.5f;
    float ny = (vp->h > 0) ? ((float)(my - vp->y) / (float)vp->h) : 0.5f;
    if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
    if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;
    *out_nx = nx;
    *out_ny = ny;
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
            } else if (strncmp(tok, "RELOAD_KEYMAP ", 14) == 0) {
                const char *kpath = tok + 14;
                while (*kpath == ' ') kpath++;
                if (*kpath) {
                    sx_keymap_release_all(km, sess);
                    if (sdl->SetRelativeMouseMode) sdl->SetRelativeMouseMode(0);
                    if (sx_keymap_load_json(km, kpath)) {
                        printf("[Keymap] Recargadas %d teclas desde %s\n", km->count, kpath);
                        fflush(stdout);
                        overlay_toast(ov, "PERFIL RECARGADO");
                    } else {
                        overlay_toast(ov, "ERROR AL RECARGAR PERFIL");
                    }
                    *overlay_dirty = true;
                }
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
                    sx_keymap_release_all(km, sess);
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
                sx_keymap_release_all(km, sess);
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

static void upload_video_tex(Sdl2Api *sdl, void *tex, const uint8_t *rgba, int ren_w, int ren_h) {
    int row_bytes = ren_w * 4;
    if (sdl->LockTexture && sdl->UnlockTexture) {
        void *pixels = NULL;
        int pitch = 0;
        if (sdl->LockTexture(tex, NULL, &pixels, &pitch) == 0 && pixels) {
            if (pitch == row_bytes) {
                memcpy(pixels, rgba, (size_t)row_bytes * (size_t)ren_h);
            } else {
                uint8_t *dst = (uint8_t *)pixels;
                for (int y = 0; y < ren_h; y++) {
                    memcpy(dst + (size_t)y * (size_t)pitch,
                           rgba + (size_t)y * (size_t)row_bytes,
                           (size_t)row_bytes);
                }
            }
            sdl->UnlockTexture(tex);
            return;
        }
    }
    sdl->UpdateTexture(tex, NULL, rgba, row_bytes);
}

static void present_with_cached_overlay(Sdl2Api *sdl, void *win, void *ren,
                                        void *video_tex, void **overlay_tex,
                                        int *ov_w, int *ov_h,
                                        const uint8_t *rgba, int ren_w, int ren_h,
                                        bool update_video, bool *overlay_dirty,
                                        const SxOverlayDrawApi *ov_api,
                                        const KeymapState *km, const SxOverlayState *ov,
                                        int fallback_w, int fallback_h, double t_now) {
    if (update_video && rgba) {
        upload_video_tex(sdl, video_tex, rgba, ren_w, ren_h);
    }

    int cw = fallback_w, ch = fallback_h;
    if (sdl->GetWindowSize) sdl->GetWindowSize(win, &cw, &ch);
    if (cw < 16) cw = fallback_w;
    if (ch < 16) ch = fallback_h;

    SxSdlRect vp;
    compute_video_viewport(cw, ch, ren_w, ren_h, &vp);

    bool use_cache = (sdl->SetRenderTarget != NULL && sdl->SetTextureBlendMode != NULL);
    if (use_cache) {
        bool resized = (*overlay_tex == NULL || *ov_w != cw || *ov_h != ch);
        if (resized) {
            if (*overlay_tex) sdl->DestroyTexture(*overlay_tex);
            *overlay_tex = sdl->CreateTexture(ren, SX_SDL_PIXELFORMAT_ABGR8888,
                                              SX_SDL_TEXTUREACCESS_TARGET, cw, ch);
            if (*overlay_tex) {
                sdl->SetTextureBlendMode(*overlay_tex, SX_SDL_BLENDMODE_BLEND);
                *ov_w = cw;
                *ov_h = ch;
                *overlay_dirty = true;
            } else {
                use_cache = false;
            }
        }
    }

    if (use_cache && *overlay_tex) {
        if (*overlay_dirty) {
            if (sdl->SetRenderTarget(ren, *overlay_tex) == 0) {
                if (sdl->SetRenderDrawColor) sdl->SetRenderDrawColor(ren, 0, 0, 0, 0);
                sdl->RenderClear(ren);
                sx_overlay_render(ov_api, ren, km, ov, cw, ch, &vp, t_now);
                sdl->SetRenderTarget(ren, NULL);
                *overlay_dirty = false;
            }
        }
        if (sdl->SetRenderDrawColor) sdl->SetRenderDrawColor(ren, 12, 12, 14, 255);
        sdl->RenderClear(ren);
        sdl->RenderCopy(ren, video_tex, NULL, &vp);
        sdl->RenderCopy(ren, *overlay_tex, NULL, NULL);
    } else {
        if (sdl->SetRenderDrawColor) sdl->SetRenderDrawColor(ren, 12, 12, 14, 255);
        sdl->RenderClear(ren);
        sdl->RenderCopy(ren, video_tex, NULL, &vp);
        sx_overlay_render(ov_api, ren, km, ov, cw, ch, &vp, t_now);
        *overlay_dirty = false;
    }
    sdl->RenderPresent(ren);
}

static bool alloc_worker_buffers(RenderWorkerArgs *w) {
    w->prev_nv12 = (uint8_t *)calloc(1, w->nv12_bytes);
    w->curr_nv12 = (uint8_t *)calloc(1, w->nv12_bytes);
    bool ok = (w->prev_nv12 != NULL && w->curr_nv12 != NULL);
    for (int i = 0; i < SX_OUT_SLOTS; i++) {
        w->out_slots[i] = (uint8_t *)calloc(1, w->out_bytes);
        if (!w->out_slots[i]) ok = false;
    }
    w->write_slot = 0;
    w->disp_slot = 1;
    w->free_count = SX_OUT_RING_CAP;
    for (int i = 0; i < SX_OUT_RING_CAP; i++) {
        w->free_slots[i] = i + 2;
    }
    w->q_head = 0;
    w->q_count = 0;
    return ok;
}

static void free_worker_buffers(RenderWorkerArgs *w) {
    free(w->prev_nv12); w->prev_nv12 = NULL;
    free(w->curr_nv12); w->curr_nv12 = NULL;
    for (int i = 0; i < SX_OUT_SLOTS; i++) {
        free(w->out_slots[i]);
        w->out_slots[i] = NULL;
    }
}

int sx_video_pipeline_run(ScrcpySession *sess, XessContext *xess,
                          KeymapState *km, const LauncherConfig *cfg) {
    /* Never die on broken pipe during VAAPI fallback or phone rotation */
    signal(SIGPIPE, SIG_IGN);

    Sdl2Api sdl;
    if (!load_sdl2(&sdl)) return 1;

    char ff_path[SX_MAX_PATH];
    if (!sx_find_in_path("ffmpeg", ff_path, sizeof(ff_path))) {
        dlclose(sdl.lib);
        return 1;
    }

    int in_w = sess->screen_w;
    int in_h = sess->screen_h;
    SxVideoCodec codec = detect_codec(sess, cfg);
    if (codec == SX_CODEC_AV1) {
        printf("[AVISO] AV1 suele usar codificacion por software en muchos celulares (muy lento / alta latencia). Usa h265 o h264 para 60+ FPS.\n");
        fflush(stdout);
    }
    bool use_vaapi = probe_vaapi_available();

    int fg_mult = 1;
    if (xess->frame_gen_enabled) {
        if (cfg && (cfg->fg_multiplier == 2 || cfg->fg_multiplier == 4)) {
            fg_mult = cfg->fg_multiplier;
        } else {
            fg_mult = 4;
        }
    }

    int ren_w = xess->output_width;
    int ren_h = xess->output_height;
    compute_render_dims(xess, fg_mult, &ren_w, &ren_h);

    int fg_profile = cfg ? cfg->fg_profile : 1;
    int codm_hud_mode = cfg ? cfg->codm_hud_mode : 0;
    uint32_t fg_base_flags = 0;
    const char *fg_profile_name = "Standard";
    float cut_thresh = 54.0f;
    float base_sharp = 0.50f;
    if (fg_profile == 1) {
        fg_base_flags = 1u | (codm_hud_mode == 1 ? 8u : 0u);
        fg_profile_name = (codm_hud_mode == 1) ? "CoDM-BR" : "CoDM-MP";
        cut_thresh = 48.0f;
        base_sharp = 0.65f;
    } else if (fg_profile == 2) {
        fg_base_flags = 3u | (codm_hud_mode == 1 ? 8u : 0u);
        fg_profile_name = (codm_hud_mode == 1) ? "UltraSharp-BR" : "UltraSharp-MP";
        cut_thresh = 40.0f;
        base_sharp = 0.82f;
    }

    sx_scrcpy_set_screen_power_mode(sess, (cfg && cfg->turn_screen_off) ? 0 : 2);

    Dg2VulkanCompute vk_comp;
    float sharp = (xess->preset == XESS_PRESET_OFF) ? 0.0f : base_sharp;
    if (sx_dg2_vk_init(&vk_comp, in_w, in_h, ren_w, ren_h, sharp)) {
        printf("[Vulkan-DG2] NV12 2-Stage Block-ME + Fused CAS en '%s' (%u MB VRAM%s) (%dx%d -> %dx%d) in=%s out=%s FG=%dx perfil=%s codec=%s dec=%s\n",
               vk_comp.device_name, vk_comp.vram_mb,
               vk_comp.is_arc_a770 ? ", Arc A770 OC 560 GB/s" : "",
               in_w, in_h, ren_w, ren_h,
               vk_comp.in_mem_label, vk_comp.out_mem_label, fg_mult, fg_profile_name,
               codec_name(codec), use_vaapi ? "VAAPI" : "CPU-NV12");
    } else {
        printf("[Vulkan-DG2] Respaldo CPU-6T NV12 (%s) FG=%dx perfil=%s codec=%s dec=%s\n",
               vk_comp.last_error, fg_mult, fg_profile_name,
               codec_name(codec), use_vaapi ? "VAAPI" : "CPU-NV12");
    }
    fflush(stdout);

    pid_t ff_pid = -1;
    int ff_stdin_fd = -1, ff_stdout_fd = -1, ff_stderr_fd = -1;
    if (!spawn_ffmpeg(ff_path, in_w, in_h, codec, use_vaapi,
                      &ff_pid, &ff_stdin_fd, &ff_stdout_fd, &ff_stderr_fd)) {
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }

    int stdin_flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (stdin_flags >= 0) fcntl(STDIN_FILENO, F_SETFL, stdin_flags | O_NONBLOCK);

    /* Zero-vsync rendering for minimum control & visual latency */
    if (sdl.SetHint) {
        sdl.SetHint("SDL_RENDER_VSYNC", "0");
        sdl.SetHint("SDL_RENDER_SCALE_QUALITY", "2");
    }

    if (sdl.Init(SX_SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "[SDL2 error] SDL_Init fallo: %s\n", sdl.GetError ? sdl.GetError() : "");
        close(ff_stdin_fd); close(ff_stdout_fd); close(ff_stderr_fd);
        kill(ff_pid, SIGTERM); waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }

    int win_w = 1280, win_h = 720;
    compute_window_size_for_video(ren_w, ren_h, &win_w, &win_h);

    char title[512];
    snprintf(title, sizeof(title), "scrcpy [%s] - %s %s (%dx%d -> %dx%d | FG %dx)",
             sess->device_name[0] ? sess->device_name : sess->serial,
             vk_comp.initialized ? "DG2-NV12" : "CPU-NV12",
             codec_name(codec), in_w, in_h, ren_w, ren_h, fg_mult);

    void *win = sdl.CreateWindow(title, SX_SDL_WINDOWPOS_CENTERED, SX_SDL_WINDOWPOS_CENTERED,
                                 win_w, win_h, SX_SDL_WINDOW_SHOWN | SX_SDL_WINDOW_RESIZABLE);
    void *ren = win ? sdl.CreateRenderer(win, -1, SX_SDL_RENDERER_ACCELERATED) : NULL;
    if (win && !ren) ren = sdl.CreateRenderer(win, -1, 0);
    void *tex = ren ? sdl.CreateTexture(ren, SX_SDL_PIXELFORMAT_ABGR8888,
                                        SX_SDL_TEXTUREACCESS_STREAMING, ren_w, ren_h) : NULL;
    void *overlay_tex = NULL;
    int ov_tex_w = 0, ov_tex_h = 0;

    if (!win || !ren || !tex) {
        fprintf(stderr, "[SDL2 error] No se pudo crear ventana/renderer/textura: %s\n",
                sdl.GetError ? sdl.GetError() : "desconocido");
        if (tex) sdl.DestroyTexture(tex);
        if (ren) sdl.DestroyRenderer(ren);
        if (win) sdl.DestroyWindow(win);
        sdl.Quit();
        close(ff_stdin_fd); close(ff_stdout_fd); close(ff_stderr_fd);
        kill(ff_pid, SIGTERM); waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
        dlclose(sdl.lib);
        return 1;
    }

    if (sdl.SetRenderDrawColor) sdl.SetRenderDrawColor(ren, 12, 12, 14, 255);
    sdl.RenderClear(ren);
    sdl.RenderPresent(ren);

    size_t nv12_bytes = (size_t)in_w * (size_t)in_h * 3u / 2u;
    size_t out_bytes = (size_t)ren_w * (size_t)ren_h * 4u;
    uint8_t *shared_nv12 = (uint8_t *)calloc(1, nv12_bytes);
    uint8_t *read_nv12 = (uint8_t *)calloc(1, nv12_bytes);

    RenderWorkerArgs worker;
    memset(&worker, 0, sizeof(worker));
    worker.vk = &vk_comp;
    worker.in_w = in_w;
    worker.in_h = in_h;
    worker.ren_w = ren_w;
    worker.ren_h = ren_h;
    worker.nv12_bytes = nv12_bytes;
    worker.out_bytes = out_bytes;
    worker.fg_mult = fg_mult;
    worker.fg_base_flags = fg_base_flags;
    worker.cut_thresh = cut_thresh;
    worker.sharp = sharp;
    worker.vk_active = vk_comp.initialized;
    worker.eff_fg = fg_mult;
    worker.ema_worker_ms = 1.5;
    pthread_mutex_init(&worker.out_lock, NULL);

    if (!shared_nv12 || !read_nv12 || !alloc_worker_buffers(&worker)) {
        free_worker_buffers(&worker);
        free(shared_nv12);
        free(read_nv12);
        pthread_mutex_destroy(&worker.out_lock);
        sdl.DestroyTexture(tex); sdl.DestroyRenderer(ren); sdl.DestroyWindow(win); sdl.Quit(); dlclose(sdl.lib);
        close(ff_stdin_fd); close(ff_stdout_fd); close(ff_stderr_fd);
        kill(ff_pid, SIGTERM); waitpid(ff_pid, NULL, 0);
        sx_dg2_vk_shutdown(&vk_comp);
        return 1;
    }

    SocketPumpArgs pump_args;
    memset(&pump_args, 0, sizeof(pump_args));
    pump_args.sess = sess;
    pump_args.to_ffmpeg_fd = ff_stdin_fd;
    pump_args.codec = codec;
    pump_args.cur_w = in_w;
    pump_args.cur_h = in_h;
    pthread_mutex_init(&pump_args.cfg_lock, NULL);

    pthread_t pump_tid, reader_tid, worker_tid;
    pthread_create(&pump_tid, NULL, socket_to_ffmpeg_pump, &pump_args);

    FrameReaderArgs reader_args = {ff_stdout_fd, nv12_bytes, shared_nv12, read_nv12, PTHREAD_MUTEX_INITIALIZER, false, 0, false};
    pthread_create(&reader_tid, NULL, ffmpeg_frame_reader, &reader_args);

    worker.reader = &reader_args;
    pthread_create(&worker_tid, NULL, render_worker_thread, &worker);

    bool mouse_down = false;
    bool overlay_dirty = true;
    bool had_toast = false;
    bool had_ripple = false;
    bool first_frame_logged = false;
    double vaapi_start_ms = now_ms();
    double last_log_drain_ms = vaapi_start_ms;
    double last_wait_log_ms = vaapi_start_ms;
    double stats_start_ms = vaapi_start_ms;
    double hud_start_ms = vaapi_start_ms;
    uint64_t pres_total = 0;
    uint64_t pres_real = 0;
    uint64_t stats_pres_base = 0;
    uint64_t stats_real_pres_base = 0;
    uint64_t hud_pres_base = 0;
    uint64_t hud_real_pres_base = 0;
    uint64_t stats_drop_base = 0;
    int last_pres_fg = fg_mult;
    bool last_pres_turbo = false;
    double input_ms_sum = 0.0;
    uint64_t input_ms_cnt = 0;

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
    uint8_t ev[64];
    double aim_ignore_until_ms = 0.0;

    while (!pump_args.stop) {
        double t_loop0 = now_ms();

        /* 1. Automatic VAAPI -> CPU NV12 fallback if VAAPI fails or yields 0 frames after 1.6s */
        bool need_vaapi_fallback = false;
        if (use_vaapi && reader_args.decoded_frames == 0) {
            if (reader_args.stop || (t_loop0 - vaapi_start_ms) >= 1600.0) {
                need_vaapi_fallback = true;
            }
        } else if (reader_args.stop) {
            break;
        }

        if (need_vaapi_fallback) {
            drain_fd_logs(ff_stderr_fd, "ffmpeg-vaapi");
            printf("[Decoder] VAAPI no decodifico cuadros en este equipo -> respaldo automatico CPU-NV12 rapido.\n");
            fflush(stdout);
            use_vaapi = false;

            worker.stop = true;
            reader_args.stop = true;
            pthread_mutex_lock(&pump_args.cfg_lock);
            pump_args.pause_for_reconfig = true;
            if (pump_args.to_ffmpeg_fd >= 0) {
                close(pump_args.to_ffmpeg_fd);
                pump_args.to_ffmpeg_fd = -1;
            }
            pthread_mutex_unlock(&pump_args.cfg_lock);
            kill(ff_pid, SIGTERM);
            waitpid(ff_pid, NULL, 0);
            pthread_join(reader_tid, NULL);
            pthread_join(worker_tid, NULL);
            drain_fd_logs(ff_stderr_fd, "ffmpeg-vaapi");
            close(ff_stdout_fd);
            close(ff_stderr_fd);

            if (!spawn_ffmpeg(ff_path, in_w, in_h, codec, false,
                              &ff_pid, &ff_stdin_fd, &ff_stdout_fd, &ff_stderr_fd)) {
                pump_args.stop = true;
                break;
            }
            pthread_mutex_lock(&pump_args.cfg_lock);
            pump_args.ivf_hdr_sent = false;
            if (codec != SX_CODEC_AV1) {
                if (pump_args.last_cfg_pkt && pump_args.last_cfg_len > 0) {
                    write_all_fd(ff_stdin_fd, pump_args.last_cfg_pkt, pump_args.last_cfg_len);
                }
                if (pump_args.last_key_pkt && pump_args.last_key_len > 0) {
                    write_all_fd(ff_stdin_fd, pump_args.last_key_pkt, pump_args.last_key_len);
                }
            } else if (pump_args.last_cfg_pkt && pump_args.last_cfg_len > 0) {
                save_buf(&pump_args.av1_cfg_buf, &pump_args.av1_cfg_cap, &pump_args.av1_cfg_len,
                         pump_args.last_cfg_pkt, pump_args.last_cfg_len);
            }
            pump_args.to_ffmpeg_fd = ff_stdin_fd;
            pump_args.pause_for_reconfig = false;
            pthread_mutex_unlock(&pump_args.cfg_lock);

            reader_args.from_ffmpeg_fd = ff_stdout_fd;
            reader_args.has_new_frame = false;
            reader_args.decoded_frames = 0;
            reader_args.stop = false;
            pthread_create(&reader_tid, NULL, ffmpeg_frame_reader, &reader_args);

            worker.stop = false;
            pthread_create(&worker_tid, NULL, render_worker_thread, &worker);
            vaapi_start_ms = now_ms();
        }

        /* 2. Handle real-time phone rotation / resolution change (e.g. entering CoDM landscape) */
        bool do_reconfig = false;
        int new_w = 0, new_h = 0;
        uint8_t *cfg_copy = NULL;
        size_t cfg_len = 0;

        pthread_mutex_lock(&pump_args.cfg_lock);
        if (pump_args.pending_reconfig) {
            do_reconfig = true;
            new_w = pump_args.pending_w;
            new_h = pump_args.pending_h;
            if (pump_args.pending_cfg_pkt && pump_args.pending_cfg_len > 0) {
                cfg_len = pump_args.pending_cfg_len;
                cfg_copy = (uint8_t *)malloc(cfg_len);
                if (cfg_copy) memcpy(cfg_copy, pump_args.pending_cfg_pkt, cfg_len);
            }
            pump_args.pending_reconfig = false;
        }
        pthread_mutex_unlock(&pump_args.cfg_lock);

        if (pump_args.adb_dims_check) {
            pump_args.adb_dims_check = false;
            int dw = 0, dh = 0;
            if (sx_scrcpy_query_display_dims(sess, &dw, &dh)) {
                if ((dw > dh) != (in_w > in_h)) {
                    int rw = in_h, rh = in_w;
                    printf("[Pipeline] Rotacion detectada via ADB (%dx%d -> %dx%d fallback).\n",
                           in_w, in_h, rw, rh);
                    fflush(stdout);
                    pthread_mutex_lock(&pump_args.cfg_lock);
                    if (!pump_args.pending_reconfig) {
                        pump_args.pending_w = rw;
                        pump_args.pending_h = rh;
                        pump_args.pending_cfg_len = 0;
                        pump_args.pending_reconfig = true;
                        pump_args.pause_for_reconfig = true;
                    }
                    pthread_mutex_unlock(&pump_args.cfg_lock);
                }
            }
        }

        if (do_reconfig) {
            printf("[Pipeline] Rotacion/resolucion: %dx%d -> %dx%d (reconfigurando decoder, DG2-NV12 y mapeo...)\n",
                   in_w, in_h, new_w, new_h);
            fflush(stdout);

            sx_keymap_release_all(km, sess);
            if (mouse_down) {
                sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, 0, 0, 0);
                mouse_down = false;
            }
            if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(0);

            worker.stop = true;
            reader_args.stop = true;
            pthread_mutex_lock(&pump_args.cfg_lock);
            if (pump_args.to_ffmpeg_fd >= 0) {
                close(pump_args.to_ffmpeg_fd);
                pump_args.to_ffmpeg_fd = -1;
            }
            pthread_mutex_unlock(&pump_args.cfg_lock);
            kill(ff_pid, SIGTERM);
            waitpid(ff_pid, NULL, 0);
            pthread_join(reader_tid, NULL);
            pthread_join(worker_tid, NULL);
            drain_fd_logs(ff_stderr_fd, "ffmpeg");
            close(ff_stdout_fd);
            close(ff_stderr_fd);

            in_w = new_w;
            in_h = new_h;
            sess->screen_w = (uint16_t)in_w;
            sess->screen_h = (uint16_t)in_h;

            XessContext new_xess;
            sx_xess_init(&new_xess, NULL, in_w, in_h, xess->preset, xess->frame_gen_enabled);
            xess->input_width = in_w;
            xess->input_height = in_h;
            xess->output_width = new_xess.output_width;
            xess->output_height = new_xess.output_height;
            compute_render_dims(xess, fg_mult, &ren_w, &ren_h);

            sx_dg2_vk_shutdown(&vk_comp);
            if (sx_dg2_vk_init(&vk_comp, in_w, in_h, ren_w, ren_h, sharp)) {
                printf("[Vulkan-DG2] Reconfigurado NV12: %dx%d -> %dx%d (%s)\n",
                       in_w, in_h, ren_w, ren_h, vk_comp.device_name);
            } else {
                printf("[Vulkan-DG2] Respaldo CPU C NV12 tras rotacion (%dx%d -> %dx%d)\n",
                       in_w, in_h, ren_w, ren_h);
            }
            fflush(stdout);

            /* Sync swapped pointers back before realloc */
            shared_nv12 = reader_args.shared_nv12;
            read_nv12 = reader_args.read_nv12;
            nv12_bytes = (size_t)in_w * (size_t)in_h * 3u / 2u;
            out_bytes = (size_t)ren_w * (size_t)ren_h * 4u;
            free_worker_buffers(&worker);
            shared_nv12 = (uint8_t *)realloc(shared_nv12, nv12_bytes);
            read_nv12 = (uint8_t *)realloc(read_nv12, nv12_bytes);
            worker.in_w = in_w;
            worker.in_h = in_h;
            worker.ren_w = ren_w;
            worker.ren_h = ren_h;
            worker.nv12_bytes = nv12_bytes;
            worker.out_bytes = out_bytes;
            worker.vk_active = vk_comp.initialized;
            if (!shared_nv12 || !read_nv12 || !alloc_worker_buffers(&worker)) {
                free(cfg_copy);
                pump_args.stop = true;
                break;
            }
            memset(shared_nv12, 0, nv12_bytes);
            memset(read_nv12, 0, nv12_bytes);

            if (tex) sdl.DestroyTexture(tex);
            tex = sdl.CreateTexture(ren, SX_SDL_PIXELFORMAT_ABGR8888,
                                    SX_SDL_TEXTUREACCESS_STREAMING, ren_w, ren_h);
            compute_window_size_for_video(ren_w, ren_h, &win_w, &win_h);
            if (sdl.SetWindowSize) sdl.SetWindowSize(win, win_w, win_h);
            snprintf(title, sizeof(title), "scrcpy [%s] - %s %s (%dx%d -> %dx%d | FG %dx)",
                     sess->device_name[0] ? sess->device_name : sess->serial,
                     vk_comp.initialized ? "DG2-VRAM" : "CPU-4T",
                     codec_name(codec), in_w, in_h, ren_w, ren_h, fg_mult);
            if (sdl.SetWindowTitle) sdl.SetWindowTitle(win, title);

            if (!spawn_ffmpeg(ff_path, in_w, in_h, codec, use_vaapi,
                              &ff_pid, &ff_stdin_fd, &ff_stdout_fd, &ff_stderr_fd)) {
                free(cfg_copy);
                pump_args.stop = true;
                break;
            }
            if (codec != SX_CODEC_AV1 && cfg_copy && cfg_len > 0) {
                write_all_fd(ff_stdin_fd, cfg_copy, cfg_len);
            }
            free(cfg_copy);

            reader_args.from_ffmpeg_fd = ff_stdout_fd;
            reader_args.frame_bytes = nv12_bytes;
            reader_args.shared_nv12 = shared_nv12;
            reader_args.read_nv12 = read_nv12;
            reader_args.has_new_frame = false;
            reader_args.decoded_frames = 0;
            reader_args.stop = false;
            pthread_create(&reader_tid, NULL, ffmpeg_frame_reader, &reader_args);

            worker.stop = false;
            pthread_create(&worker_tid, NULL, render_worker_thread, &worker);

            pthread_mutex_lock(&pump_args.cfg_lock);
            pump_args.to_ffmpeg_fd = ff_stdin_fd;
            pump_args.cur_w = in_w;
            pump_args.cur_h = in_h;
            pump_args.ivf_hdr_sent = false;
            pump_args.last_key_len = 0;
            pump_args.pause_for_reconfig = false;
            pthread_mutex_unlock(&pump_args.cfg_lock);

            vaapi_start_ms = now_ms();
            char tmsg[96];
            if (in_w > in_h && km->count > 0) {
                snprintf(tmsg, sizeof(tmsg), "CODM %dx%d - %d TECLAS (TAB: AIM/LMB/RMB)", in_w, in_h, km->count);
            } else if (in_w > in_h) {
                snprintf(tmsg, sizeof(tmsg), "ROTACION %dx%d - SIN TECLAS (F2 / PRESET CODM)", in_w, in_h);
            } else {
                snprintf(tmsg, sizeof(tmsg), "ROTACION %dx%d - MAPEO ACTUALIZADO", in_w, in_h);
            }
            overlay_toast(&ov, tmsg);
            overlay_dirty = true;
        }

        /* 3. Fast stdin commands + throttled 20Hz log draining */
        check_stdin_commands(km, sess, &ov, &sdl, keymap_path, in_w, in_h, &overlay_dirty, &pump_args.stop);
        if ((t_loop0 - last_log_drain_ms) >= 50.0) {
            drain_fd_logs(ff_stderr_fd, "ffmpeg");
            sx_scrcpy_drain_control_in(sess);
            sx_scrcpy_drain_server_logs(sess);
            sx_adb_pipe_drain_logs(&sess->adb_pipe);
            last_log_drain_ms = t_loop0;
            if (sess->scrcpy_inject_denied && !ov.inject_blocked) {
                ov.inject_blocked = true;
                overlay_toast(&ov, "XIAOMI BLOQUEO TOQUE: ACTIVA AJUSTES DE SEGURIDAD");
                overlay_dirty = true;
            }
        }

        /* 4. ULTRA-LOW-LATENCY input batch with coalesced mouse aim deltas */
        float aim_dx = 0.0f, aim_dy = 0.0f;
        bool had_ev = false;
        while (sdl.PollEvent(ev)) {
            had_ev = true;
            uint32_t ev_type = *(uint32_t *)ev;
            if (ev_type == SX_SDL_QUIT) {
                pump_args.stop = true;
                break;
            } else if (ev_type == SX_SDL_WINDOWEVENT) {
                uint8_t wev = ev[12];
                if (wev == SX_SDL_WINDOWEVENT_FOCUS_LOST) {
                    sx_keymap_release_all(km, sess);
                    aim_dx = 0.0f;
                    aim_dy = 0.0f;
                    if (mouse_down) {
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, 0, 0, 0);
                        mouse_down = false;
                    }
                    if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(0);
                    overlay_dirty = true;
                }
            } else if (ev_type == SX_SDL_KEYDOWN || ev_type == SX_SDL_KEYUP) {
                uint8_t repeat = ev[13];
                if (repeat) continue;
                int32_t sym = *(int32_t *)(ev + 20);
                bool is_down = (ev_type == SX_SDL_KEYDOWN);
                char kname[32];
                normalize_sdl_key(sdl.GetKeyName(sym), kname, sizeof(kname));

                if (is_down && strcasecmp(kname, "F1") == 0) {
                    ov.show_overlay = !ov.show_overlay;
                    overlay_dirty = true;
                    continue;
                }
                if (is_down && strcasecmp(kname, "F3") == 0) {
                    ov.show_fps = !ov.show_fps;
                    overlay_toast(&ov, ov.show_fps ? "FPS HUD ON" : "FPS HUD OFF");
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
                        sx_keymap_release_all(km, sess);
                        if (mouse_down) {
                            sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, 0, 0, 0);
                            mouse_down = false;
                        }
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

                if (ov.edit_mode) {
                    if (!is_down) continue;
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    SxSdlRect vp;
                    compute_video_viewport(cw, ch, ren_w, ren_h, &vp);
                    int cur_x = vp.x + vp.w / 2, cur_y = vp.y + vp.h / 2;
                    if (sdl.GetMouseState) sdl.GetMouseState(&cur_x, &cur_y);
                    float cnx = 0.5f, cny = 0.5f;
                    window_to_norm_vp(cur_x, cur_y, &vp, &cnx, &cny);
                    if (cnx < 0.02f) cnx = 0.02f; else if (cnx > 0.98f) cnx = 0.98f;
                    if (cny < 0.04f) cny = 0.04f; else if (cny > 0.98f) cny = 0.98f;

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

                if (is_down && strcasecmp(kname, "Escape") == 0 && km->aim_engaged) {
                    sx_keymap_release_all(km, sess);
                    aim_dx = 0.0f;
                    aim_dy = 0.0f;
                    if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(0);
                    printf("[Keymap] AIM desactivado con ESC.\n");
                    fflush(stdout);
                    overlay_dirty = true;
                    continue;
                }
                bool prev_aim = km->aim_engaged;
                sx_keymap_handle_key(km, sess, kname, is_down);
                overlay_dirty = true;
                if (km->aim_engaged != prev_aim) {
                    aim_dx = 0.0f;
                    aim_dy = 0.0f;
                    if (km->aim_engaged) aim_ignore_until_ms = now_ms() + 80.0;
                    if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(km->aim_engaged ? 1 : 0);
                    printf("[Keymap] AIM %s (%dx%d).\n",
                           km->aim_engaged ? "ACTIVO (LMB/RMB/mouse 360)" : "DESACTIVADO",
                           in_w, in_h);
                    fflush(stdout);
                }
            } else if (ev_type == SX_SDL_MOUSEMOTION) {
                uint32_t mstate = *(uint32_t *)(ev + 16);
                int32_t mx = *(int32_t *)(ev + 20);
                int32_t my = *(int32_t *)(ev + 24);
                int32_t dx = *(int32_t *)(ev + 28);
                int32_t dy = *(int32_t *)(ev + 32);

                if (ov.edit_mode) {
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    SxSdlRect vp;
                    compute_video_viewport(cw, ch, ren_w, ren_h, &vp);
                    float nx = 0.5f, ny = 0.5f;
                    window_to_norm_vp(mx, my, &vp, &nx, &ny);
                    if (ov.resizing_dpad && ov.selected_idx >= 0 && ov.selected_idx < km->count &&
                        km->bindings[ov.selected_idx].type == BIND_DPAD) {
                        if ((mstate & 1u) == 0) {
                            ov.resizing_dpad = false;
                            save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                        } else {
                            KeyBinding *b = &km->bindings[ov.selected_idx];
                            float bcx = (float)vp.x + b->nx * (float)vp.w;
                            float bcy = (float)vp.y + b->ny * (float)vp.h;
                            float dist = sqrtf(((float)mx - bcx) * ((float)mx - bcx) +
                                               ((float)my - bcy) * ((float)my - bcy));
                            float min_dim = (vp.w < vp.h) ? (float)vp.w : (float)vp.h;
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
                            km->bindings[ov.drag_idx].nx = nx < 0.02f ? 0.02f : (nx > 0.98f ? 0.98f : nx);
                            km->bindings[ov.drag_idx].ny = ny < 0.04f ? 0.04f : (ny > 0.98f ? 0.98f : ny);
                        }
                        overlay_dirty = true;
                    }
                    continue;
                }

                if (km->aim_engaged) {
                    if (t_loop0 >= aim_ignore_until_ms &&
                        dx >= -160 && dx <= 160 && dy >= -160 && dy <= 160) {
                        aim_dx += (float)dx;
                        aim_dy += (float)dy;
                    }
                } else if (mouse_down) {
                    int cw = win_w, ch = win_h;
                    sdl.GetWindowSize(win, &cw, &ch);
                    SxSdlRect vp;
                    compute_video_viewport(cw, ch, ren_w, ren_h, &vp);
                    float nx = 0.5f, ny = 0.5f;
                    window_to_norm_vp(mx, my, &vp, &nx, &ny);
                    int32_t px = (int32_t)(nx * (float)(in_w > 1 ? in_w - 1 : 0));
                    int32_t py = (int32_t)(ny * (float)(in_h > 1 ? in_h - 1 : 0));
                    if ((mstate & 1u) == 0) {
                        mouse_down = false;
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, px, py, 0);
                    } else {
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
                SxSdlRect vp;
                compute_video_viewport(cw, ch, ren_w, ren_h, &vp);
                float nx = 0.5f, ny = 0.5f;
                window_to_norm_vp(mx, my, &vp, &nx, &ny);
                float cnx = (nx < 0.02f) ? 0.02f : (nx > 0.98f ? 0.98f : nx);
                float cny = (ny < 0.04f) ? 0.04f : (ny > 0.98f ? 0.98f : ny);
                const char *mname = sdl_button_to_name(btn);

                if (ov.edit_mode) {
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
                            ov.selected_idx = sx_keymap_add_binding(km, BIND_TAP, mname, def_lbl, ov.pending_nx, ov.pending_ny);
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
                            if (sx_overlay_hit_delete_badge(km, ov.selected_idx, mx, my, &vp)) {
                                if (sx_keymap_remove_binding(km, ov.selected_idx)) {
                                    ov.selected_idx = -1;
                                    save_keymap_and_notify(km, keymap_path, in_w, in_h, &ov);
                                    overlay_toast(&ov, "BOTON ELIMINADO");
                                }
                                overlay_dirty = true;
                                continue;
                            }
                            if (sx_overlay_hit_dpad_resize(km, ov.selected_idx, mx, my, &vp)) {
                                ov.resizing_dpad = true;
                                ov.drag_idx = -1;
                                overlay_dirty = true;
                                continue;
                            }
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

                            int hit = sx_overlay_hit_test(km, mx, my, &vp);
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
                        if (km->aim_engaged != prev_aim) {
                            aim_dx = 0.0f;
                            aim_dy = 0.0f;
                            if (km->aim_engaged) aim_ignore_until_ms = now_ms() + 80.0;
                            if (sdl.SetRelativeMouseMode) {
                                sdl.SetRelativeMouseMode(km->aim_engaged ? 1 : 0);
                            }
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
        /* Flush coalesced mouse aim delta as ONE ultra-fast TCP packet! */
        if (km->aim_engaged && (aim_dx != 0.0f || aim_dy != 0.0f)) {
            sx_keymap_handle_mouse_delta(km, sess, aim_dx, aim_dy);
        }
        if (had_ev) {
            input_ms_sum += (now_ms() - t_loop0);
            input_ms_cnt++;
        }

        if (pump_args.stop) break;

        double t_now = now_ms();

        /* Track expiring toast/ripple so cached overlay texture refreshes cleanly once */
        bool toast_active = (ov.toast[0] != '\0' && t_now < ov.toast_until_ms);
        bool ripple_active = (ov.has_ripple && t_now < ov.ripple_until_ms);
        if ((had_toast && !toast_active) || (had_ripple && !ripple_active) || ripple_active) {
            overlay_dirty = true;
        }
        had_toast = toast_active;
        had_ripple = ripple_active;

        if (worker.diag_pending) {
            worker.diag_pending = false;
            printf("[Diag] Frame: in_nonblack=%d/32, out_nonblack=%d/32 (used_vk=%d, fg=%dx, %dx%d->%dx%d)\n",
                   worker.diag_in_nb, worker.diag_out_nb, worker.diag_used_vk ? 1 : 0,
                   worker.eff_fg, in_w, in_h, ren_w, ren_h);
            fflush(stdout);
        }
        if (worker.fg_delta_pending) {
            worker.fg_delta_pending = false;
            float d = worker.fg_delta_050_vs_real;
            printf("[FG-Check] delta_050_vs_real=%.2f (%s)\n",
                   d, d > 0.25f ? "OK: cuadros distintos" : "escena estatica");
            fflush(stdout);
        }

        /* 5. Present next due frame from paced 6-slot FIFO ring (TRUE display timing & FPS!) */
        bool got_frame = false;
        bool disp_is_real = false;
        int cur_q_len = 0;
        pthread_mutex_lock(&worker.out_lock);
        cur_q_len = worker.q_count;
        if (worker.q_count > 0 && (t_now >= worker.q_due_ms[worker.q_head] || worker.q_count >= SX_OUT_RING_CAP)) {
            int next_disp = worker.q_slot[worker.q_head];
            disp_is_real = worker.q_is_real[worker.q_head];
            last_pres_fg = worker.q_fg_eff[worker.q_head];
            last_pres_turbo = worker.q_turbo[worker.q_head];
            worker.q_head = (worker.q_head + 1) % SX_OUT_RING_CAP;
            worker.q_count--;
            worker.free_slots[worker.free_count++] = worker.disp_slot;
            worker.disp_slot = next_disp;
            cur_q_len = worker.q_count;
            got_frame = true;
        }
        pthread_mutex_unlock(&worker.out_lock);

        if (got_frame) {
            present_with_cached_overlay(&sdl, win, ren, tex, &overlay_tex, &ov_tex_w, &ov_tex_h,
                                        worker.out_slots[worker.disp_slot], ren_w, ren_h,
                                        true, &overlay_dirty, &ov_api, km, &ov, win_w, win_h, t_now);
            pres_total++;
            if (disp_is_real) pres_real++;
            if (!first_frame_logged && pres_real > 0) {
                first_frame_logged = true;
                printf("[Pipeline] Primer cuadro renderizado (%dx%d -> %dx%d, %s, codec=%s, dec=%s, FG %dx).\n",
                       in_w, in_h, ren_w, ren_h, worker.vk_active ? "DG2-NV12" : "CPU-NV12",
                       codec_name(codec), use_vaapi ? "VAAPI" : "CPU-NV12", fg_mult);
                fflush(stdout);
                stats_start_ms = t_now;
                hud_start_ms = t_now;
                stats_pres_base = pres_total;
                stats_real_pres_base = pres_real;
                hud_pres_base = pres_total;
                hud_real_pres_base = pres_real;
            }
        } else {
            if (first_frame_logged && overlay_dirty) {
                present_with_cached_overlay(&sdl, win, ren, tex, &overlay_tex, &ov_tex_w, &ov_tex_h,
                                            NULL, ren_w, ren_h, false, &overlay_dirty,
                                            &ov_api, km, &ov, win_w, win_h, t_now);
            }
            if (!first_frame_logged && (t_now - last_wait_log_ms) >= 2000.0) {
                printf("[Pipeline] Esperando primer cuadro (paquetes=%llu, codec=%s, dec=%s)...\n",
                       (unsigned long long)pump_args.packet_count, codec_name(codec),
                       use_vaapi ? "VAAPI" : "CPU-NV12");
                fflush(stdout);
                last_wait_log_ms = t_now;
                sdl.RenderClear(ren);
                sdl.RenderPresent(ren);
            }
            struct timespec ts = {0, 400000}; /* 0.4ms pacing for ultra-even 160 FPS & <1ms input */
            nanosleep(&ts, NULL);
        }

        /* Refresh in-window FPS HUD every 250ms using TRUE SDL_RenderPresent counts */
        if (first_frame_logged && (t_now - hud_start_ms) >= 250.0) {
            double hsecs = (t_now - hud_start_ms) / 1000.0;
            ov.fps_shown = (float)((double)(pres_total - hud_pres_base) / hsecs);
            ov.fps_real = (float)((double)(pres_real - hud_real_pres_base) / hsecs);
            ov.fps_fg_eff = last_pres_fg;
            ov.fps_turbo = last_pres_turbo;
            ov.fps_frame_ms = (float)worker.ema_worker_ms;
            hud_start_ms = t_now;
            hud_pres_base = pres_total;
            hud_real_pres_base = pres_real;
            if (ov.show_fps) overlay_dirty = true;
        }

        if (first_frame_logged && (t_now - stats_start_ms) >= 2000.0) {
            double secs = (t_now - stats_start_ms) / 1000.0;
            uint64_t d_now = worker.dropped_subframes;
            double fps_real = (double)(pres_real - stats_real_pres_base) / secs;
            double fps_disp = (double)(pres_total - stats_pres_base) / secs;
            uint64_t d_delta = d_now - stats_drop_base;
            double avg_in = (input_ms_cnt > 0) ? (input_ms_sum / (double)input_ms_cnt) : 0.0;
            printf("[Pipeline] FPS pantalla=%.1f (reales=%.1f) | worker=%.1fms (mv=%.1fms ren=%.1fms) | drop=%llu | cola=%d | input=%.2fms | FG=%dx%s (cfg %dx) | %s/%s | %dx%d->%dx%d (%s)\n",
                   fps_disp, fps_real, worker.ema_worker_ms, worker.ema_mv_ms, worker.ema_ren_ms,
                   (unsigned long long)d_delta, cur_q_len, avg_in,
                   worker.eff_fg, worker.turbo_active ? " TURBO" : "", fg_mult,
                   codec_name(codec), use_vaapi ? "VAAPI" : "CPU-NV12",
                   in_w, in_h, ren_w, ren_h,
                   worker.vk_active ? (vk_comp.use_staging ? "DG2-VRAM" : "DG2-NV12") : "CPU-6T");
            fflush(stdout);
            stats_start_ms = t_now;
            stats_pres_base = pres_total;
            stats_real_pres_base = pres_real;
            stats_drop_base = d_now;
            input_ms_sum = 0.0;
            input_ms_cnt = 0;
        }
    }

    sx_keymap_release_all(km, sess);
    if (mouse_down) {
        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, 1, 0, 0, 0);
        mouse_down = false;
    }
    if (sdl.SetRelativeMouseMode) sdl.SetRelativeMouseMode(0);

    sx_scrcpy_drain_server_logs(sess);
    drain_fd_logs(ff_stderr_fd, "ffmpeg");
    bool retry_no_opts = (pump_args.packet_count == 0 && sess->used_codec_opts);

    pump_args.stop = true;
    pump_args.pause_for_reconfig = false;
    worker.stop = true;
    reader_args.stop = true;
    shutdown(sess->video_fd, SHUT_RDWR);
    if (ff_pid > 0) {
        kill(ff_pid, SIGTERM);
        waitpid(ff_pid, NULL, 0);
    }
    if (ff_stdout_fd >= 0) close(ff_stdout_fd);
    if (ff_stderr_fd >= 0) close(ff_stderr_fd);
    pthread_join(pump_tid, NULL);
    pthread_join(reader_tid, NULL);
    pthread_join(worker_tid, NULL);

    /* Sync swapped pointers back so every allocation is freed exactly once */
    shared_nv12 = reader_args.shared_nv12;
    read_nv12 = reader_args.read_nv12;
    pthread_mutex_destroy(&worker.out_lock);
    pthread_mutex_destroy(&reader_args.lock);
    pthread_mutex_destroy(&pump_args.cfg_lock);
    free(pump_args.pending_cfg_pkt);
    free(pump_args.last_cfg_pkt);
    free(pump_args.last_key_pkt);
    free(pump_args.av1_cfg_buf);
    free_worker_buffers(&worker);
    free(shared_nv12);
    free(read_nv12);

    if (overlay_tex) sdl.DestroyTexture(overlay_tex);
    if (tex) sdl.DestroyTexture(tex);
    if (ren) sdl.DestroyRenderer(ren);
    if (win) sdl.DestroyWindow(win);
    sdl.Quit();
    dlclose(sdl.lib);

    sx_dg2_vk_shutdown(&vk_comp);

    return retry_no_opts ? SX_PIPELINE_RETRY_NO_OPTS : 0;
}
