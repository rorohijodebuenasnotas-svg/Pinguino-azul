#define _POSIX_C_SOURCE 200809L
#include "adb_monitor.h"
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

static bool search_file_recursive(const char *dir_path, const char *target_name, char *out_path, size_t out_size, int depth) {
    if (depth > 4 || !sx_dir_exists(dir_path)) return false;
    DIR *d = opendir(dir_path);
    if (!d) return false;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[SX_MAX_PATH];
        join_path(full, sizeof(full), dir_path, ent->d_name);
        if (strcmp(ent->d_name, target_name) == 0 && sx_file_exists(full)) {
            sx_safe_strcpy(out_path, out_size, full);
            closedir(d);
            return true;
        }
        if (sx_dir_exists(full)) {
            if (search_file_recursive(full, target_name, out_path, out_size, depth + 1)) {
                closedir(d);
                return true;
            }
        }
    }
    closedir(d);
    return false;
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
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "scrcpy ", 7) == 0) {
            sx_safe_strcpy(out_ver, out_size, line + 7);
        } else {
            sx_safe_strcpy(out_ver, out_size, line);
        }
    }
    pclose(fp);
}

void sx_probe_paths(const char *scrcpy_dir, const char *xess_dir, PathProbeResult *out) {
    memset(out, 0, sizeof(*out));

    /* Probe scrcpy directory */
    if (scrcpy_dir && sx_dir_exists(scrcpy_dir)) {
        char candidate[SX_MAX_PATH];

        join_path(candidate, sizeof(candidate), scrcpy_dir, "scrcpy");
        if (sx_is_executable(candidate)) {
            out->has_scrcpy_bin = true;
            sx_safe_strcpy(out->scrcpy_bin_path, sizeof(out->scrcpy_bin_path), candidate);
        }

        join_path(candidate, sizeof(candidate), scrcpy_dir, "scrcpy-server");
        if (sx_file_exists(candidate)) {
            out->has_scrcpy_server = true;
            sx_safe_strcpy(out->scrcpy_server_path, sizeof(out->scrcpy_server_path), candidate);
        } else if (search_file_recursive(scrcpy_dir, "scrcpy-server", candidate, sizeof(candidate), 0)) {
            out->has_scrcpy_server = true;
            sx_safe_strcpy(out->scrcpy_server_path, sizeof(out->scrcpy_server_path), candidate);
        }

        join_path(candidate, sizeof(candidate), scrcpy_dir, "adb");
        if (sx_is_executable(candidate)) {
            out->has_adb_in_dir = true;
            sx_safe_strcpy(out->adb_bin_path, sizeof(out->adb_bin_path), candidate);
        }

        if (out->has_scrcpy_bin) {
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

    /* Probe unpacked Intel XeSS SDK directory */
    if (xess_dir && sx_dir_exists(xess_dir)) {
        out->xess_dir_valid = true;
        char found[SX_MAX_PATH];

        if (search_file_recursive(xess_dir, "xess_vk.h", found, sizeof(found), 0) ||
            search_file_recursive(xess_dir, "xess.h", found, sizeof(found), 0)) {
            out->has_xess_headers = true;
        }
        if (search_file_recursive(xess_dir, "xess_fg.h", found, sizeof(found), 0)) {
            out->has_xess_fg_header = true;
        }
        if (search_file_recursive(xess_dir, "libxess.so", found, sizeof(found), 0)) {
            out->has_xess_linux_so = true;
            sx_safe_strcpy(out->xess_so_path, sizeof(out->xess_so_path), found);
        }
        if (search_file_recursive(xess_dir, "libxess_fg.so", found, sizeof(found), 0)) {
            out->has_xess_fg_linux_so = true;
            sx_safe_strcpy(out->xess_fg_so_path, sizeof(out->xess_fg_so_path), found);
        }
        if (search_file_recursive(xess_dir, "libxess.dll", found, sizeof(found), 0) ||
            search_file_recursive(xess_dir, "libxess_fg.dll", found, sizeof(found), 0)) {
            out->has_xess_windows_dll = true;
        }

        if (out->has_xess_linux_so && out->has_xess_fg_linux_so) {
            sx_safe_strcpy(out->xess_status_msg, sizeof(out->xess_status_msg),
                           "Intel XeSS SDK Linux nativo (.so SR + FG) listo para dlopen.");
        } else if (out->has_xess_linux_so) {
            sx_safe_strcpy(out->xess_status_msg, sizeof(out->xess_status_msg),
                           "libxess.so detectado; FG usara estimacion de flujo optico en C.");
        } else if (out->has_xess_windows_dll || out->has_xess_headers) {
            sx_safe_strcpy(out->xess_status_msg, sizeof(out->xess_status_msg),
                           "SDK detectado (headers/DLLs). Falta libxess.so nativo para Linux; se usara pipeline temporal/flujo optico C.");
        } else {
            out->xess_dir_valid = false;
            sx_safe_strcpy(out->xess_status_msg, sizeof(out->xess_status_msg),
                           "No se encontraron headers ni librerias de Intel XeSS en la carpeta.");
        }
    } else {
        sx_safe_strcpy(out->xess_status_msg, sizeof(out->xess_status_msg),
                       "Carpeta Intel XeSS SDK no seleccionada.");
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

        /* Heuristic: TCP/IP ADB serials contain ':' (ip:port) unless mDNS; USB tokens include "usb:" */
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
