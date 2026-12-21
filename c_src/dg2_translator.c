#define _POSIX_C_SOURCE 200809L
#include "dg2_translator.h"
#include <dirent.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool read_small_file(const char *path, char *buf, size_t buf_size) {
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    size_t n = fread(buf, 1, buf_size - 1, fp);
    buf[n] = '\0';
    fclose(fp);
    buf[strcspn(buf, "\r\n")] = '\0';
    return true;
}

static bool is_intel_dg2_pci_id(unsigned int dev_id) {
    /* Intel Arc Alchemist / DG2 PCI device IDs (0x5690..0x56c1) */
    return (dev_id >= 0x5690 && dev_id <= 0x56c1);
}

typedef struct {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char deviceName[256];
    uint8_t pipelineCacheUUID[16];
    uint32_t _pad_before_limits;
    uint64_t limits_and_sparse[66]; /* 504B limits + 20B sparse + 4B tail pad = 528B */
} SxVkPhysicalDeviceProperties;

typedef struct {
    uint32_t sType;
    const void *pNext;
    uint32_t flags;
    const void *pApplicationInfo;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
} SxVkInstanceCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    const char *pApplicationName;
    uint32_t applicationVersion;
    const char *pEngineName;
    uint32_t engineVersion;
    uint32_t apiVersion;
} SxVkApplicationInfo;

static void probe_vulkan_intel(Dg2DeviceInfo *out) {
    void *vk = dlopen("libvulkan.so.1", RTLD_LAZY);
    if (!vk) return;

    typedef int (*PFN_vkCreateInstance)(const SxVkInstanceCreateInfo *, const void *, void **);
    typedef void (*PFN_vkDestroyInstance)(void *, const void *);
    typedef int (*PFN_vkEnumeratePhysicalDevices)(void *, uint32_t *, void **);
    typedef void (*PFN_vkGetPhysicalDeviceProperties)(void *, SxVkPhysicalDeviceProperties *);

    PFN_vkCreateInstance pCreateInstance = (PFN_vkCreateInstance)dlsym(vk, "vkCreateInstance");
    PFN_vkDestroyInstance pDestroyInstance = (PFN_vkDestroyInstance)dlsym(vk, "vkDestroyInstance");
    PFN_vkEnumeratePhysicalDevices pEnumDevs =
        (PFN_vkEnumeratePhysicalDevices)dlsym(vk, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties pGetProps =
        (PFN_vkGetPhysicalDeviceProperties)dlsym(vk, "vkGetPhysicalDeviceProperties");

    if (!pCreateInstance || !pDestroyInstance || !pEnumDevs || !pGetProps) {
        dlclose(vk);
        return;
    }

    SxVkApplicationInfo app = {0};
    app.sType = 0; /* VK_STRUCTURE_TYPE_APPLICATION_INFO */
    app.pApplicationName = "scrcpy-xess-probe";
    app.apiVersion = (1u << 22) | (1u << 12); /* Vulkan 1.1 */

    SxVkInstanceCreateInfo ici = {0};
    ici.sType = 1; /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO */
    ici.pApplicationInfo = &app;

    void *instance = NULL;
    if (pCreateInstance(&ici, NULL, &instance) == 0 && instance) {
        uint32_t count = 0;
        if (pEnumDevs(instance, &count, NULL) == 0 && count > 0) {
            if (count > 8) count = 8;
            void *devs[8] = {0};
            if (pEnumDevs(instance, &count, devs) == 0) {
                for (uint32_t i = 0; i < count; i++) {
                    SxVkPhysicalDeviceProperties props;
                    memset(&props, 0, sizeof(props));
                    pGetProps(devs[i], &props);
                    if (props.vendorID == 0x8086) {
                        out->vulkan_intel = true;
                        sx_safe_strcpy(out->vulkan_device_name, sizeof(out->vulkan_device_name),
                                       props.deviceName);
                        if (is_intel_dg2_pci_id(props.deviceID)) {
                            out->is_dg2 = true;
                        }
                        break;
                    } else if (!out->vulkan_device_name[0]) {
                        sx_safe_strcpy(out->vulkan_device_name, sizeof(out->vulkan_device_name),
                                       props.deviceName);
                    }
                }
            }
        }
        pDestroyInstance(instance, NULL);
    }

    dlclose(vk);
}

void sx_probe_dg2_driver(Dg2DeviceInfo *out) {
    memset(out, 0, sizeof(*out));

    DIR *d = opendir("/sys/class/drm");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "card", 4) != 0) continue;
            if (strchr(ent->d_name, '-') != NULL) continue;

            char path[SX_MAX_PATH];
            char vendor[32] = {0};
            char devid_str[32] = {0};
            char uevent[512] = {0};

            snprintf(path, sizeof(path), "/sys/class/drm/%s/device/vendor", ent->d_name);
            if (!read_small_file(path, vendor, sizeof(vendor))) continue;

            if (strcmp(vendor, "0x8086") == 0) {
                out->found_intel_drm = true;
                snprintf(path, sizeof(path), "/sys/class/drm/%s/device/device", ent->d_name);
                if (read_small_file(path, devid_str, sizeof(devid_str))) {
                    sx_safe_strcpy(out->pci_device_id, sizeof(out->pci_device_id), devid_str);
                    unsigned int dev_id = (unsigned int)strtoul(devid_str, NULL, 16);
                    if (is_intel_dg2_pci_id(dev_id)) {
                        out->is_dg2 = true;
                    }
                }

                snprintf(path, sizeof(path), "/sys/class/drm/%s/device/uevent", ent->d_name);
                FILE *uf = fopen(path, "r");
                if (uf) {
                    while (fgets(uevent, sizeof(uevent), uf)) {
                        if (strncmp(uevent, "DRIVER=", 7) == 0) {
                            uevent[strcspn(uevent, "\r\n")] = '\0';
                            sx_safe_strcpy(out->kernel_driver, sizeof(out->kernel_driver), uevent + 7);
                            break;
                        }
                    }
                    fclose(uf);
                }
                if (out->is_dg2) break;
            }
        }
        closedir(d);
    }

    probe_vulkan_intel(out);
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t rva_to_offset(const uint8_t *sec_tbl, uint16_t num_secs, uint32_t rva, size_t file_size) {
    for (uint16_t i = 0; i < num_secs; i++) {
        const uint8_t *s = sec_tbl + (size_t)i * 40;
        uint32_t virt_size = rd_le32(s + 8);
        uint32_t virt_addr = rd_le32(s + 12);
        uint32_t raw_size = rd_le32(s + 16);
        uint32_t raw_ptr = rd_le32(s + 20);
        uint32_t span = virt_size > raw_size ? virt_size : raw_size;
        if (rva >= virt_addr && rva < virt_addr + span) {
            uint32_t off = raw_ptr + (rva - virt_addr);
            if (off < file_size) return off;
        }
    }
    return 0;
}

