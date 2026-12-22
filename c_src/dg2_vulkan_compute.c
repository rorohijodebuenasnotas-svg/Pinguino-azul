#include "dg2_vulkan_compute.h"
#include "dg2_spirv_shaders.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_SUCCESS 0
#define VK_QUEUE_COMPUTE_BIT 0x00000002u
#define VK_BUFFER_USAGE_STORAGE_BUFFER_BIT 0x00000020u
#define VK_SHARING_MODE_EXCLUSIVE 0
#define VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT 0x00000002u
#define VK_MEMORY_PROPERTY_HOST_COHERENT_BIT 0x00000004u
#define VK_MEMORY_PROPERTY_HOST_CACHED_BIT 0x00000008u
#define VK_DESCRIPTOR_TYPE_STORAGE_BUFFER 7
#define VK_SHADER_STAGE_COMPUTE_BIT 0x00000020u
#define VK_PIPELINE_BIND_POINT_COMPUTE 1
#define VK_COMMAND_BUFFER_LEVEL_PRIMARY 0
#define VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT 0x00000002u
#define VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT 0x00000001u
#define VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT 0x00000800u
#define VK_PIPELINE_STAGE_HOST_BIT 0x00004000u
#define VK_ACCESS_SHADER_READ_BIT 0x00000020u
#define VK_ACCESS_SHADER_WRITE_BIT 0x00000040u
#define VK_ACCESS_HOST_READ_BIT 0x00002000u
#define VK_WHOLE_SIZE (~0ULL)

typedef struct { uint32_t sType; const void *pNext; const char *pApplicationName; uint32_t applicationVersion; const char *pEngineName; uint32_t engineVersion; uint32_t apiVersion; } VkAppInfo;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; const void *pApplicationInfo; uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames; uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames; } VkInstCI;
typedef struct {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char deviceName[256];
    uint8_t uuid[16];
    uint32_t _pad_before_limits;
    uint64_t limits_and_sparse[66];
} VkPhysProps;
typedef struct { uint32_t queueFlags; uint32_t queueCount; uint32_t timestampValidBits; uint32_t minW; uint32_t minH; uint32_t minD; } VkQFProps;
typedef struct { uint32_t propertyFlags; uint32_t heapIndex; } VkMemType;
typedef struct { uint64_t size; uint32_t flags; uint32_t _pad; } VkMemHeap;
typedef struct { uint32_t memoryTypeCount; VkMemType memoryTypes[32]; uint32_t memoryHeapCount; VkMemHeap memoryHeaps[16]; } VkPhysMemProps;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t queueFamilyIndex; uint32_t queueCount; const float *pQueuePriorities; } VkDevQCI;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t queueCreateInfoCount; const VkDevQCI *pQueueCreateInfos; uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames; uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames; const void *pEnabledFeatures; } VkDevCI;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint64_t size; uint32_t usage; uint32_t sharingMode; uint32_t queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices; } VkBufCI;
typedef struct { uint64_t size; uint64_t alignment; uint32_t memoryTypeBits; uint32_t _pad; } VkMemReq;
typedef struct { uint32_t sType; const void *pNext; uint64_t allocationSize; uint32_t memoryTypeIndex; } VkMemAllocInfo;
typedef struct { uint32_t sType; const void *pNext; uint64_t memory; uint64_t offset; uint64_t size; } VkMappedMemRange;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; size_t codeSize; const uint32_t *pCode; } VkShaderCI;
typedef struct { uint32_t binding; uint32_t descriptorType; uint32_t descriptorCount; uint32_t stageFlags; const void *pImmutableSamplers; } VkDSLBind;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t bindingCount; const VkDSLBind *pBindings; } VkDSLCI;
typedef struct { uint32_t stageFlags; uint32_t offset; uint32_t size; } VkPCRange;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t setLayoutCount; const uint64_t *pSetLayouts; uint32_t pushConstantRangeCount; const VkPCRange *pPushConstantRanges; } VkPLCI;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t stage; uint64_t module; const char *pName; const void *pSpec; } VkPStageCI;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; VkPStageCI stage; uint64_t layout; uint64_t basePipelineHandle; int32_t basePipelineIndex; } VkCompPipeCI;
typedef struct { uint32_t type; uint32_t descriptorCount; } VkDPSize;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t maxSets; uint32_t poolSizeCount; const VkDPSize *pPoolSizes; } VkDPCI;
typedef struct { uint32_t sType; const void *pNext; uint64_t descriptorPool; uint32_t descriptorSetCount; const uint64_t *pSetLayouts; } VkDSAlloc;
typedef struct { uint64_t buffer; uint64_t offset; uint64_t range; } VkDescBufInfo;
typedef struct { uint32_t sType; const void *pNext; uint64_t dstSet; uint32_t dstBinding; uint32_t dstArrayElement; uint32_t descriptorCount; uint32_t descriptorType; const void *pImageInfo; const VkDescBufInfo *pBufferInfo; const void *pTexel; } VkWriteDS;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; uint32_t queueFamilyIndex; } VkCmdPoolCI;
typedef struct { uint32_t sType; const void *pNext; uint64_t commandPool; uint32_t level; uint32_t commandBufferCount; } VkCmdAlloc;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; const void *pInheritanceInfo; } VkCmdBegin;
typedef struct { uint32_t sType; const void *pNext; uint32_t flags; } VkFenceCI;
typedef struct { uint32_t sType; const void *pNext; uint32_t srcAccessMask; uint32_t dstAccessMask; } VkMemBarrier;
typedef struct { uint32_t sType; const void *pNext; uint32_t waitSemaphoreCount; const uint64_t *pWaitSemaphores; const uint32_t *pWaitDstStageMask; uint32_t commandBufferCount; void *const *pCommandBuffers; uint32_t signalSemaphoreCount; const uint64_t *pSignalSemaphores; } VkSubmit;

