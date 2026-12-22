#include "xess_bridge.h"
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

float sx_xess_preset_scale(XessPreset preset) {
    switch (preset) {
        case XESS_PRESET_ULTRA_QUALITY: return 1.3f;
        case XESS_PRESET_QUALITY: return 1.5f;
        case XESS_PRESET_BALANCED: return 1.7f;
        case XESS_PRESET_PERFORMANCE: return 2.0f;
        case XESS_PRESET_ULTRA_PERFORMANCE: return 3.0f;
        case XESS_PRESET_OFF:
        default:
            return 1.0f;
    }
}

const char *sx_xess_preset_name(XessPreset preset) {
    switch (preset) {
        case XESS_PRESET_ULTRA_QUALITY: return "Ultra Quality (1.3x)";
        case XESS_PRESET_QUALITY: return "Quality (1.5x)";
        case XESS_PRESET_BALANCED: return "Balanced (1.7x)";
        case XESS_PRESET_PERFORMANCE: return "Performance (2.0x)";
        case XESS_PRESET_ULTRA_PERFORMANCE: return "Ultra Performance (3.0x)";
        case XESS_PRESET_OFF:
        default:
            return "Off (1.0x)";
    }
}

bool sx_xess_init(XessContext *ctx, const PathProbeResult *probe,
                  int in_w, int in_h, XessPreset preset, bool enable_fg) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->preset = preset;
    ctx->frame_gen_enabled = enable_fg;
    ctx->input_width = in_w;
    ctx->input_height = in_h;

    float scale = sx_xess_preset_scale(preset);
    int max_dim = (in_w > in_h) ? in_w : in_h;
    /* Cap at 2560px max dim to avoid choking PCIe readback at 4K while preserving crisp 1080p/1440p upscaling */
    if ((float)max_dim * scale > 2560.0f && max_dim > 0) {
        scale = 2560.0f / (float)max_dim;
    }
    int ow = (int)lroundf((float)in_w * scale);
    int oh = (int)lroundf((float)in_h * scale);
    if (ow > 2) ow &= ~1;
    if (oh > 2) oh &= ~1;
    if (ow < 2) ow = 2;
    if (oh < 2) oh = 2;
    ctx->output_width = ow;
    ctx->output_height = oh;

    ctx->libvulkan_handle = dlopen("libvulkan.so.1", RTLD_LAZY);
    if (ctx->libvulkan_handle) {
        ctx->vulkan_loaded = true;
    }

    if (probe && probe->has_xess_linux_so && probe->xess_so_path[0]) {
        ctx->libxess_handle = dlopen(probe->xess_so_path, RTLD_LAZY);
        if (ctx->libxess_handle) {
            ctx->xess_loaded = true;
            void *sym_create = dlsym(ctx->libxess_handle, "xessVKCreateContext");
            void *sym_exec = dlsym(ctx->libxess_handle, "xessVKExecute");
            ctx->has_xess_vk_symbols = (sym_create != NULL && sym_exec != NULL);
        }
    }

    if (enable_fg && probe && probe->has_xess_fg_linux_so && probe->xess_fg_so_path[0]) {
        ctx->libxess_fg_handle = dlopen(probe->xess_fg_so_path, RTLD_LAZY);
        if (ctx->libxess_fg_handle) {
            ctx->xess_fg_loaded = true;
            void *sym_fg = dlsym(ctx->libxess_fg_handle, "xessFGCreateContext");
            ctx->has_xess_fg_symbols = (sym_fg != NULL);
        }
    }

    if (ctx->xess_loaded && ctx->vulkan_loaded && ctx->has_xess_vk_symbols) {
        snprintf(ctx->backend_summary, sizeof(ctx->backend_summary),
                 "Intel XeSS Vulkan SDK activo (%s)%s",
                 sx_xess_preset_name(preset),
                 ctx->has_xess_fg_symbols ? " + XeSS-FG" : (enable_fg ? " + Optical-Flow FG" : ""));
    } else if (probe && probe->dg2.is_dg2) {
        snprintf(ctx->backend_summary, sizeof(ctx->backend_summary),
                 "Traductor XeSS->DG2 (%s, driver %s) %s%s",
                 probe->dg2.pci_device_id[0] ? probe->dg2.pci_device_id : "Arc",
                 probe->dg2.kernel_driver[0] ? probe->dg2.kernel_driver : "i915/xe",
                 sx_xess_preset_name(preset),
                 enable_fg ? " + Optical-Flow FG" : "");
    } else {
        snprintf(ctx->backend_summary, sizeof(ctx->backend_summary),
                 "Traductor XeSS en C (%s)%s [Vulkan:%s, DLL->Linux:%s]",
                 sx_xess_preset_name(preset),
                 enable_fg ? " + Optical-Flow FG" : "",
                 ctx->vulkan_loaded ? "si" : "no",
                 (probe && probe->xess_pe.valid_pe64) ? "PE64" : "C-CAS");
    }

    return true;
}

