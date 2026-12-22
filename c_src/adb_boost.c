#define _POSIX_C_SOURCE 200809L
#include "adb_boost.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000);
}

void sx_adb_pipe_init(AdbInputPipe *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->write_fd = -1;
    p->read_fd = -1;
    p->pid = -1;
}

bool sx_adb_pipe_start(AdbInputPipe *p, const char *adb_bin, const char *serial) {
    if (!p || !adb_bin || !adb_bin[0] || !serial || !serial[0]) return false;
    if (p->active && p->write_fd >= 0 && p->pid > 0) {
        return true;
    }

    sx_adb_pipe_stop(p);

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (pipe(in_pipe) != 0) return false;
    if (pipe(out_pipe) != 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        return false;
    }

    if (pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);
        close(in_pipe[0]);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(out_pipe[1]);
        execl(adb_bin, adb_bin, "-s", serial, "shell", (char *)NULL);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    int wflags = fcntl(in_pipe[1], F_GETFL, 0);
    if (wflags >= 0) fcntl(in_pipe[1], F_SETFL, wflags | O_NONBLOCK);
    int rflags = fcntl(out_pipe[0], F_GETFL, 0);
    if (rflags >= 0) fcntl(out_pipe[0], F_SETFL, rflags | O_NONBLOCK);

    p->write_fd = in_pipe[1];
    p->read_fd = out_pipe[0];
    p->pid = pid;
    p->active = true;
    p->warned_inject = false;
    sx_safe_strcpy(p->adb_bin, sizeof(p->adb_bin), adb_bin);
    sx_safe_strcpy(p->serial, sizeof(p->serial), serial);
    memset(p->ptrs, 0, sizeof(p->ptrs));
    return true;
}

void sx_adb_pipe_stop(AdbInputPipe *p) {
    if (!p) return;
    if (p->write_fd >= 0) {
        const char *exit_cmd = "exit\n";
        ssize_t ignored = write(p->write_fd, exit_cmd, 5);
        (void)ignored;
        close(p->write_fd);
        p->write_fd = -1;
    }
    if (p->read_fd >= 0) {
        close(p->read_fd);
        p->read_fd = -1;
    }
    if (p->pid > 0) {
        int st = 0;
        if (waitpid(p->pid, &st, WNOHANG) == 0) {
            kill(p->pid, SIGTERM);
            waitpid(p->pid, &st, 0);
        }
        p->pid = -1;
    }
    p->active = false;
    memset(p->ptrs, 0, sizeof(p->ptrs));
}

void sx_adb_pipe_drain_logs(AdbInputPipe *p) {
    if (!p || p->read_fd < 0) return;
    char buf[1024];
    ssize_t n;
    while ((n = read(p->read_fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        if (!p->warned_inject &&
            (strstr(buf, "INJECT_EVENTS") != NULL || strstr(buf, "SecurityException") != NULL)) {
            p->warned_inject = true;
            fprintf(stderr,
                    "[AVISO Xiaomi/MIUI] ADB input requiere \"Depuracion USB (Ajustes de seguridad)\" "
                    "activado en Opciones de desarrollador para inyectar toques y teclas.\n");
            fflush(stderr);
        }
    }
}

static bool adb_pipe_write_cmd(AdbInputPipe *p, const char *cmd) {
    if (!p || !p->active || p->write_fd < 0 || !cmd) return false;
    sx_adb_pipe_drain_logs(p);

    if (p->pid > 0) {
        int st = 0;
        if (waitpid(p->pid, &st, WNOHANG) == p->pid) {
            p->pid = -1;
            p->active = false;
            return false;
        }
    }

    size_t len = strlen(cmd);
    ssize_t n = write(p->write_fd, cmd, len);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return false;
    }
    return n == (ssize_t)len;
}

bool sx_adb_pipe_tap(AdbInputPipe *p, int32_t x, int32_t y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "input tap %d %d\n", (int)x, (int)y);
    return adb_pipe_write_cmd(p, cmd);
}

bool sx_adb_pipe_swipe(AdbInputPipe *p, int32_t x1, int32_t y1,
                       int32_t x2, int32_t y2, int duration_ms) {
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 < 0) x2 = 0;
    if (y2 < 0) y2 = 0;
    if (duration_ms < 10) duration_ms = 10;
    if (duration_ms > 500) duration_ms = 500;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "input swipe %d %d %d %d %d\n",
             (int)x1, (int)y1, (int)x2, (int)y2, duration_ms);
    return adb_pipe_write_cmd(p, cmd);
}

