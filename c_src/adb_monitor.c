#define _POSIX_C_SOURCE 200809L
#include "adb_monitor.h"
#include "dg2_translator.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void join_path(char *dst, size_t dst_size, const char *a, const char *b) {
    size_t len = strlen(a);
    if (len > 0 && a[len - 1] == '/') {
        snprintf(dst, dst_size, "%s%s", a, b);
    } else {
        snprintf(dst, dst_size, "%s/%s", a, b);
    }
}

bool sx_find_in_path(const char *bin_name, char *out_path, size_t out_size) {
    const char *path_env = getenv("PATH");
    if (!path_env || !bin_name) return false;

    char *copy = strdup(path_env);
    if (!copy) return false;

    char *saveptr = NULL;
    char *dir = strtok_r(copy, ":", &saveptr);
    while (dir) {
        char candidate[SX_MAX_PATH];
        join_path(candidate, sizeof(candidate), dir, bin_name);
        if (sx_is_executable(candidate)) {
            sx_safe_strcpy(out_path, out_size, candidate);
            free(copy);
            return true;
        }
        dir = strtok_r(NULL, ":", &saveptr);
    }
    free(copy);
    return false;
}

static bool should_skip_dir(const char *name) {
    if (name[0] == '.') return true;
    if (strcmp(name, "node_modules") == 0) return true;
    if (strcmp(name, "__pycache__") == 0) return true;
    return false;
}

static bool search_file_recursive(const char *dir_path, const char *target_name,
                                  bool require_exec, char *out_path, size_t out_size, int depth) {
    if (depth > 3 || !sx_dir_exists(dir_path)) return false;
    DIR *d = opendir(dir_path);
    if (!d) return false;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (should_skip_dir(ent->d_name)) continue;
        char full[SX_MAX_PATH];
        join_path(full, sizeof(full), dir_path, ent->d_name);
        if (strcmp(ent->d_name, target_name) == 0) {
            bool ok = require_exec ? sx_is_executable(full) : sx_file_exists(full);
            if (ok) {
                sx_safe_strcpy(out_path, out_size, full);
                closedir(d);
                return true;
            }
        }
        if (sx_dir_exists(full)) {
            if (search_file_recursive(full, target_name, require_exec, out_path, out_size, depth + 1)) {
                closedir(d);
                return true;
            }
        }
    }
    closedir(d);
    return false;
}