typedef struct {
    uint32_t in_w;
    uint32_t in_h;
    uint32_t out_w;
    uint32_t out_h;
    float param;
    uint32_t flags;
} PushParams;

typedef struct {
    int (*CreateInstance)(const VkInstCI *, const void *, void **);
    void (*DestroyInstance)(void *, const void *);
    int (*EnumeratePhysicalDevices)(void *, uint32_t *, void **);
    void (*GetPhysicalDeviceProperties)(void *, VkPhysProps *);
    void (*GetPhysicalDeviceQueueFamilyProperties)(void *, uint32_t *, VkQFProps *);
    void (*GetPhysicalDeviceMemoryProperties)(void *, VkPhysMemProps *);
    int (*CreateDevice)(void *, const VkDevCI *, const void *, void **);
    void (*DestroyDevice)(void *, const void *);
    void (*GetDeviceQueue)(void *, uint32_t, uint32_t, void **);
    int (*CreateBuffer)(void *, const VkBufCI *, const void *, uint64_t *);
    void (*DestroyBuffer)(void *, uint64_t, const void *);
    void (*GetBufferMemoryRequirements)(void *, uint64_t, VkMemReq *);
    int (*AllocateMemory)(void *, const VkMemAllocInfo *, const void *, uint64_t *);
    void (*FreeMemory)(void *, uint64_t, const void *);
    int (*BindBufferMemory)(void *, uint64_t, uint64_t, uint64_t);
    int (*MapMemory)(void *, uint64_t, uint64_t, uint64_t, uint32_t, void **);
    void (*UnmapMemory)(void *, uint64_t);
    int (*InvalidateMappedMemoryRanges)(void *, uint32_t, const VkMappedMemRange *);
    int (*CreateShaderModule)(void *, const VkShaderCI *, const void *, uint64_t *);
    void (*DestroyShaderModule)(void *, uint64_t, const void *);
    int (*CreateDescriptorSetLayout)(void *, const VkDSLCI *, const void *, uint64_t *);
    void (*DestroyDescriptorSetLayout)(void *, uint64_t, const void *);
    int (*CreatePipelineLayout)(void *, const VkPLCI *, const void *, uint64_t *);
    void (*DestroyPipelineLayout)(void *, uint64_t, const void *);
    int (*CreateComputePipelines)(void *, uint64_t, uint32_t, const VkCompPipeCI *, const void *, uint64_t *);
    void (*DestroyPipeline)(void *, uint64_t, const void *);
    int (*CreateDescriptorPool)(void *, const VkDPCI *, const void *, uint64_t *);
    void (*DestroyDescriptorPool)(void *, uint64_t, const void *);
    int (*AllocateDescriptorSets)(void *, const VkDSAlloc *, uint64_t *);
    void (*UpdateDescriptorSets)(void *, uint32_t, const VkWriteDS *, uint32_t, const void *);
    int (*CreateCommandPool)(void *, const VkCmdPoolCI *, const void *, uint64_t *);
    void (*DestroyCommandPool)(void *, uint64_t, const void *);
    int (*AllocateCommandBuffers)(void *, const VkCmdAlloc *, void **);
    int (*ResetCommandBuffer)(void *, uint32_t);
    int (*BeginCommandBuffer)(void *, const VkCmdBegin *);
    int (*EndCommandBuffer)(void *);
    void (*CmdBindPipeline)(void *, uint32_t, uint64_t);
    void (*CmdBindDescriptorSets)(void *, uint32_t, uint64_t, uint32_t, uint32_t, const uint64_t *, uint32_t, const uint32_t *);
    void (*CmdPushConstants)(void *, uint64_t, uint32_t, uint32_t, uint32_t, const void *);
    void (*CmdPipelineBarrier)(void *, uint32_t, uint32_t, uint32_t, uint32_t, const VkMemBarrier *, uint32_t, const void *, uint32_t, const void *);
    void (*CmdDispatch)(void *, uint32_t, uint32_t, uint32_t);
    int (*CreateFence)(void *, const VkFenceCI *, const void *, uint64_t *);
    void (*DestroyFence)(void *, uint64_t, const void *);
    int (*WaitForFences)(void *, uint32_t, const uint64_t *, uint32_t, uint64_t);
    int (*ResetFences)(void *, uint32_t, const uint64_t *);
    int (*QueueSubmit)(void *, uint32_t, const VkSubmit *, uint64_t);
} VkFn;