bool sx_adb_pipe_keyevent(AdbInputPipe *p, int32_t keycode) {
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "input keyevent %d\n", (int)keycode);
    return adb_pipe_write_cmd(p, cmd);
}

static AdbTrackedPointer *find_or_alloc_ptr(AdbInputPipe *p, uint64_t pointer_id, bool create) {
    AdbTrackedPointer *free_slot = NULL;
    for (int i = 0; i < SX_ADB_MAX_TRACKED_PTRS; i++) {
        if (p->ptrs[i].in_use && p->ptrs[i].pointer_id == pointer_id) {
            return &p->ptrs[i];
        }
        if (!p->ptrs[i].in_use && !free_slot) {
            free_slot = &p->ptrs[i];
        }
    }
    if (create && free_slot) {
        free_slot->in_use = true;
        free_slot->pointer_id = pointer_id;
        free_slot->down_ms = mono_ms();
        return free_slot;
    }
    return NULL;
}

bool sx_adb_pipe_dispatch_touch(AdbInputPipe *p, uint8_t action,
                                uint64_t pointer_id, int32_t x, int32_t y) {
    if (!p || !p->active) return false;
    /* AMOTION_EVENT_ACTION_DOWN=0, UP=1, MOVE=2 */
    if (action == 0) {
        AdbTrackedPointer *slot = find_or_alloc_ptr(p, pointer_id, true);
        if (slot) {
            slot->last_x = x;
            slot->last_y = y;
            slot->down_ms = mono_ms();
        }
        /* For taps (non-DPAD/AIM pointer IDs >= 1000 or raw touch), fire tap immediately for crisp feel */
        if (pointer_id >= 1000) {
            return sx_adb_pipe_tap(p, x, y);
        }
        return true;
    } else if (action == 2) {
        AdbTrackedPointer *slot = find_or_alloc_ptr(p, pointer_id, true);
        if (!slot) return false;
        int dx = abs((int)(x - slot->last_x));
        int dy = abs((int)(y - slot->last_y));
        if (dx < 8 && dy < 8) {
            return true; /* throttle tiny ADB micro-moves to prevent shell queue buildup */
        }
        bool ok = sx_adb_pipe_swipe(p, slot->last_x, slot->last_y, x, y, 45);
        slot->last_x = x;
        slot->last_y = y;
        return ok;
    } else if (action == 1) {
        AdbTrackedPointer *slot = find_or_alloc_ptr(p, pointer_id, false);
        if (slot) {
            int dx = abs((int)(x - slot->last_x));
            int dy = abs((int)(y - slot->last_y));
            bool ok = true;
            if (pointer_id < 1000) {
                if (dx >= 6 || dy >= 6) {
                    ok = sx_adb_pipe_swipe(p, slot->last_x, slot->last_y, x, y, 35);
                } else if (pointer_id == 1) {
                    ok = sx_adb_pipe_tap(p, x, y);
                }
            }
            slot->in_use = false;
            return ok;
        }
        return true;
    }
    return false;
}

bool sx_adb_is_safe_pkg_name(const char *pkg) {
    if (!pkg || !pkg[0]) return false;
    size_t len = strlen(pkg);
    if (len < 3 || len > 180) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)pkg[i];
        if (!(isalnum(c) || c == '.' || c == '_')) {
            return false;
        }
    }
    return true;
}

bool sx_adb_should_skip_package(const char *pkg) {
    if (!pkg || !pkg[0]) return true;
    static const char *const protected_substr[] = {
        "callofduty",
        "codm",
        "tencent.tmgp.cod",
        "garena.game.codm",
        "vng.codm",
        "scrcpy",
        "inputmethod",
        "keyboard",
        "gboard",
        "swiftkey",
        "honeyboard",
        "latin",
        "launcher",
        "trebuchet",
        "systemui",
        "android.gms",
        "android.vending",
        "miui.home",
        "miui.securitycenter",
        "xiaomi.market",
        "adb",
        "termux",
        NULL
    };
    char low[256];
    size_t i = 0;
    for (; pkg[i] && i + 1 < sizeof(low); i++) {
        low[i] = (char)tolower((unsigned char)pkg[i]);
    }
    low[i] = '\0';

    for (int k = 0; protected_substr[k] != NULL; k++) {
        if (strstr(low, protected_substr[k]) != NULL) {
            return true;
        }
    }
    return false;
}

