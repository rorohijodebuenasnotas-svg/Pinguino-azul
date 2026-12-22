#ifndef SCRCPY_XESS_COMMON_H
#define SCRCPY_XESS_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define SX_MAX_PATH 1024
#define SX_MAX_DEVICES 32
#define SX_MAX_BINDINGS 64

typedef enum {
    XESS_PRESET_OFF = 0,
    XESS_PRESET_ULTRA_PERFORMANCE = 1,
    XESS_PRESET_PERFORMANCE = 2,
    XESS_PRESET_BALANCED = 3,
    XESS_PRESET_QUALITY = 4,
    XESS_PRESET_ULTRA_QUALITY = 5
} XessPreset;

typedef enum {
    DEV_STATE_UNKNOWN = 0,
    DEV_STATE_DEVICE = 1,
    DEV_STATE_UNAUTHORIZED = 2,
    DEV_STATE_OFFLINE = 3
} AdbDeviceState;

typedef struct {
    char serial[128];
    char state_str[32];
    AdbDeviceState state;
    char usb_path[64];
    char product[64];
    char model[64];
    char device_name[64];
    char transport_id[32];
    bool is_usb;
} AdbDeviceInfo;

typedef struct {
    bool found_intel_drm;
    bool is_dg2;
    char kernel_driver[32];
    char pci_device_id[16];
    char vulkan_device_name[128];
    bool vulkan_intel;
} Dg2DeviceInfo;

typedef struct {
    bool valid_pe64;
    int export_count;
    bool has_xess_vk_create;
    bool has_xess_d3d12_create;
    bool has_xess_fg_create;
    char machine_str[32];
} PeDllInfo;

typedef struct {
    bool scrcpy_dir_valid;
    bool has_scrcpy_bin;
    bool has_scrcpy_server;
    bool has_adb_in_dir;
    bool has_adb_in_path;
    char scrcpy_bin_path[SX_MAX_PATH];
    char scrcpy_server_path[SX_MAX_PATH];
    char adb_bin_path[SX_MAX_PATH];
    char scrcpy_version[64];

    bool xess_dir_valid;
    bool has_xess_headers;
    bool has_xess_fg_header;
    bool has_xess_linux_so;
    bool has_xess_fg_linux_so;
    bool has_xess_windows_dll;
    char xess_so_path[SX_MAX_PATH];
    char xess_fg_so_path[SX_MAX_PATH];
    char xess_dll_path[SX_MAX_PATH];
    char xess_fg_dll_path[SX_MAX_PATH];
    char xess_status_msg[384];

    Dg2DeviceInfo dg2;
    PeDllInfo xess_pe;
} PathProbeResult;

typedef struct {
    char scrcpy_dir[SX_MAX_PATH];
    char xess_dir[SX_MAX_PATH];
    char device_serial[128];
    char keymap_path[SX_MAX_PATH];
    char video_codec[16];
    int max_size;
    int max_fps;
    int bit_rate_mbps;
    XessPreset xess_preset;
    bool enable_frame_gen;
    int fg_multiplier;
    int fg_profile;     /* 0 = standard, 1 = codm, 2 = sharp */
    int codm_hud_mode;  /* 0 = MP (Multijugador), 1 = BR (Battle Royale) */
    int control_mode;   /* 0 = auto (scrcpy + ADB fallback), 1 = scrcpy, 2 = adb */
    bool pipeline_mode;
    bool no_audio;
    bool turn_screen_off;
    bool stay_awake;
} LauncherConfig;

void sx_safe_strcpy(char *dst, size_t dst_size, const char *src);
bool sx_file_exists(const char *path);
bool sx_is_executable(const char *path);
bool sx_dir_exists(const char *path);
void sx_json_escape(const char *src, char *dst, size_t dst_size);

#endif