static VkFn g_vk;

static bool load_vk_fns(void *lib) {
    memset(&g_vk, 0, sizeof(g_vk));
    #define LD(name) g_vk.name = dlsym(lib, "vk" #name)
    LD(CreateInstance); LD(DestroyInstance); LD(EnumeratePhysicalDevices);
    LD(GetPhysicalDeviceProperties); LD(GetPhysicalDeviceQueueFamilyProperties);
    LD(GetPhysicalDeviceMemoryProperties); LD(CreateDevice); LD(DestroyDevice);
    LD(GetDeviceQueue); LD(CreateBuffer); LD(DestroyBuffer);
    LD(GetBufferMemoryRequirements); LD(AllocateMemory); LD(FreeMemory);
    LD(BindBufferMemory); LD(MapMemory); LD(UnmapMemory);
    LD(InvalidateMappedMemoryRanges);
    LD(CreateShaderModule); LD(DestroyShaderModule);
    LD(CreateDescriptorSetLayout); LD(DestroyDescriptorSetLayout);
    LD(CreatePipelineLayout); LD(DestroyPipelineLayout);
    LD(CreateComputePipelines); LD(DestroyPipeline);
    LD(CreateDescriptorPool); LD(DestroyDescriptorPool);
    LD(AllocateDescriptorSets); LD(UpdateDescriptorSets);
    LD(CreateCommandPool); LD(DestroyCommandPool);
    LD(AllocateCommandBuffers); LD(ResetCommandBuffer);
    LD(BeginCommandBuffer); LD(EndCommandBuffer);
    LD(CmdBindPipeline); LD(CmdBindDescriptorSets);
    LD(CmdPushConstants); LD(CmdPipelineBarrier); LD(CmdDispatch);
    LD(CreateFence); LD(DestroyFence); LD(WaitForFences);
    LD(ResetFences); LD(QueueSubmit);
    #undef LD
    return g_vk.CreateInstance && g_vk.CreateDevice && g_vk.CreateComputePipelines &&
           g_vk.CmdDispatch && g_vk.CmdPipelineBarrier && g_vk.QueueSubmit && g_vk.WaitForFences;
}

static int find_mem_type(const VkPhysMemProps *mp, uint32_t type_bits, uint32_t req_flags) {
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & req_flags) == req_flags) {
            return (int)i;
        }
    }
    return -1;
}