static bool run_adb_shell_capture(const char *adb_bin, const char *serial,
                                  const char *shell_cmd, char *out, size_t out_size) {
    if (out && out_size > 0) out[0] = '\0';
    if (!adb_bin || !adb_bin[0] || !serial || !serial[0] || !shell_cmd) return false;

    int out_pipe[2];
    if (pipe(out_pipe) != 0) return false;

    pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        return false;
    }

    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);
        close(out_pipe[0]);
        close(out_pipe[1]);
        execl(adb_bin, adb_bin, "-s", serial, "shell", shell_cmd, (char *)NULL);
        _exit(127);
    }

    close(out_pipe[1]);
    size_t total = 0;
    if (out && out_size > 1) {
        while (total + 1 < out_size) {
            ssize_t n = read(out_pipe[0], out + total, out_size - 1 - total);
            if (n > 0) {
                total += (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        out[total] = '\0';
    } else {
        char discard[256];
        while (read(out_pipe[0], discard, sizeof(discard)) > 0) {}
    }
    close(out_pipe[0]);

    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static long read_mem_available_mb(const char *adb_bin, const char *serial) {
    char buf[2048];
    if (!run_adb_shell_capture(adb_bin, serial, "cat /proc/meminfo", buf, sizeof(buf))) {
        return -1;
    }
    const char *p = strstr(buf, "MemAvailable:");
    if (!p) p = strstr(buf, "MemFree:");
    if (!p) return -1;
    p += strchr(p, ':') ? (size_t)(strchr(p, ':') - p + 1) : 0;
    long kb = strtol(p, NULL, 10);
    if (kb <= 0) return -1;
    return kb / 1024;
}

static void append_note(char *notes, size_t notes_size, const char *msg) {
    if (!notes || notes_size == 0 || !msg || !msg[0]) return;
    size_t cur = strlen(notes);
    if (cur > 0 && cur + 3 < notes_size) {
        strncat(notes, " | ", notes_size - cur - 1);
        cur = strlen(notes);
    }
    if (cur + 1 < notes_size) {
        strncat(notes, msg, notes_size - cur - 1);
    }
}

static const char *const k_telemetry_packages[] = {
    "com.miui.analytics",
    "com.miui.daemon",
    "com.miui.msa.global",
    "com.miui.bugreport",
    "com.miui.miservice",
    "com.miui.yellowpage",
    "com.miui.hybrid",
    "com.miui.hybrid.accessory",
    "com.miui.cloudbackup",
    "com.miui.cloudservice",
    "com.xiaomi.mipicks",
    "com.xiaomi.glgm",
    "com.xiaomi.discover",
    "com.xiaomi.payment",
    "com.xiaomi.xmsfkeeper",
    "com.facebook.services",
    "com.facebook.system",
    "com.facebook.appmanager",
    "com.google.android.feedback",
    "com.google.android.printservice.recommendation",
    "com.google.android.gms.location.history",
    "com.android.traceur",
    "com.android.bips",
    "com.debug.loggerui",
    "com.qualcomm.qti.qms.service.telemetry",
    "com.qualcomm.qti.telemetry",
    "com.mediatek.lbs.em2.ui",
    NULL
};

bool sx_adb_is_telemetry_package(const char *pkg) {
    if (!pkg || !pkg[0] || sx_adb_should_skip_package(pkg)) return false;
    for (int i = 0; k_telemetry_packages[i] != NULL; i++) {
        if (strcmp(pkg, k_telemetry_packages[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool pkg_list_contains(const char *pkg_list, const char *target) {
    if (!pkg_list || !target || !target[0]) return false;
    size_t tlen = strlen(target);
    const char *p = pkg_list;
    while (*p) {
        const char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') eol++;
        const char *line = p;
        size_t llen = (size_t)(eol - p);
        if (llen > 8 && strncmp(line, "package:", 8) == 0) {
            line += 8;
            llen -= 8;
            if (llen == tlen && memcmp(line, target, tlen) == 0) {
                return true;
            }
        }
        p = eol;
        while (*p == '\n' || *p == '\r') p++;
    }
    return false;
}

bool sx_adb_diablo_boost(const char *adb_bin, const char *serial, AdbBoostResult *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->ram_before_mb = -1;
    out->ram_after_mb = -1;

    if (!adb_bin || !adb_bin[0] || !serial || !serial[0]) {
        append_note(out->notes, sizeof(out->notes), "Falta adb o serial del dispositivo.");
        return false;
    }

    out->ram_before_mb = read_mem_available_mb(adb_bin, serial);

    char tmp[1024];
    run_adb_shell_capture(adb_bin, serial, "am kill-all", tmp, sizeof(tmp));

    /* Force-stop third-party background apps while protecting CoDM, launchers, keyboards & system */
    char pkg_buf[32768];
    if (run_adb_shell_capture(adb_bin, serial, "pm list packages -3", pkg_buf, sizeof(pkg_buf))) {
        char *saveptr = NULL;
        char *line = strtok_r(pkg_buf, "\r\n", &saveptr);
        while (line) {
            if (strncmp(line, "package:", 8) == 0) {
                const char *pkg = line + 8;
                if (sx_adb_is_safe_pkg_name(pkg) && !sx_adb_should_skip_package(pkg)) {
                    char cmd[256];
                    snprintf(cmd, sizeof(cmd), "am force-stop %s", pkg);
                    if (run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp))) {
                        out->apps_stopped++;
                    }
                }
            }
            line = strtok_r(NULL, "\r\n", &saveptr);
        }
    } else {
        append_note(out->notes, sizeof(out->notes), "No se pudo listar apps de usuario.");
    }

    /* Stop and restrict installed telemetry, analytics, ad & diagnostic services (reversible) */
    const size_t all_pkg_cap = 131072;
    char *all_pkgs = (char *)malloc(all_pkg_cap);
    if (all_pkgs) {
        if (run_adb_shell_capture(adb_bin, serial, "pm list packages", all_pkgs, all_pkg_cap)) {
            for (int i = 0; k_telemetry_packages[i] != NULL; i++) {
                const char *tpkg = k_telemetry_packages[i];
                if (!sx_adb_is_safe_pkg_name(tpkg) || sx_adb_should_skip_package(tpkg)) continue;
                if (!pkg_list_contains(all_pkgs, tpkg)) continue;
                char cmd[320];
                snprintf(cmd, sizeof(cmd), "am force-stop %s", tpkg);
                bool stopped = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
                snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_IN_BACKGROUND ignore", tpkg);
                bool op1 = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
                snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_ANY_IN_BACKGROUND ignore", tpkg);
                bool op2 = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
                if (stopped || op1 || op2) {
                    out->telemetry_stopped++;
                }
            }
        }
        free(all_pkgs);
    }

    /* Disable background Wi-Fi/BLE scans and telemetry/error-report uploads (reversible, keeps mobile data untouched) */
    bool s1 = run_adb_shell_capture(adb_bin, serial, "settings put global wifi_scan_always_enabled 0", tmp, sizeof(tmp));
    bool s2 = run_adb_shell_capture(adb_bin, serial, "settings put global ble_scan_always_enabled 0", tmp, sizeof(tmp));
    bool s3 = run_adb_shell_capture(adb_bin, serial, "settings put global send_action_app_error 0", tmp, sizeof(tmp));
    bool s4 = run_adb_shell_capture(adb_bin, serial, "settings put secure send_action_app_error 0", tmp, sizeof(tmp));
    bool s5 = run_adb_shell_capture(adb_bin, serial, "settings put global upload_log_pref 0", tmp, sizeof(tmp));
    bool s6 = run_adb_shell_capture(adb_bin, serial, "settings put global network_recommendations_enabled 0", tmp, sizeof(tmp));
    out->telemetry_settings_set = (s1 || s2 || s3 || s4 || s5 || s6);

    /* Disable UI animations safely (reversible via Restaurar) */
    bool a1 = run_adb_shell_capture(adb_bin, serial, "settings put global window_animation_scale 0", tmp, sizeof(tmp));
    bool a2 = run_adb_shell_capture(adb_bin, serial, "settings put global transition_animation_scale 0", tmp, sizeof(tmp));
    bool a3 = run_adb_shell_capture(adb_bin, serial, "settings put global animator_duration_scale 0", tmp, sizeof(tmp));
    out->anims_disabled = (a1 && a2 && a3);
    if (!out->anims_disabled) {
        append_note(out->notes, sizeof(out->notes), "Animaciones no modificadas (permisos MIUI/Android).");
    }

    /* Disable battery saver & request fixed performance mode (best-effort, non-root) */
    run_adb_shell_capture(adb_bin, serial, "settings put global low_power 0", tmp, sizeof(tmp));
    bool p1 = run_adb_shell_capture(adb_bin, serial, "cmd power set-fixed-performance-mode-enabled true", tmp, sizeof(tmp));
    bool p2 = run_adb_shell_capture(adb_bin, serial, "cmd power set-mode 0", tmp, sizeof(tmp));
    out->perf_mode_set = (p1 || p2);

    /* Best-effort peak refresh rate hint */
    out->refresh_hint_set = run_adb_shell_capture(adb_bin, serial, "settings put system peak_refresh_rate 120", tmp, sizeof(tmp));

    /* Trim caches safely */
    run_adb_shell_capture(adb_bin, serial, "pm trim-caches 512M", tmp, sizeof(tmp));

    struct timespec ts = {0, 350 * 1000 * 1000};
    nanosleep(&ts, NULL);
    out->ram_after_mb = read_mem_available_mb(adb_bin, serial);
    out->ok = true;

    if (out->ram_before_mb >= 0 && out->ram_after_mb >= 0) {
        long delta = out->ram_after_mb - out->ram_before_mb;
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "Modo Diablo activo (%+ld MB RAM libre, %d telemetria detenida, CoDM protegido)",
                 delta, out->telemetry_stopped);
        append_note(out->notes, sizeof(out->notes), msg);
    } else {
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "Modo Diablo aplicado (%d telemetria detenida, CoDM protegido).",
                 out->telemetry_stopped);
        append_note(out->notes, sizeof(out->notes), msg);
    }
    return true;
}

bool sx_adb_diablo_restore(const char *adb_bin, const char *serial, AdbBoostResult *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->ram_before_mb = -1;
    out->ram_after_mb = -1;

    if (!adb_bin || !adb_bin[0] || !serial || !serial[0]) {
        append_note(out->notes, sizeof(out->notes), "Falta adb o serial del dispositivo.");
        return false;
    }

    out->ram_before_mb = read_mem_available_mb(adb_bin, serial);

    char tmp[1024];

    /* Restore background execution permission for installed telemetry services */
    const size_t all_pkg_cap = 131072;
    char *all_pkgs = (char *)malloc(all_pkg_cap);
    int telemetry_restored = 0;
    if (all_pkgs) {
        if (run_adb_shell_capture(adb_bin, serial, "pm list packages", all_pkgs, all_pkg_cap)) {
            for (int i = 0; k_telemetry_packages[i] != NULL; i++) {
                const char *tpkg = k_telemetry_packages[i];
                if (!sx_adb_is_safe_pkg_name(tpkg) || sx_adb_should_skip_package(tpkg)) continue;
                if (!pkg_list_contains(all_pkgs, tpkg)) continue;
                char cmd[320];
                snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_IN_BACKGROUND allow", tpkg);
                bool op1 = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
                snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_ANY_IN_BACKGROUND allow", tpkg);
                bool op2 = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
                if (op1 || op2) {
                    telemetry_restored++;
                }
            }
        }
        free(all_pkgs);
    }

    /* Restore background Wi-Fi/BLE scans and error-report settings */
    run_adb_shell_capture(adb_bin, serial, "settings put global wifi_scan_always_enabled 1", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings put global ble_scan_always_enabled 1", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings put global send_action_app_error 1", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings put secure send_action_app_error 1", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings put global upload_log_pref 1", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings put global network_recommendations_enabled 1", tmp, sizeof(tmp));

    bool a1 = run_adb_shell_capture(adb_bin, serial, "settings put global window_animation_scale 1.0", tmp, sizeof(tmp));
    bool a2 = run_adb_shell_capture(adb_bin, serial, "settings put global transition_animation_scale 1.0", tmp, sizeof(tmp));
    bool a3 = run_adb_shell_capture(adb_bin, serial, "settings put global animator_duration_scale 1.0", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "cmd power set-fixed-performance-mode-enabled false", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings delete system peak_refresh_rate", tmp, sizeof(tmp));

    out->ram_after_mb = read_mem_available_mb(adb_bin, serial);
    out->ok = (a1 || a2 || a3 || out->ram_after_mb >= 0);
    char msg[220];
    snprintf(msg, sizeof(msg),
             "Animaciones (1.0x), energia, refresco, escaneos y telemetria (%d servicios) restaurados.",
             telemetry_restored);
    append_note(out->notes, sizeof(out->notes), msg);
    return out->ok;
}

static bool extract_pkg_from_activity_line(const char *line, char *out_pkg, size_t out_size) {
    if (!line || !out_pkg || out_size == 0) return false;
    const char *slash = strchr(line, '/');
    if (!slash || slash == line) return false;
    /* Walk backward from '/' to find the start of package name */
    const char *start = slash;
    while (start > line) {
        unsigned char c = (unsigned char)start[-1];
        if (isalnum(c) || c == '.' || c == '_') {
            start--;
        } else {
            break;
        }
    }
    size_t len = (size_t)(slash - start);
    if (len < 3 || len >= out_size) return false;
    memcpy(out_pkg, start, len);
    out_pkg[len] = '\0';
    return sx_adb_is_safe_pkg_name(out_pkg);
}

static void detect_foreground_pkg(const char *adb_bin, const char *serial,
                                  char *out_pkg, size_t out_size) {
    if (out_pkg && out_size > 0) out_pkg[0] = '\0';
    if (!adb_bin || !serial || !out_pkg || out_size == 0) return;

    char buf[16384];
    if (!run_adb_shell_capture(
            adb_bin, serial,
            "dumpsys activity activities | grep -E 'topResumedActivity|mResumedActivity|ResumedActivity:' | head -n 4",
            buf, sizeof(buf))) {
        return;
    }
    char *saveptr = NULL;
    char *line = strtok_r(buf, "\r\n", &saveptr);
    while (line) {
        if (extract_pkg_from_activity_line(line, out_pkg, out_size)) {
            return;
        }
        line = strtok_r(NULL, "\r\n", &saveptr);
    }
}

static bool ps_output_contains_pkg(const char *ps_out, const char *pkg) {
    if (!ps_out || !pkg || !pkg[0]) return false;
    size_t plen = strlen(pkg);
    const char *p = ps_out;
    while (*p) {
        const char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') eol++;
        const char *s = p;
        while (s < eol && isspace((unsigned char)*s)) s++;
        const char *e = eol;
        while (e > s && isspace((unsigned char)e[-1])) e--;
        size_t len = (size_t)(e - s);
        /* Match exact process name or sub-process prefix like pkg:service */
        if (len == plen && memcmp(s, pkg, plen) == 0) {
            return true;
        }
        if (len > plen && memcmp(s, pkg, plen) == 0 && s[plen] == ':') {
            return true;
        }
        p = eol;
        while (*p == '\n' || *p == '\r') p++;
    }
    return false;
}

static int enforce_setting_zero_if_drifted(const char *adb_bin, const char *serial,
                                           const char *ns, const char *key) {
    char cmd[256];
    char val[128];
    snprintf(cmd, sizeof(cmd), "settings get %s %s", ns, key);
    if (!run_adb_shell_capture(adb_bin, serial, cmd, val, sizeof(val))) {
        return 0;
    }
    /* Trim whitespace */
    char *s = val;
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';

    if (strcmp(s, "0") == 0 || strcmp(s, "null") == 0 || s[0] == '\0') {
        return 0;
    }
    char tmp[256];
    snprintf(cmd, sizeof(cmd), "settings put %s %s 0", ns, key);
    return run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp)) ? 1 : 0;
}

bool sx_adb_diablo_fetch_packages(const char *adb_bin, const char *serial,
                                  char *third_party_buf, size_t third_cap,
                                  char *all_buf, size_t all_cap) {
    if (third_party_buf && third_cap > 0) third_party_buf[0] = '\0';
    if (all_buf && all_cap > 0) all_buf[0] = '\0';
    if (!adb_bin || !adb_bin[0] || !serial || !serial[0]) return false;

    bool ok3 = false, oka = false;
    if (third_party_buf && third_cap > 1) {
        ok3 = run_adb_shell_capture(adb_bin, serial, "pm list packages -3", third_party_buf, third_cap);
    }
    if (all_buf && all_cap > 1) {
        oka = run_adb_shell_capture(adb_bin, serial, "pm list packages", all_buf, all_cap);
    }
    return ok3 || oka;
}

bool sx_adb_diablo_watchdog_cycle(const char *adb_bin, const char *serial,
                                  const char *third_party_pkgs,
                                  const char *all_pkgs,
                                  AdbDiabloWatchStats *stats) {
    if (!adb_bin || !adb_bin[0] || !serial || !serial[0] || !stats) return false;

    char ps_buf[65536];
    if (!run_adb_shell_capture(adb_bin, serial, "ps -A -o NAME", ps_buf, sizeof(ps_buf)) ||
        ps_buf[0] == '\0') {
        if (!run_adb_shell_capture(adb_bin, serial, "ps -o NAME", ps_buf, sizeof(ps_buf))) {
            return false;
        }
    }

    detect_foreground_pkg(adb_bin, serial, stats->foreground_pkg, sizeof(stats->foreground_pkg));

    char tmp[512];
    char last_kill[160] = {0};

    /* 1. Kill and restrict any respawned telemetry / analytics / ad service */
    for (int i = 0; k_telemetry_packages[i] != NULL; i++) {
        const char *tpkg = k_telemetry_packages[i];
        if (!sx_adb_is_safe_pkg_name(tpkg) || sx_adb_should_skip_package(tpkg)) continue;
        if (all_pkgs && all_pkgs[0] && !pkg_list_contains(all_pkgs, tpkg)) continue;
        if (stats->foreground_pkg[0] && strcmp(stats->foreground_pkg, tpkg) == 0) continue;
        if (!ps_output_contains_pkg(ps_buf, tpkg)) continue;

        char cmd[320];
        snprintf(cmd, sizeof(cmd), "am force-stop %s", tpkg);
        bool stopped = run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
        snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_IN_BACKGROUND ignore", tpkg);
        run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
        snprintf(cmd, sizeof(cmd), "cmd appops set %s RUN_ANY_IN_BACKGROUND ignore", tpkg);
        run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp));
        if (stopped) {
            stats->telemetry_killed++;
            sx_safe_strcpy(last_kill, sizeof(last_kill), tpkg);
        }
    }

    /* 2. Kill any respawned non-protected 3rd-party background app (never kills foreground/CoDM) */
    if (third_party_pkgs && third_party_pkgs[0]) {
        const char *p = third_party_pkgs;
        while (*p) {
            const char *eol = p;
            while (*eol && *eol != '\n' && *eol != '\r') eol++;
            const char *line = p;
            size_t llen = (size_t)(eol - p);
            if (llen > 8 && strncmp(line, "package:", 8) == 0) {
                char pkg[192];
                size_t plen = llen - 8;
                if (plen < sizeof(pkg)) {
                    memcpy(pkg, line + 8, plen);
                    pkg[plen] = '\0';
                    if (sx_adb_is_safe_pkg_name(pkg) &&
                        !sx_adb_should_skip_package(pkg) &&
                        !(stats->foreground_pkg[0] && strcmp(stats->foreground_pkg, pkg) == 0) &&
                        ps_output_contains_pkg(ps_buf, pkg)) {
                        char cmd[256];
                        snprintf(cmd, sizeof(cmd), "am force-stop %s", pkg);
                        if (run_adb_shell_capture(adb_bin, serial, cmd, tmp, sizeof(tmp))) {
                            stats->apps_killed++;
                            sx_safe_strcpy(last_kill, sizeof(last_kill), pkg);
                        }
                    }
                }
            }
            p = eol;
            while (*p == '\n' || *p == '\r') p++;
        }
    }

    /* 3. Re-enforce telemetry/scan settings ONLY if drifted back to non-zero (keeps mobile data untouched) */
    int enforced = 0;
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "global", "wifi_scan_always_enabled");
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "global", "ble_scan_always_enabled");
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "global", "send_action_app_error");
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "secure", "send_action_app_error");
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "global", "upload_log_pref");
    enforced += enforce_setting_zero_if_drifted(adb_bin, serial, "global", "network_recommendations_enabled");
    stats->settings_enforced += enforced;

    if (last_kill[0]) {
        sx_safe_strcpy(stats->last_killed, sizeof(stats->last_killed), last_kill);
    }
    stats->ram_avail_mb = read_mem_available_mb(adb_bin, serial);
    stats->cycles++;
    return true;
}