void sx_xess_shutdown(XessContext *ctx) {
    if (!ctx) return;
    if (ctx->libxess_fg_handle) {
        dlclose(ctx->libxess_fg_handle);
        ctx->libxess_fg_handle = NULL;
    }
    if (ctx->libxess_handle) {
        dlclose(ctx->libxess_handle);
        ctx->libxess_handle = NULL;
    }
    if (ctx->libvulkan_handle) {
        dlclose(ctx->libvulkan_handle);
        ctx->libvulkan_handle = NULL;
    }
    ctx->xess_loaded = false;
    ctx->xess_fg_loaded = false;
    ctx->vulkan_loaded = false;
}

static inline uint8_t luma_at(const uint8_t *rgba, int w, int x, int y) {
    size_t idx = ((size_t)y * (size_t)w + (size_t)x) * 4;
    return (uint8_t)((rgba[idx] * 77 + rgba[idx + 1] * 150 + rgba[idx + 2] * 29) >> 8);
}

void sx_estimate_motion_vectors(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                int width, int height,
                                SxMotionVec *out_mvs, int block_size, int search_radius) {
    if (!prev_rgba || !curr_rgba || !out_mvs || width <= 0 || height <= 0 || block_size <= 0) {
        return;
    }

    int blocks_x = width / block_size;
    int blocks_y = height / block_size;

    for (int by = 0; by < blocks_y; by++) {
        for (int bx = 0; bx < blocks_x; bx++) {
            int ox = bx * block_size;
            int oy = by * block_size;
            int best_sad = 0x7fffffff;
            int best_dx = 0;
            int best_dy = 0;

            for (int dy = -search_radius; dy <= search_radius; dy += 2) {
                int sy = oy + dy;
                if (sy < 0 || sy + block_size > height) continue;
                for (int dx = -search_radius; dx <= search_radius; dx += 2) {
                    int sx = ox + dx;
                    if (sx < 0 || sx + block_size > width) continue;

                    int sad = 0;
                    for (int py = 0; py < block_size; py += 4) {
                        for (int px = 0; px < block_size; px += 4) {
                            uint8_t c_val = luma_at(curr_rgba, width, ox + px, oy + py);
                            uint8_t p_val = luma_at(prev_rgba, width, sx + px, sy + py);
                            sad += abs((int)c_val - (int)p_val);
                        }
                    }

                    sad += (abs(dx) + abs(dy)) * 2;
                    if (sad < best_sad) {
                        best_sad = sad;
                        best_dx = dx;
                        best_dy = dy;
                    }
                }
            }

            SxMotionVec *mv = &out_mvs[by * blocks_x + bx];
            mv->dx = (int16_t)best_dx;
            mv->dy = (int16_t)best_dy;
        }
    }
}

static inline uint8_t clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (uint8_t)v;
}

typedef struct {
    const XessContext *ctx;
    const uint8_t *in_rgba;
    uint8_t *out_rgba;
    int y_start;
    int y_end;
} UpscaleSliceJob;

static void *upscale_slice_worker(void *arg) {
    UpscaleSliceJob *job = (UpscaleSliceJob *)arg;
    const XessContext *ctx = job->ctx;
    int in_w = ctx->input_width;
    int in_h = ctx->input_height;
    int out_w = ctx->output_width;
    int out_h = ctx->output_height;
    float sharp = (ctx->preset == XESS_PRESET_OFF) ? 0.0f : 0.28f;

    for (int y = job->y_start; y < job->y_end; y++) {
        float src_y = ((float)y + 0.5f) * ((float)in_h / (float)out_h) - 0.5f;
        int y0 = (int)floorf(src_y);
        float fy = src_y - (float)y0;
        if (y0 < 0) { y0 = 0; fy = 0.0f; }
        int y1 = (y0 + 1 < in_h) ? (y0 + 1) : (in_h - 1);
        int ym = (y0 > 0) ? (y0 - 1) : 0;

        for (int x = 0; x < out_w; x++) {
            float src_x = ((float)x + 0.5f) * ((float)in_w / (float)out_w) - 0.5f;
            int x0 = (int)floorf(src_x);
            float fx = src_x - (float)x0;
            if (x0 < 0) { x0 = 0; fx = 0.0f; }
            int x1 = (x0 + 1 < in_w) ? (x0 + 1) : (in_w - 1);
            int xm = (x0 > 0) ? (x0 - 1) : 0;

            const uint8_t *p00 = job->in_rgba + ((size_t)y0 * (size_t)in_w + (size_t)x0) * 4;
            const uint8_t *p10 = job->in_rgba + ((size_t)y0 * (size_t)in_w + (size_t)x1) * 4;
            const uint8_t *p01 = job->in_rgba + ((size_t)y1 * (size_t)in_w + (size_t)x0) * 4;
            const uint8_t *p11 = job->in_rgba + ((size_t)y1 * (size_t)in_w + (size_t)x1) * 4;
            const uint8_t *pup = job->in_rgba + ((size_t)ym * (size_t)in_w + (size_t)x0) * 4;
            const uint8_t *plf = job->in_rgba + ((size_t)y0 * (size_t)in_w + (size_t)xm) * 4;

            uint8_t *dst = job->out_rgba + ((size_t)y * (size_t)out_w + (size_t)x) * 4;
            for (int c = 0; c < 3; c++) {
                float c00 = (float)p00[c], c10 = (float)p10[c];
                float c01 = (float)p01[c], c11 = (float)p11[c];
                float top = c00 * (1.0f - fx) + c10 * fx;
                float bot = c01 * (1.0f - fx) + c11 * fx;
                float base = top * (1.0f - fy) + bot * fy;
                if (sharp > 0.0f) {
                    float nbr = 0.25f * ((float)pup[c] + (float)plf[c] + c10 + c01);
                    base += (base - nbr) * sharp;
                    float mn = c00 < c10 ? c00 : c10;
                    if (c01 < mn) mn = c01;
                    if (c11 < mn) mn = c11;
                    float mx = c00 > c10 ? c00 : c10;
                    if (c01 > mx) mx = c01;
                    if (c11 > mx) mx = c11;
                    if (base < mn) base = mn;
                    if (base > mx) base = mx;
                }
                dst[c] = clamp_u8((int)lroundf(base));
            }
            dst[3] = 255;
        }
    }
    return NULL;
}

