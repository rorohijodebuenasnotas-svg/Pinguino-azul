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
    uint64_t desc_set_me_ab;
    uint64_t desc_set_me_ba;
    uint64_t desc_set_fg_ab;
    uint64_t desc_set_fg_ba;
    uint64_t desc_set_up_a;
    uint64_t desc_set_up_b;

    uint64_t mod_me;
    uint64_t mod_up_nv12;
    uint64_t mod_fg_nv12;
    uint64_t pipe_me;
    uint64_t pipe_up_nv12;
    uint64_t pipe_fg_nv12;

    uint64_t buf_stage;
    uint64_t mem_stage;
    void *map_stage;
    bool use_staging;
    bool upload_pending;

    uint64_t buf_inA;
    uint64_t mem_inA;
    void *map_inA;

    uint64_t buf_inB;
    uint64_t mem_inB;
    void *map_inB;

    uint64_t buf_mv;
    uint64_t mem_mv;

    uint64_t buf_out;
    uint64_t mem_out;
    void *map_out;
    bool out_is_cached;
    bool out_needs_invalidate;

    int curr_slot; /* 0 = inA holds latest, 1 = inB holds latest */
    bool mv_valid;

    int in_w;
    int in_h;
    int out_w;
    int out_h;
    uint32_t blocks_x;
    uint32_t blocks_y;
    size_t nv12_bytes;
    float sharpness;
    bool initialized;
    uint32_t device_id;
    uint32_t vram_mb;
    bool is_arc_a770;
    char device_name[128];
    char in_mem_label[32];
    char out_mem_label[64];
    char last_error[256];
} Dg2VulkanCompute;

bool sx_dg2_vk_init(Dg2VulkanCompute *vk, int in_w, int in_h, int out_w, int out_h, float sharpness);
bool sx_dg2_vk_upload_nv12(Dg2VulkanCompute *vk, const uint8_t *curr_nv12);
bool sx_dg2_vk_compute_mv(Dg2VulkanCompute *vk, uint32_t fg_flags);
bool sx_dg2_vk_render_fg_to(Dg2VulkanCompute *vk, float alpha, uint32_t fg_flags,
                            uint8_t *dst_rgba, int dst_pitch);
bool sx_dg2_vk_render_real_to(Dg2VulkanCompute *vk, uint8_t *dst_rgba, int dst_pitch);
void sx_dg2_vk_shutdown(Dg2VulkanCompute *vk);

#endif
