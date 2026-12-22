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
        char msg[128];
        snprintf(msg, sizeof(msg), "Modo Diablo activo (%+ld MB RAM libre, CoDM protegido)", delta);
        append_note(out->notes, sizeof(out->notes), msg);
    } else {
        append_note(out->notes, sizeof(out->notes), "Modo Diablo aplicado (CoDM protegido).");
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
    bool a1 = run_adb_shell_capture(adb_bin, serial, "settings put global window_animation_scale 1.0", tmp, sizeof(tmp));
    bool a2 = run_adb_shell_capture(adb_bin, serial, "settings put global transition_animation_scale 1.0", tmp, sizeof(tmp));
    bool a3 = run_adb_shell_capture(adb_bin, serial, "settings put global animator_duration_scale 1.0", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "cmd power set-fixed-performance-mode-enabled false", tmp, sizeof(tmp));
    run_adb_shell_capture(adb_bin, serial, "settings delete system peak_refresh_rate", tmp, sizeof(tmp));

    out->ram_after_mb = read_mem_available_mb(adb_bin, serial);
    out->ok = (a1 || a2 || a3 || out->ram_after_mb >= 0);
    append_note(out->notes, sizeof(out->notes),
                "Animaciones (1.0x), energia y tasa de refresco restauradas por defecto.");
    return out->ok;
}