void sx_parse_scrcpy_version_line(const char *line, char *out_ver, size_t out_size) {
    if (!out_ver || out_size == 0) return;
    out_ver[0] = '\0';
    if (!line) return;

    const char *p = line;
    while (*p && isspace((unsigned char)*p)) p++;
    if (strncmp(p, "scrcpy", 6) == 0 && isspace((unsigned char)p[6])) {
        p += 6;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    size_t i = 0;
    while (*p && !isspace((unsigned char)*p) && *p != '<' && i + 1 < out_size) {
        out_ver[i++] = *p++;
    }
    out_ver[i] = '\0';
}

static void read_scrcpy_version(const char *scrcpy_bin, char *out_ver, size_t out_size) {
    out_ver[0] = '\0';
    if (!sx_is_executable(scrcpy_bin)) return;
    char cmd[SX_MAX_PATH + 32];
    snprintf(cmd, sizeof(cmd), "\"%s\" --version 2>/dev/null", scrcpy_bin);
    FILE *fp = popen(cmd, "r");
    if (!fp) return;
    char line[256];
    if (fgets(line, sizeof(line), fp)) {
        sx_parse_scrcpy_version_line(line, out_ver, out_size);
    }
    pclose(fp);
}

void sx_probe_paths(const char *scrcpy_dir, const char *xess_dir, PathProbeResult *out) {
    memset(out, 0, sizeof(*out));
    sx_probe_dg2_driver(&out->dg2);

    /* Probe scrcpy directory (direct or nested subfolder) */
    if (scrcpy_dir && sx_dir_exists(scrcpy_dir)) {
        char candidate[SX_MAX_PATH];

        join_path(candidate, sizeof(candidate), scrcpy_dir, "scrcpy");
        if (sx_is_executable(candidate)) {
            out->has_scrcpy_bin = true;
            sx_safe_strcpy(out->scrcpy_bin_path, sizeof(out->scrcpy_bin_path), candidate);
        } else if (search_file_recursive(scrcpy_dir, "scrcpy", true, candidate, sizeof(candidate), 0)) {
            out->has_scrcpy_bin = true;
            sx_safe_strcpy(out->scrcpy_bin_path, sizeof(out->scrcpy_bin_path), candidate);
        }

        join_path(candidate, sizeof(candidate), scrcpy_dir, "scrcpy-server");
        if (sx_file_exists(candidate)) {
            out->has_scrcpy_server = true;
            sx_safe_strcpy(out->scrcpy_server_path, sizeof(out->scrcpy_server_path), candidate);
        } else if (search_file_recursive(scrcpy_dir, "scrcpy-server", false, candidate, sizeof(candidate), 0)) {
            out->has_scrcpy_server = true;
            sx_safe_strcpy(out->scrcpy_server_path, sizeof(out->scrcpy_server_path), candidate);
        }

        join_path(candidate, sizeof(candidate), scrcpy_dir, "adb");
        if (sx_is_executable(candidate)) {
            out->has_adb_in_dir = true;
            sx_safe_strcpy(out->adb_bin_path, sizeof(out->adb_bin_path), candidate);
        } else if (search_file_recursive(scrcpy_dir, "adb", true, candidate, sizeof(candidate), 0)) {
            out->has_adb_in_dir = true;
            sx_safe_strcpy(out->adb_bin_path, sizeof(out->adb_bin_path), candidate);
        }

        if (out->has_scrcpy_bin) {
            read_scrcpy_version(out->scrcpy_bin_path, out->scrcpy_version, sizeof(out->scrcpy_version));
        }
    }

    if (!out->has_scrcpy_bin) {
        char path_scrcpy[SX_MAX_PATH];
        if (sx_find_in_path("scrcpy", path_scrcpy, sizeof(path_scrcpy))) {
            out->has_scrcpy_bin = true;
            sx_safe_strcpy(out->scrcpy_bin_path, sizeof(out->scrcpy_bin_path), path_scrcpy);
            read_scrcpy_version(out->scrcpy_bin_path, out->scrcpy_version, sizeof(out->scrcpy_version));
        }
    }

    if (!out->has_adb_in_dir) {
        char path_adb[SX_MAX_PATH];
        if (sx_find_in_path("adb", path_adb, sizeof(path_adb))) {
            out->has_adb_in_path = true;
            sx_safe_strcpy(out->adb_bin_path, sizeof(out->adb_bin_path), path_adb);
        }
    }

    out->scrcpy_dir_valid = (out->has_scrcpy_bin || out->has_scrcpy_server) &&
                            (out->has_adb_in_dir || out->has_adb_in_path);

    /* Probe Intel XeSS SDK directory (if provided) and Intel DG2 kernel driver */
    if (xess_dir && sx_dir_exists(xess_dir)) {
        out->xess_dir_valid = true;
        char found[SX_MAX_PATH];

        if (search_file_recursive(xess_dir, "xess_vk.h", false, found, sizeof(found), 0) ||
            search_file_recursive(xess_dir, "xess.h", false, found, sizeof(found), 0)) {
            out->has_xess_headers = true;
        }
        if (search_file_recursive(xess_dir, "xess_fg.h", false, found, sizeof(found), 0)) {
            out->has_xess_fg_header = true;
        }
        if (search_file_recursive(xess_dir, "libxess.so", false, found, sizeof(found), 0)) {
            out->has_xess_linux_so = true;
            sx_safe_strcpy(out->xess_so_path, sizeof(out->xess_so_path), found);
        }
        if (search_file_recursive(xess_dir, "libxess_fg.so", false, found, sizeof(found), 0)) {
            out->has_xess_fg_linux_so = true;
            sx_safe_strcpy(out->xess_fg_so_path, sizeof(out->xess_fg_so_path), found);
        }
        if (search_file_recursive(xess_dir, "libxess.dll", false, found, sizeof(found), 0)) {
            out->has_xess_windows_dll = true;
            sx_safe_strcpy(out->xess_dll_path, sizeof(out->xess_dll_path), found);
            sx_inspect_pe_dll(found, &out->xess_pe);
        }
        if (search_file_recursive(xess_dir, "libxess_fg.dll", false, found, sizeof(found), 0)) {
            out->has_xess_windows_dll = true;
            sx_safe_strcpy(out->xess_fg_dll_path, sizeof(out->xess_fg_dll_path), found);
        }
    }

    if (out->has_xess_linux_so) {
        snprintf(out->xess_status_msg, sizeof(out->xess_status_msg),
                 "libxess.so nativo listo%s.",
                 out->dg2.is_dg2 ? " (GPU Intel DG2)" : "");
    } else if (out->has_xess_windows_dll && out->xess_pe.valid_pe64) {
        snprintf(out->xess_status_msg, sizeof(out->xess_status_msg),
                 "Traductor XeSS DLL->Linux (%d exports PE64) + Driver %s (%s).",
                 out->xess_pe.export_count,
                 out->dg2.kernel_driver[0] ? out->dg2.kernel_driver : "Vulkan",
                 out->dg2.is_dg2 ? "Intel DG2" : "Linux GPU");
    } else if (out->dg2.is_dg2 || out->dg2.found_intel_drm) {
        snprintf(out->xess_status_msg, sizeof(out->xess_status_msg),
                 "Traductor nativo en C sobre driver kernel %s (%s) + Vulkan.",
                 out->dg2.kernel_driver[0] ? out->dg2.kernel_driver : "i915/xe",
                 out->dg2.is_dg2 ? "Intel Arc DG2" : (out->dg2.vulkan_device_name[0] ? out->dg2.vulkan_device_name : "Intel GPU"));
    } else {
        snprintf(out->xess_status_msg, sizeof(out->xess_status_msg),
                 "Traductor XeSS en C activo (CAS + Flujo Optico%s).",
                 out->dg2.vulkan_device_name[0] ? ", Vulkan disponible" : "");
    }
}

static AdbDeviceState parse_state(const char *s) {
    if (strcmp(s, "device") == 0) return DEV_STATE_DEVICE;
    if (strcmp(s, "unauthorized") == 0) return DEV_STATE_UNAUTHORIZED;
    if (strcmp(s, "offline") == 0) return DEV_STATE_OFFLINE;
    return DEV_STATE_UNKNOWN;
}

int sx_parse_adb_devices_output(const char *output, AdbDeviceInfo *devices, int max_devices) {
    if (!output || !devices || max_devices <= 0) return 0;

    char *buf = strdup(output);
    if (!buf) return 0;

    int count = 0;
    char *line_save = NULL;
    char *line = strtok_r(buf, "\r\n", &line_save);
    while (line && count < max_devices) {
        while (*line && isspace((unsigned char)*line)) line++;
        if (*line == '\0' || strncmp(line, "List of devices", 15) == 0 || line[0] == '*') {
            line = strtok_r(NULL, "\r\n", &line_save);
            continue;
        }

        char *tok_save = NULL;
        char *serial = strtok_r(line, " \t", &tok_save);
        char *state = strtok_r(NULL, " \t", &tok_save);
        if (!serial || !state) {
            line = strtok_r(NULL, "\r\n", &line_save);
            continue;
        }

        AdbDeviceInfo *d = &devices[count];
        memset(d, 0, sizeof(*d));
        sx_safe_strcpy(d->serial, sizeof(d->serial), serial);
        sx_safe_strcpy(d->state_str, sizeof(d->state_str), state);
        d->state = parse_state(state);
        d->is_usb = (strchr(serial, ':') == NULL);

        char *kv = strtok_r(NULL, " \t", &tok_save);
        while (kv) {
            if (strncmp(kv, "usb:", 4) == 0) {
                sx_safe_strcpy(d->usb_path, sizeof(d->usb_path), kv + 4);
                d->is_usb = true;
            } else if (strncmp(kv, "product:", 8) == 0) {
                sx_safe_strcpy(d->product, sizeof(d->product), kv + 8);
            } else if (strncmp(kv, "model:", 6) == 0) {
                sx_safe_strcpy(d->model, sizeof(d->model), kv + 6);
            } else if (strncmp(kv, "device:", 7) == 0) {
                sx_safe_strcpy(d->device_name, sizeof(d->device_name), kv + 7);
            } else if (strncmp(kv, "transport_id:", 13) == 0) {
                sx_safe_strcpy(d->transport_id, sizeof(d->transport_id), kv + 13);
            }
            kv = strtok_r(NULL, " \t", &tok_save);
        }

        count++;
        line = strtok_r(NULL, "\r\n", &line_save);
    }

    free(buf);
    return count;
}

int sx_list_adb_devices(const char *adb_bin_path, AdbDeviceInfo *devices, int max_devices) {
    char resolved[SX_MAX_PATH];
    if (adb_bin_path && sx_is_executable(adb_bin_path)) {
        sx_safe_strcpy(resolved, sizeof(resolved), adb_bin_path);
    } else if (!sx_find_in_path("adb", resolved, sizeof(resolved))) {
        return -1;
    }

    char cmd[SX_MAX_PATH + 32];
    snprintf(cmd, sizeof(cmd), "\"%s\" devices -l 2>/dev/null", resolved);
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;

    char output[16384];
    size_t total = 0;
    size_t n = 0;
    while (total + 1 < sizeof(output) &&
           (n = fread(output + total, 1, sizeof(output) - 1 - total, fp)) > 0) {
        total += n;
    }
    output[total] = '\0';
    pclose(fp);

    return sx_parse_adb_devices_output(output, devices, max_devices);
}