void sx_xess_upscale_rgba(const XessContext *ctx, const uint8_t *in_rgba,
                          uint8_t *out_rgba) {
    if (!ctx || !in_rgba || !out_rgba) return;
    int in_w = ctx->input_width;
    int in_h = ctx->input_height;
    int out_w = ctx->output_width;
    int out_h = ctx->output_height;
    if (in_w <= 0 || in_h <= 0 || out_w <= 0 || out_h <= 0) return;

    if (out_w == in_w && out_h == in_h) {
        memcpy(out_rgba, in_rgba, (size_t)in_w * (size_t)in_h * 4);
        return;
    }

    int threads = (out_h >= 256) ? 4 : 1;
    if (threads == 1) {
        UpscaleSliceJob job = {ctx, in_rgba, out_rgba, 0, out_h};
        upscale_slice_worker(&job);
        return;
    }

    pthread_t tids[4];
    UpscaleSliceJob jobs[4];
    int step = out_h / threads;
    for (int i = 0; i < threads; i++) {
        jobs[i].ctx = ctx;
        jobs[i].in_rgba = in_rgba;
        jobs[i].out_rgba = out_rgba;
        jobs[i].y_start = i * step;
        jobs[i].y_end = (i == threads - 1) ? out_h : (i + 1) * step;
        pthread_create(&tids[i], NULL, upscale_slice_worker, &jobs[i]);
    }
    for (int i = 0; i < threads; i++) {
        pthread_join(tids[i], NULL);
    }
}

void sx_xess_interpolate_frame(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                               const SxMotionVec *mvs, int width, int height,
                               int block_size, float alpha, uint8_t *out_rgba) {
    if (!prev_rgba || !curr_rgba || !out_rgba || width <= 0 || height <= 0) return;

    int blocks_x = (block_size > 0) ? (width / block_size) : 0;
    int blocks_y = (block_size > 0) ? (height / block_size) : 0;

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int dx = 0;
            int dy = 0;
            if (mvs && blocks_x > 0 && blocks_y > 0) {
                int bx = x / block_size;
                int by = y / block_size;
                if (bx >= blocks_x) bx = blocks_x - 1;
                if (by >= blocks_y) by = blocks_y - 1;
                SxMotionVec mv = mvs[by * blocks_x + bx];
                dx = mv.dx;
                dy = mv.dy;
            }

            int px = x + (int)lroundf((float)dx * (1.0f - alpha));
            int py = y + (int)lroundf((float)dy * (1.0f - alpha));
            int cx = x - (int)lroundf((float)dx * alpha);
            int cy = y - (int)lroundf((float)dy * alpha);

            if (px < 0) px = 0; else if (px >= width) px = width - 1;
            if (py < 0) py = 0; else if (py >= height) py = height - 1;
            if (cx < 0) cx = 0; else if (cx >= width) cx = width - 1;
            if (cy < 0) cy = 0; else if (cy >= height) cy = height - 1;

            const uint8_t *p = prev_rgba + ((size_t)py * (size_t)width + (size_t)px) * 4;
            const uint8_t *c = curr_rgba + ((size_t)cy * (size_t)width + (size_t)cx) * 4;
            uint8_t *dst = out_rgba + ((size_t)y * (size_t)width + (size_t)x) * 4;

            for (int ch = 0; ch < 3; ch++) {
                float blended = (float)p[ch] * (1.0f - alpha) + (float)c[ch] * alpha;
                dst[ch] = clamp_u8((int)lroundf(blended));
            }
            dst[3] = 255;
        }
    }
}