bool sx_inspect_pe_dll(const char *dll_path, PeDllInfo *out) {
    memset(out, 0, sizeof(*out));
    if (!dll_path || !dll_path[0]) return false;

    FILE *fp = fopen(dll_path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 256 || sz > 64 * 1024 * 1024) {
        fclose(fp);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t read_n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (read_n < 256) {
        free(buf);
        return false;
    }

    if (buf[0] != 'M' || buf[1] != 'Z') {
        free(buf);
        return false;
    }
    uint32_t pe_off = rd_le32(buf + 0x3c);
    if ((size_t)pe_off + 24 >= read_n) {
        free(buf);
        return false;
    }
    if (memcmp(buf + pe_off, "PE\0\0", 4) != 0) {
        free(buf);
        return false;
    }

    const uint8_t *coff = buf + pe_off + 4;
    uint16_t machine = rd_le16(coff);
    uint16_t num_secs = rd_le16(coff + 2);
    uint16_t opt_size = rd_le16(coff + 16);
    if (machine == 0x8664) {
        sx_safe_strcpy(out->machine_str, sizeof(out->machine_str), "x86_64");
    } else {
        snprintf(out->machine_str, sizeof(out->machine_str), "0x%04x", machine);
    }

    const uint8_t *opt = coff + 20;
    if ((size_t)(opt - buf) + opt_size > read_n || opt_size < 112) {
        free(buf);
        return false;
    }
    uint16_t magic = rd_le16(opt);
    if (magic != 0x020b) { /* PE32+ */
        free(buf);
        return false;
    }
    out->valid_pe64 = true;

    /* DataDirectory[0] = Export Table at offset 112 in PE32+ Optional Header */
    uint32_t exp_rva = rd_le32(opt + 112);
    uint32_t exp_size = rd_le32(opt + 116);
    const uint8_t *sec_tbl = opt + opt_size;
    if ((size_t)(sec_tbl - buf) + (size_t)num_secs * 40 > read_n) {
        free(buf);
        return true;
    }

    if (exp_rva != 0 && exp_size > 0) {
        uint32_t exp_off = rva_to_offset(sec_tbl, num_secs, exp_rva, read_n);
        if (exp_off != 0 && (size_t)exp_off + 40 <= read_n) {
            uint32_t num_names = rd_le32(buf + exp_off + 24);
            uint32_t names_rva = rd_le32(buf + exp_off + 32);
            uint32_t names_off = rva_to_offset(sec_tbl, num_secs, names_rva, read_n);
            out->export_count = (int)num_names;

            if (names_off != 0 && num_names <= 4096) {
                for (uint32_t i = 0; i < num_names; i++) {
                    if ((size_t)names_off + (i + 1) * 4 > read_n) break;
                    uint32_t fn_rva = rd_le32(buf + names_off + i * 4);
                    uint32_t fn_off = rva_to_offset(sec_tbl, num_secs, fn_rva, read_n);
                    if (fn_off == 0 || fn_off >= read_n) continue;
                    const char *fn_name = (const char *)(buf + fn_off);
                    size_t max_len = read_n - fn_off;
                    if (strnlen(fn_name, max_len) >= max_len) continue;
                    if (strcmp(fn_name, "xessVKCreateContext") == 0) out->has_xess_vk_create = true;
                    if (strcmp(fn_name, "xessD3D12CreateContext") == 0) out->has_xess_d3d12_create = true;
                    if (strcmp(fn_name, "xessFGCreateContext") == 0) out->has_xess_fg_create = true;
                }
            }
        }
    }

    free(buf);
    return true;
}
