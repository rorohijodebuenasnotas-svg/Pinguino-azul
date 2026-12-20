#ifndef SCRCPY_XESS_BRIDGE_H
#define SCRCPY_XESS_BRIDGE_H

#include "common.h"

typedef struct {
    int16_t dx;
    int16_t dy;
} SxMotionVec;

typedef struct {
    void *libxess_handle;
    void *libxess_fg_handle;
    void *libvulkan_handle;
    bool xess_loaded;
    bool xess_fg_loaded;
    bool vulkan_loaded;
    bool has_xess_vk_symbols;
    bool has_xess_fg_symbols;
    XessPreset preset;
    bool frame_gen_enabled;
    int input_width;
    int input_height;
    int output_width;
    int output_height;
    char backend_summary[256];
} XessContext;

bool sx_xess_init(XessContext *ctx, const PathProbeResult *probe,
                  int in_w, int in_h, XessPreset preset, bool enable_fg);
void sx_xess_shutdown(XessContext *ctx);
float sx_xess_preset_scale(XessPreset preset);
const char *sx_xess_preset_name(XessPreset preset);

/* Computes 8x8 macroblock SAD optical-flow motion vectors from two RGBA frames */
void sx_estimate_motion_vectors(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                int width, int height,
                                SxMotionVec *out_mvs, int block_size, int search_radius);

/* Generates an upscaled output frame (and optional motion-compensated mid-frame) */
void sx_xess_upscale_rgba(const XessContext *ctx, const uint8_t *in_rgba,
                          uint8_t *out_rgba);
void sx_xess_interpolate_frame(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                               const SxMotionVec *mvs, int width, int height,
                               int block_size, float alpha, uint8_t *out_rgba);

#endif
