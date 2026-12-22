#ifndef SCRCPY_XESS_DG2_VULKAN_COMPUTE_H
#define SCRCPY_XESS_DG2_VULKAN_COMPUTE_H

#include "common.h"

typedef struct {
    void *vk_lib;
    void *instance;
    void *phys_dev;
    void *device;
    void *queue;
    uint32_t queue_family;

    uint64_t cmd_pool;
    void *cmd_buf;
    uint64_t fence;

    uint64_t desc_layout;
    uint64_t pipe_layout;
    uint64_t desc_pool;
    uint64_t desc_set_fg_ab;
    uint64_t desc_set_fg_ba;
    uint64_t desc_set_up_from_mid;
    uint64_t desc_set_up_from_a;
    uint64_t desc_set_up_from_b;

    uint64_t mod_upscale;
    uint64_t mod_interp;
    uint64_t pipe_upscale;
    uint64_t pipe_interp;

    uint64_t buf_inA;
    uint64_t mem_inA;
    void *map_inA;

    uint64_t buf_inB;
    uint64_t mem_inB;
    void *map_inB;

    uint64_t buf_mid;
    uint64_t mem_mid;
    void *map_mid;

    uint64_t buf_out;
    uint64_t mem_out;
    void *map_out;
    bool out_is_cached;
    bool out_needs_invalidate;

    int curr_slot; /* 0 = inA holds latest, 1 = inB holds latest */
    bool has_prev_slot;

    int in_w;
    int in_h;
    int out_w;
    int out_h;
    float sharpness;
    bool initialized;
    char device_name[128];
    char out_mem_label[64];
    char last_error[256];
} Dg2VulkanCompute;

bool sx_dg2_vk_init(Dg2VulkanCompute *vk, int in_w, int in_h, int out_w, int out_h, float sharpness);
bool sx_dg2_vk_upload_frame(Dg2VulkanCompute *vk, const uint8_t *curr_rgba);
bool sx_dg2_vk_interp_and_upscale(Dg2VulkanCompute *vk, float alpha, uint32_t fg_flags, uint8_t *out_rgba);
bool sx_dg2_vk_upscale_current(Dg2VulkanCompute *vk, uint8_t *out_rgba);
bool sx_dg2_vk_run_upscale(Dg2VulkanCompute *vk, const uint8_t *in_rgba, uint8_t *out_rgba);
bool sx_dg2_vk_run_fg_and_upscale(Dg2VulkanCompute *vk,
                                  const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                  float alpha, uint8_t *out_mid_upscaled, uint8_t *out_curr_upscaled);
void sx_dg2_vk_shutdown(Dg2VulkanCompute *vk);

#endif
