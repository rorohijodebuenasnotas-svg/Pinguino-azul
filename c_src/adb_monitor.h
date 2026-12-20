#ifndef SCRCPY_XESS_ADB_MONITOR_H
#define SCRCPY_XESS_ADB_MONITOR_H

#include "common.h"

void sx_parse_scrcpy_version_line(const char *line, char *out_ver, size_t out_size);
void sx_probe_paths(const char *scrcpy_dir, const char *xess_dir, PathProbeResult *out);
int sx_parse_adb_devices_output(const char *output, AdbDeviceInfo *devices, int max_devices);
int sx_list_adb_devices(const char *adb_bin_path, AdbDeviceInfo *devices, int max_devices);
bool sx_find_in_path(const char *bin_name, char *out_path, size_t out_size);

#endif