static bool create_mapped_buf(Dg2VulkanCompute *vk, const VkPhysMemProps *mp, size_t size,
                              bool prefer_cached,
                              uint64_t *out_buf, uint64_t *out_mem, void **out_map,
                              bool *out_cached, bool *out_needs_inv) {
    VkBufCI bci = {12, NULL, 0, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL};
    int rc = g_vk.CreateBuffer(vk->device, &bci, NULL, out_buf);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateBuffer fallo (rc=%d)", rc);
        return false;
    }

    VkMemReq req = {0};
    g_vk.GetBufferMemoryRequirements(vk->device, *out_buf, &req);

    int mtype = -1;
    bool is_cached = false;
    bool needs_inv = false;

    if (prefer_cached) {
        mtype = find_mem_type(mp, req.memoryTypeBits,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                              VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (mtype >= 0) {
            is_cached = true;
            needs_inv = false;
        } else {
            mtype = find_mem_type(mp, req.memoryTypeBits,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                  VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            if (mtype >= 0) {
                is_cached = true;
                needs_inv = true;
            }
        }
    }

    if (mtype < 0) {
        mtype = find_mem_type(mp, req.memoryTypeBits,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        is_cached = false;
        needs_inv = false;
    }

    if (mtype < 0) {
        snprintf(vk->last_error, sizeof(vk->last_error), "Sin memoria HOST_VISIBLE compatible en GPU");
        return false;
    }

    VkMemAllocInfo mai = {5, NULL, req.size, (uint32_t)mtype};
    rc = g_vk.AllocateMemory(vk->device, &mai, NULL, out_mem);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkAllocateMemory fallo (rc=%d)", rc);
        return false;
    }
    rc = g_vk.BindBufferMemory(vk->device, *out_buf, *out_mem, 0);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkBindBufferMemory fallo (rc=%d)", rc);
        return false;
    }
    rc = g_vk.MapMemory(vk->device, *out_mem, 0, VK_WHOLE_SIZE, 0, out_map);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkMapMemory fallo (rc=%d)", rc);
        return false;
    }
    if (out_cached) *out_cached = is_cached;
    if (out_needs_inv) *out_needs_inv = needs_inv;
    return true;
}

static void write_desc_set(void *dev, uint64_t set, uint64_t b0, uint64_t b1, uint64_t b2) {
    VkDescBufInfo i0 = {b0, 0, VK_WHOLE_SIZE};
    VkDescBufInfo i1 = {b1, 0, VK_WHOLE_SIZE};
    VkDescBufInfo i2 = {b2, 0, VK_WHOLE_SIZE};
    VkWriteDS w[3] = {
        {35, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &i0, NULL},
        {35, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &i1, NULL},
        {35, NULL, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &i2, NULL},
    };
    g_vk.UpdateDescriptorSets(dev, 3, w, 0, NULL);
}

