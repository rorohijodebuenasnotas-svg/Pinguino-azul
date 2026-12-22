#ifndef SCRCPY_XESS_ADB_BOOST_H
#define SCRCPY_XESS_ADB_BOOST_H

#include "common.h"
#include <sys/types.h>

#define SX_ADB_MAX_TRACKED_PTRS 16

typedef struct {
    bool in_use;
    uint64_t pointer_id;
    int32_t last_x;
    int32_t last_y;
    int64_t down_ms;
} AdbTrackedPointer;

typedef struct {
    int write_fd;
    int read_fd;
    pid_t pid;
    bool active;
    bool warned_inject;
    char adb_bin[SX_MAX_PATH];
    char serial[128];
    AdbTrackedPointer ptrs[SX_ADB_MAX_TRACKED_PTRS];
} AdbInputPipe;

typedef struct {
    bool ok;
    long ram_before_mb;
    long ram_after_mb;
    int apps_stopped;
    int telemetry_stopped;
    bool telemetry_settings_set;
    bool anims_disabled;
    bool perf_mode_set;
    bool refresh_hint_set;
    char notes[512];
} AdbBoostResult;

typedef struct {
    int cycles;
    int apps_killed;
    int telemetry_killed;
    int settings_enforced;
    long ram_avail_mb;
    char foreground_pkg[160];
    char last_killed[160];
} AdbDiabloWatchStats;

void sx_adb_pipe_init(AdbInputPipe *p);
bool sx_adb_pipe_start(AdbInputPipe *p, const char *adb_bin, const char *serial);
void sx_adb_pipe_stop(AdbInputPipe *p);
void sx_adb_pipe_drain_logs(AdbInputPipe *p);

bool sx_adb_pipe_tap(AdbInputPipe *p, int32_t x, int32_t y);
bool sx_adb_pipe_swipe(AdbInputPipe *p, int32_t x1, int32_t y1,
                       int32_t x2, int32_t y2, int duration_ms);
bool sx_adb_pipe_keyevent(AdbInputPipe *p, int32_t keycode);
bool sx_adb_pipe_dispatch_touch(AdbInputPipe *p, uint8_t action,
                                uint64_t pointer_id, int32_t x, int32_t y);

/* Returns true if package name should be preserved during Modo Diablo force-stop */
bool sx_adb_should_skip_package(const char *pkg);
bool sx_adb_is_telemetry_package(const char *pkg);
bool sx_adb_is_safe_pkg_name(const char *pkg);

bool sx_adb_diablo_boost(const char *adb_bin, const char *serial, AdbBoostResult *out);
bool sx_adb_diablo_restore(const char *adb_bin, const char *serial, AdbBoostResult *out);

bool sx_adb_diablo_fetch_packages(const char *adb_bin, const char *serial,
                                  char *third_party_buf, size_t third_cap,
                                  char *all_buf, size_t all_cap);
bool sx_adb_diablo_watchdog_cycle(const char *adb_bin, const char *serial,
                                  const char *third_party_pkgs,
                                  const char *all_pkgs,
                                  AdbDiabloWatchStats *stats);

#endif