bool sx_dg2_vk_init(Dg2VulkanCompute *vk, int in_w, int in_h, int out_w, int out_h, float sharpness) {
    memset(vk, 0, sizeof(*vk));
    vk->in_w = in_w;
    vk->in_h = in_h;
    vk->out_w = out_w;
    vk->out_h = out_h;
    vk->sharpness = sharpness;
    vk->curr_slot = 1; /* first upload flips to slot 0 (inA) */

    vk->vk_lib = dlopen("libvulkan.so.1", RTLD_LAZY);
    if (!vk->vk_lib || !load_vk_fns(vk->vk_lib)) {
        snprintf(vk->last_error, sizeof(vk->last_error), "libvulkan.so.1 no disponible.");
        if (vk->vk_lib) { dlclose(vk->vk_lib); vk->vk_lib = NULL; }
        return false;
    }

    VkAppInfo app = {0, NULL, "scrcpy-dg2-compute", 1, "dg2-xess", 1, (1u << 22) | (1u << 12)};
    VkInstCI ici = {1, NULL, 0, &app, 0, NULL, 0, NULL};
    int rc = g_vk.CreateInstance(&ici, NULL, &vk->instance);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateInstance fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    uint32_t dev_count = 0;
    g_vk.EnumeratePhysicalDevices(vk->instance, &dev_count, NULL);
    if (dev_count == 0) {
        snprintf(vk->last_error, sizeof(vk->last_error), "Sin dispositivos fisicos Vulkan.");
        sx_dg2_vk_shutdown(vk);
        return false;
    }
    if (dev_count > 8) dev_count = 8;
    void *pdevs[8] = {0};
    g_vk.EnumeratePhysicalDevices(vk->instance, &dev_count, pdevs);

    for (uint32_t i = 0; i < dev_count; i++) {
        VkPhysProps props = {0};
        g_vk.GetPhysicalDeviceProperties(pdevs[i], &props);
        if (props.vendorID == 0x8086) {
            vk->phys_dev = pdevs[i];
            sx_safe_strcpy(vk->device_name, sizeof(vk->device_name), props.deviceName);
            break;
        }
    }
    if (!vk->phys_dev) {
        VkPhysProps props = {0};
        g_vk.GetPhysicalDeviceProperties(pdevs[0], &props);
        vk->phys_dev = pdevs[0];
        sx_safe_strcpy(vk->device_name, sizeof(vk->device_name), props.deviceName);
    }

    uint32_t qf_count = 0;
    g_vk.GetPhysicalDeviceQueueFamilyProperties(vk->phys_dev, &qf_count, NULL);
    if (qf_count == 0 || qf_count > 16) qf_count = 16;
    VkQFProps qfs[16] = {0};
    g_vk.GetPhysicalDeviceQueueFamilyProperties(vk->phys_dev, &qf_count, qfs);

    bool found_q = false;
    for (uint32_t i = 0; i < qf_count; i++) {
        if (qfs[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            vk->queue_family = i;
            found_q = true;
            break;
        }
    }
    if (!found_q) {
        snprintf(vk->last_error, sizeof(vk->last_error), "GPU sin cola VK_QUEUE_COMPUTE_BIT.");
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    float prio = 1.0f;
    VkDevQCI dqci = {2, NULL, 0, vk->queue_family, 1, &prio};
    VkDevCI dci = {3, NULL, 0, 1, &dqci, 0, NULL, 0, NULL, NULL};
    rc = g_vk.CreateDevice(vk->phys_dev, &dci, NULL, &vk->device);
    if (rc != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateDevice fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }
    g_vk.GetDeviceQueue(vk->device, vk->queue_family, 0, &vk->queue);

    VkPhysMemProps mp = {0};
    g_vk.GetPhysicalDeviceMemoryProperties(vk->phys_dev, &mp);

    size_t in_bytes = (size_t)in_w * (size_t)in_h * 4;
    size_t out_bytes = (size_t)out_w * (size_t)out_h * 4;
    /* Inputs prefer write-combining COHERENT; output prefers HOST_CACHED for fast CPU readback on DG2 */
    if (!create_mapped_buf(vk, &mp, in_bytes, false, &vk->buf_inA, &vk->mem_inA, &vk->map_inA, NULL, NULL) ||
        !create_mapped_buf(vk, &mp, in_bytes, false, &vk->buf_inB, &vk->mem_inB, &vk->map_inB, NULL, NULL) ||
        !create_mapped_buf(vk, &mp, in_bytes, false, &vk->buf_mid, &vk->mem_mid, &vk->map_mid, NULL, NULL) ||
        !create_mapped_buf(vk, &mp, out_bytes, true, &vk->buf_out, &vk->mem_out, &vk->map_out,
                           &vk->out_is_cached, &vk->out_needs_invalidate)) {
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    if (vk->out_is_cached) {
        sx_safe_strcpy(vk->out_mem_label, sizeof(vk->out_mem_label),
                       vk->out_needs_invalidate ? "HOST_CACHED+inv" : "HOST_CACHED+coherent");
    } else {
        sx_safe_strcpy(vk->out_mem_label, sizeof(vk->out_mem_label), "HOST_VISIBLE|COHERENT");
    }

    VkShaderCI s_up = {16, NULL, 0, dg2_upscale_cas_spv_size, dg2_upscale_cas_spv};
    VkShaderCI s_fg = {16, NULL, 0, dg2_frame_interp_spv_size, dg2_frame_interp_spv};
    if ((rc = g_vk.CreateShaderModule(vk->device, &s_up, NULL, &vk->mod_upscale)) != VK_SUCCESS ||
        (rc = g_vk.CreateShaderModule(vk->device, &s_fg, NULL, &vk->mod_interp)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateShaderModule SPIR-V fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    VkDSLBind binds[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
    };
    VkDSLCI dslci = {32, NULL, 0, 3, binds};
    if ((rc = g_vk.CreateDescriptorSetLayout(vk->device, &dslci, NULL, &vk->desc_layout)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateDescriptorSetLayout fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    VkPCRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushParams)};
    VkPLCI plci = {30, NULL, 0, 1, &vk->desc_layout, 1, &pcr};
    if ((rc = g_vk.CreatePipelineLayout(vk->device, &plci, NULL, &vk->pipe_layout)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreatePipelineLayout fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    VkCompPipeCI cpci_up = {29, NULL, 0, {18, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vk->mod_upscale, "main", NULL}, vk->pipe_layout, 0, -1};
    VkCompPipeCI cpci_fg = {29, NULL, 0, {18, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vk->mod_interp, "main", NULL}, vk->pipe_layout, 0, -1};
    if ((rc = g_vk.CreateComputePipelines(vk->device, 0, 1, &cpci_up, NULL, &vk->pipe_upscale)) != VK_SUCCESS ||
        (rc = g_vk.CreateComputePipelines(vk->device, 0, 1, &cpci_fg, NULL, &vk->pipe_interp)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateComputePipelines fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    VkDPSize dps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 15};
    VkDPCI dpci = {33, NULL, 0, 5, 1, &dps};
    if ((rc = g_vk.CreateDescriptorPool(vk->device, &dpci, NULL, &vk->desc_pool)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateDescriptorPool fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    uint64_t layouts[5] = {vk->desc_layout, vk->desc_layout, vk->desc_layout, vk->desc_layout, vk->desc_layout};
    uint64_t sets[5] = {0};
    VkDSAlloc dsa = {34, NULL, vk->desc_pool, 5, layouts};
    if ((rc = g_vk.AllocateDescriptorSets(vk->device, &dsa, sets)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkAllocateDescriptorSets fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }
    vk->desc_set_fg_ab = sets[0];
    vk->desc_set_fg_ba = sets[1];
    vk->desc_set_up_from_mid = sets[2];
    vk->desc_set_up_from_a = sets[3];
    vk->desc_set_up_from_b = sets[4];

    write_desc_set(vk->device, vk->desc_set_fg_ab, vk->buf_inA, vk->buf_inB, vk->buf_mid);
    write_desc_set(vk->device, vk->desc_set_fg_ba, vk->buf_inB, vk->buf_inA, vk->buf_mid);
    write_desc_set(vk->device, vk->desc_set_up_from_mid, vk->buf_mid, vk->buf_mid, vk->buf_out);
    write_desc_set(vk->device, vk->desc_set_up_from_a, vk->buf_inA, vk->buf_inA, vk->buf_out);
    write_desc_set(vk->device, vk->desc_set_up_from_b, vk->buf_inB, vk->buf_inB, vk->buf_out);

    VkCmdPoolCI cpci = {39, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, vk->queue_family};
    if ((rc = g_vk.CreateCommandPool(vk->device, &cpci, NULL, &vk->cmd_pool)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateCommandPool fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }
    VkCmdAlloc cba = {40, NULL, vk->cmd_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    if ((rc = g_vk.AllocateCommandBuffers(vk->device, &cba, &vk->cmd_buf)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkAllocateCommandBuffers fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }
    VkFenceCI fci = {8, NULL, 0};
    if ((rc = g_vk.CreateFence(vk->device, &fci, NULL, &vk->fence)) != VK_SUCCESS) {
        snprintf(vk->last_error, sizeof(vk->last_error), "vkCreateFence fallo (rc=%d)", rc);
        sx_dg2_vk_shutdown(vk);
        return false;
    }

    vk->initialized = true;
    return true;
}

static bool finalize_out_readback(Dg2VulkanCompute *vk, uint8_t *out_rgba, size_t out_bytes) {
    if (vk->out_needs_invalidate && g_vk.InvalidateMappedMemoryRanges) {
        VkMappedMemRange rng = {6, NULL, vk->mem_out, 0, VK_WHOLE_SIZE};
        int rc = g_vk.InvalidateMappedMemoryRanges(vk->device, 1, &rng);
        if (rc != VK_SUCCESS) {
            fprintf(stderr, "[Vulkan-DG2 error] vkInvalidateMappedMemoryRanges fallo (rc=%d)\n", rc);
            return false;
        }
    }
    memcpy(out_rgba, vk->map_out, out_bytes);
    return true;
}

static bool wait_cmd_fence(Dg2VulkanCompute *vk, const char *tag) {
    int rc = g_vk.ResetFences(vk->device, 1, &vk->fence);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] ResetFences (%s) rc=%d\n", tag, rc);
        return false;
    }
    VkSubmit sub = {4, NULL, 0, NULL, NULL, 1, &vk->cmd_buf, 0, NULL};
    rc = g_vk.QueueSubmit(vk->queue, 1, &sub, vk->fence);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] QueueSubmit (%s) rc=%d\n", tag, rc);
        return false;
    }
    rc = g_vk.WaitForFences(vk->device, 1, &vk->fence, 1, 2000000000ULL);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] WaitForFences (%s) rc=%d\n", tag, rc);
        return false;
    }
    return true;
}

bool sx_dg2_vk_upload_frame(Dg2VulkanCompute *vk, const uint8_t *curr_rgba) {
    if (!vk || !vk->initialized || !curr_rgba) return false;
    size_t in_bytes = (size_t)vk->in_w * (size_t)vk->in_h * 4;
    int next_slot = (vk->curr_slot == 0) ? 1 : 0;
    void *dst = (next_slot == 0) ? vk->map_inA : vk->map_inB;
    memcpy(dst, curr_rgba, in_bytes);
    if (vk->curr_slot == 0 || vk->curr_slot == 1) {
        /* after very first upload, mark prev slot available starting on second upload */
    }
    vk->curr_slot = next_slot;
    return true;
}

bool sx_dg2_vk_interp_and_upscale(Dg2VulkanCompute *vk, float alpha, uint32_t fg_flags, uint8_t *out_rgba) {
    if (!vk || !vk->initialized || !out_rgba) return false;
    size_t out_bytes = (size_t)vk->out_w * (size_t)vk->out_h * 4;

    uint64_t ds_fg = (vk->curr_slot == 1) ? vk->desc_set_fg_ab : vk->desc_set_fg_ba;

    g_vk.ResetCommandBuffer(vk->cmd_buf, 0);
    VkCmdBegin bi = {42, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
    int rc = g_vk.BeginCommandBuffer(vk->cmd_buf, &bi);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] BeginCommandBuffer (fg) rc=%d\n", rc);
        return false;
    }

    /* Pass 1: Bilateral CoDM-tuned motion-compensated interpolation prev -> curr into buf_mid */
    PushParams pc_fg = {(uint32_t)vk->in_w, (uint32_t)vk->in_h,
                        (uint32_t)vk->in_w, (uint32_t)vk->in_h, alpha, fg_flags};
    uint32_t fgx = (uint32_t)((vk->in_w + 15) / 16);
    uint32_t fgy = (uint32_t)((vk->in_h + 15) / 16);
    g_vk.CmdBindPipeline(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_interp);
    g_vk.CmdBindDescriptorSets(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_layout,
                               0, 1, &ds_fg, 0, NULL);
    g_vk.CmdPushConstants(vk->cmd_buf, vk->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                          0, sizeof(PushParams), &pc_fg);
    g_vk.CmdDispatch(vk->cmd_buf, fgx, fgy, 1);

    /* Explicit GPU memory barrier between interp write and upscale read */
    VkMemBarrier barrier = {46, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT};
    g_vk.CmdPipelineBarrier(vk->cmd_buf,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            0, 1, &barrier, 0, NULL, 0, NULL);

    /* Pass 2: CAS upscale buf_mid -> buf_out */
    PushParams pc_up = {(uint32_t)vk->in_w, (uint32_t)vk->in_h,
                        (uint32_t)vk->out_w, (uint32_t)vk->out_h, vk->sharpness, 0};
    uint32_t ugx = (uint32_t)((vk->out_w + 15) / 16);
    uint32_t ugy = (uint32_t)((vk->out_h + 15) / 16);
    g_vk.CmdBindPipeline(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_upscale);
    g_vk.CmdBindDescriptorSets(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_layout,
                               0, 1, &vk->desc_set_up_from_mid, 0, NULL);
    g_vk.CmdPushConstants(vk->cmd_buf, vk->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                          0, sizeof(PushParams), &pc_up);
    g_vk.CmdDispatch(vk->cmd_buf, ugx, ugy, 1);

    /* Host read barrier before CPU memcpy */
    VkMemBarrier host_barrier = {46, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    g_vk.CmdPipelineBarrier(vk->cmd_buf,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_HOST_BIT,
                            0, 1, &host_barrier, 0, NULL, 0, NULL);

    rc = g_vk.EndCommandBuffer(vk->cmd_buf);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] EndCommandBuffer (fg) rc=%d\n", rc);
        return false;
    }

    if (!wait_cmd_fence(vk, "fg+upscale")) return false;
    return finalize_out_readback(vk, out_rgba, out_bytes);
}

bool sx_dg2_vk_upscale_current(Dg2VulkanCompute *vk, uint8_t *out_rgba) {
    if (!vk || !vk->initialized || !out_rgba) return false;
    size_t out_bytes = (size_t)vk->out_w * (size_t)vk->out_h * 4;
    uint64_t ds_up = (vk->curr_slot == 0) ? vk->desc_set_up_from_a : vk->desc_set_up_from_b;

    g_vk.ResetCommandBuffer(vk->cmd_buf, 0);
    VkCmdBegin bi = {42, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
    int rc = g_vk.BeginCommandBuffer(vk->cmd_buf, &bi);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] BeginCommandBuffer (up) rc=%d\n", rc);
        return false;
    }

    PushParams pc_up = {(uint32_t)vk->in_w, (uint32_t)vk->in_h,
                        (uint32_t)vk->out_w, (uint32_t)vk->out_h, vk->sharpness, 0};
    uint32_t ugx = (uint32_t)((vk->out_w + 15) / 16);
    uint32_t ugy = (uint32_t)((vk->out_h + 15) / 16);
    g_vk.CmdBindPipeline(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_upscale);
    g_vk.CmdBindDescriptorSets(vk->cmd_buf, VK_PIPELINE_BIND_POINT_COMPUTE, vk->pipe_layout,
                               0, 1, &ds_up, 0, NULL);
    g_vk.CmdPushConstants(vk->cmd_buf, vk->pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT,
                          0, sizeof(PushParams), &pc_up);
    g_vk.CmdDispatch(vk->cmd_buf, ugx, ugy, 1);

    VkMemBarrier host_barrier = {46, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
    g_vk.CmdPipelineBarrier(vk->cmd_buf,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                            VK_PIPELINE_STAGE_HOST_BIT,
                            0, 1, &host_barrier, 0, NULL, 0, NULL);

    rc = g_vk.EndCommandBuffer(vk->cmd_buf);
    if (rc != VK_SUCCESS) {
        fprintf(stderr, "[Vulkan-DG2 error] EndCommandBuffer (up) rc=%d\n", rc);
        return false;
    }

    if (!wait_cmd_fence(vk, "upscale")) return false;
    return finalize_out_readback(vk, out_rgba, out_bytes);
}

bool sx_dg2_vk_run_upscale(Dg2VulkanCompute *vk, const uint8_t *in_rgba, uint8_t *out_rgba) {
    if (!sx_dg2_vk_upload_frame(vk, in_rgba)) return false;
    return sx_dg2_vk_upscale_current(vk, out_rgba);
}

bool sx_dg2_vk_run_fg_and_upscale(Dg2VulkanCompute *vk,
                                  const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                  float alpha, uint8_t *out_mid_upscaled, uint8_t *out_curr_upscaled) {
    if (!vk || !vk->initialized || !prev_rgba || !curr_rgba) return false;
    size_t in_bytes = (size_t)vk->in_w * (size_t)vk->in_h * 4;
    memcpy(vk->map_inA, prev_rgba, in_bytes);
    memcpy(vk->map_inB, curr_rgba, in_bytes);
    vk->curr_slot = 1;
    if (out_mid_upscaled && !sx_dg2_vk_interp_and_upscale(vk, alpha, 1u, out_mid_upscaled)) {
        return false;
    }
    if (out_curr_upscaled && !sx_dg2_vk_upscale_current(vk, out_curr_upscaled)) {
        return false;
    }
    return true;
}

void sx_dg2_vk_shutdown(Dg2VulkanCompute *vk) {
    if (!vk) return;
    if (vk->device) {
        if (vk->fence) g_vk.DestroyFence(vk->device, vk->fence, NULL);
        if (vk->cmd_pool) g_vk.DestroyCommandPool(vk->device, vk->cmd_pool, NULL);
        if (vk->desc_pool) g_vk.DestroyDescriptorPool(vk->device, vk->desc_pool, NULL);
        if (vk->pipe_upscale) g_vk.DestroyPipeline(vk->device, vk->pipe_upscale, NULL);
        if (vk->pipe_interp) g_vk.DestroyPipeline(vk->device, vk->pipe_interp, NULL);
        if (vk->pipe_layout) g_vk.DestroyPipelineLayout(vk->device, vk->pipe_layout, NULL);
        if (vk->desc_layout) g_vk.DestroyDescriptorSetLayout(vk->device, vk->desc_layout, NULL);
        if (vk->mod_upscale) g_vk.DestroyShaderModule(vk->device, vk->mod_upscale, NULL);
        if (vk->mod_interp) g_vk.DestroyShaderModule(vk->device, vk->mod_interp, NULL);

        #define FREE_BM(b, m, p) do { \
            if (p) { g_vk.UnmapMemory(vk->device, m); p = NULL; } \
            if (b) { g_vk.DestroyBuffer(vk->device, b, NULL); b = 0; } \
            if (m) { g_vk.FreeMemory(vk->device, m, NULL); m = 0; } \
        } while (0)
        FREE_BM(vk->buf_inA, vk->mem_inA, vk->map_inA);
        FREE_BM(vk->buf_inB, vk->mem_inB, vk->map_inB);
        FREE_BM(vk->buf_mid, vk->mem_mid, vk->map_mid);
        FREE_BM(vk->buf_out, vk->mem_out, vk->map_out);
        #undef FREE_BM

        g_vk.DestroyDevice(vk->device, NULL);
        vk->device = NULL;
    }
    if (vk->instance) {
        g_vk.DestroyInstance(vk->instance, NULL);
        vk->instance = NULL;
    }
    if (vk->vk_lib) {
        dlclose(vk->vk_lib);
        vk->vk_lib = NULL;
    }
    vk->initialized = false;
}
