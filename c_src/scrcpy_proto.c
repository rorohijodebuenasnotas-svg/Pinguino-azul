#define _POSIX_C_SOURCE 200809L
#include "scrcpy_proto.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xff);
    p[1] = (uint8_t)(v & 0xff);
}

static void write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xff);
    p[1] = (uint8_t)((v >> 16) & 0xff);
    p[2] = (uint8_t)((v >> 8) & 0xff);
    p[3] = (uint8_t)(v & 0xff);
}

static void write_be64(uint8_t *p, uint64_t v) {
    write_be32(p, (uint32_t)(v >> 32));
    write_be32(p + 4, (uint32_t)(v & 0xffffffffu));
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4);
}

size_t sx_serialize_touch_event(uint8_t *buf, size_t buf_size,
                                uint8_t action, uint64_t pointer_id,
                                int32_t x, int32_t y,
                                uint16_t screen_w, uint16_t screen_h,
                                uint16_t pressure,
                                uint32_t action_button, uint32_t buttons) {
    if (!buf || buf_size < 32) return 0;
    buf[0] = SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT;
    buf[1] = action;
    write_be64(buf + 2, pointer_id);
    write_be32(buf + 10, (uint32_t)x);
    write_be32(buf + 14, (uint32_t)y);
    write_be16(buf + 18, screen_w);
    write_be16(buf + 20, screen_h);
    write_be16(buf + 22, pressure);
    write_be32(buf + 24, action_button);
    write_be32(buf + 28, buttons);
    return 32;
}

size_t sx_serialize_keycode_event(uint8_t *buf, size_t buf_size,
                                  uint8_t action, int32_t keycode,
                                  uint32_t repeat, uint32_t metastate) {
    if (!buf || buf_size < 14) return 0;
    buf[0] = SC_CONTROL_MSG_TYPE_INJECT_KEYCODE;
    buf[1] = action;
    write_be32(buf + 2, (uint32_t)keycode);
    write_be32(buf + 6, repeat);
    write_be32(buf + 10, metastate);
    return 14;
}

static bool send_all(int fd, const uint8_t *data, size_t len) {
    if (fd < 0) return false;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static bool recv_exact(int fd, uint8_t *data, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, data + got, len - got, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        got += (size_t)n;
    }
    return true;
}

bool sx_scrcpy_has_control(const ScrcpySession *sess) {
    if (!sess) return false;
    if (sess->control_mode == 2) {
        return sess->adb_pipe.active || (sess->adb_bin[0] && sess->serial[0]);
    }
    if (sess->control_mode == 1) {
        return sess->control_fd >= 0;
    }
    /* auto mode: scrcpy socket preferred, ADB persistent pipe fallback */
    return (sess->control_fd >= 0) || sess->adb_pipe.active ||
           (sess->adb_bin[0] && sess->serial[0]);
}

static bool ensure_adb_pipe(ScrcpySession *sess) {
    if (!sess) return false;
    if (sess->adb_pipe.active && sess->adb_pipe.write_fd >= 0) return true;
    if (sess->adb_bin[0] && sess->serial[0]) {
        return sx_adb_pipe_start(&sess->adb_pipe, sess->adb_bin, sess->serial);
    }
    return false;
}

void sx_scrcpy_drain_control_in(ScrcpySession *sess) {
    if (!sess || sess->control_fd < 0) return;
    uint8_t sink[512];
    for (int i = 0; i < 4; i++) {
        ssize_t n = recv(sess->control_fd, sink, sizeof(sink), MSG_DONTWAIT);
        if (n <= 0) break;
    }
}

void sx_scrcpy_drain_server_logs(ScrcpySession *sess) {
    if (!sess || sess->server_log_fd < 0) return;
    char buf[1024];
    ssize_t n;
    while ((n = read(sess->server_log_fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        fprintf(stderr, "[scrcpy-server] %s", buf);
        if (!sess->scrcpy_inject_denied &&
            (strstr(buf, "INJECT_EVENTS") != NULL ||
             strstr(buf, "Security settings") != NULL ||
             strstr(buf, "SecurityException") != NULL ||
             strstr(buf, "Injecting input") != NULL ||
             strstr(buf, "Could not inject") != NULL ||
             strstr(buf, "permission denied") != NULL)) {
            sess->scrcpy_inject_denied = true;
            fprintf(stderr,
                    "[AVISO Xiaomi/HyperOS] El celular RECHAZO el toque via scrcpy (falta permiso INJECT_EVENTS).\n"
                    "[AVISO] En Xiaomi hay DOS opciones: 'Depuracion USB' Y 'Depuracion USB (Ajustes de seguridad)' (requiere cuenta Mi + SIM al activarla).\n"
                    "[Control] Intentando respaldo automatico via ADB persistente...\n");
        }
        fflush(stderr);
    }
}

bool sx_scrcpy_query_display_dims(const ScrcpySession *sess, int *out_w, int *out_h) {
    if (!sess || !sess->adb_bin[0] || !sess->serial[0] || !out_w || !out_h) return false;
    char cmd[SX_MAX_PATH * 2];
    snprintf(cmd, sizeof(cmd), "\"%s\" -s \"%s\" shell dumpsys window displays 2>/dev/null",
             sess->adb_bin, sess->serial);
    FILE *fp = popen(cmd, "r");
    if (!fp) return false;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    pclose(fp);

    /* Prefer cur=WxH (actual oriented logical display), fallback to app=WxH */
    const char *p = strstr(buf, "cur=");
    if (!p) p = strstr(buf, "app=");
    if (!p) return false;
    int w = 0, h = 0;
    if (sscanf(p + 4, "%dx%d", &w, &h) == 2 && w >= 100 && h >= 100 && w <= 8192 && h <= 8192) {
        *out_w = w & ~1;
        *out_h = h & ~1;
        return true;
    }
    return false;
}

bool sx_scrcpy_test_adb_touch(const char *adb_bin, const char *serial, char *out_msg, size_t msg_size) {
    if (!out_msg || msg_size == 0) return false;
    out_msg[0] = '\0';
    if (!adb_bin || !adb_bin[0] || !serial || !serial[0]) {
        snprintf(out_msg, msg_size, "Falta adb o serial del dispositivo.");
        return false;
    }
    char cmd[SX_MAX_PATH * 2];
    snprintf(cmd, sizeof(cmd), "\"%s\" -s \"%s\" shell input tap 10 10 2>&1", adb_bin, serial);
    FILE *fp = popen(cmd, "r");
    if (!fp) {
        snprintf(out_msg, msg_size, "No se pudo ejecutar adb.");
        return false;
    }
    char buf[1024] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    int rc = pclose(fp);
    if (rc == 0 && strstr(buf, "INJECT_EVENTS") == NULL && strstr(buf, "SecurityException") == NULL) {
        snprintf(out_msg, msg_size, "OK: El celular acepto el toque por ADB (input tap 10 10).");
        return true;
    }
    if (strstr(buf, "INJECT_EVENTS") != NULL || strstr(buf, "SecurityException") != NULL) {
        snprintf(out_msg, msg_size,
                 "BLOQUEADO POR XIAOMI/ANDROID: falta 'Depuracion USB (Ajustes de seguridad)' (INJECT_EVENTS).");
    } else {
        snprintf(out_msg, msg_size, "Error ADB (rc=%d): %s", rc, buf[0] ? buf : "sin salida");
    }
    return false;
}

bool sx_scrcpy_send_touch(ScrcpySession *sess, uint8_t action, uint64_t pointer_id,
                          int32_t x, int32_t y, uint16_t pressure) {
    if (!sess) return false;

    int32_t max_x = (sess->screen_w > 0) ? ((int32_t)sess->screen_w - 1) : 1079;
    int32_t max_y = (sess->screen_h > 0) ? ((int32_t)sess->screen_h - 1) : 2399;
    if (x < 0) x = 0; else if (x > max_x) x = max_x;
    if (y < 0) y = 0; else if (y > max_y) y = max_y;

    if (sess->screen_w != sess->last_touch_w || sess->screen_h != sess->last_touch_h) {
        sess->last_touch_w = sess->screen_w;
        sess->last_touch_h = sess->screen_h;
        sess->rot_touch_logs = 0;
    }

    bool try_scrcpy = (sess->control_mode != 2) && (sess->control_fd >= 0) && !sess->scrcpy_inject_denied;
    if (try_scrcpy) {
        uint8_t pkt[32];
        size_t len = sx_serialize_touch_event(pkt, sizeof(pkt), action, pointer_id,
                                              x, y, sess->screen_w, sess->screen_h,
                                              pressure, 0, 0);
        if (len == 32 && send_all(sess->control_fd, pkt, len)) {
            sess->touch_sent_count++;
            if (sess->touch_sent_count <= 3 || (action != AMOTION_EVENT_ACTION_MOVE && sess->rot_touch_logs < 4)) {
                sess->rot_touch_logs++;
                const char *aname = (action == AMOTION_EVENT_ACTION_DOWN) ? "DOWN"
                                  : (action == AMOTION_EVENT_ACTION_UP) ? "UP" : "MOVE";
                printf("[Touch] scrcpy %s ptr=%llu (%dx%d -> %d,%d)\n",
                       aname, (unsigned long long)pointer_id,
                       (int)sess->screen_w, (int)sess->screen_h, (int)x, (int)y);
                fflush(stdout);
            }
            return true;
        }
        sx_scrcpy_drain_control_in(sess);
        sx_scrcpy_drain_server_logs(sess);
        fprintf(stderr, "[Touch error] Socket de control scrcpy fallo (%s).\n", strerror(errno));
        fflush(stderr);
        if (sess->control_mode == 1) return false;
    }
    if (sess->control_mode == 2 || sess->control_mode == 0) {
        if (ensure_adb_pipe(sess)) {
            if (!sess->adb_inject_warned) {
                sess->adb_inject_warned = true;
                printf("[Touch] Enviando toques via ADB persistente (%dx%d -> %d,%d) [NOTA: ADB no soporta multi-touch/hold simultaneo].\n",
                       (int)sess->screen_w, (int)sess->screen_h, (int)x, (int)y);
                fflush(stdout);
            }
            return sx_adb_pipe_dispatch_touch(&sess->adb_pipe, action, pointer_id, x, y);
        }
    }
    return false;
}

bool sx_scrcpy_send_keycode(ScrcpySession *sess, uint8_t action, int32_t keycode) {
    if (!sess) return false;

    bool try_scrcpy = (sess->control_mode != 2) && (sess->control_fd >= 0) && !sess->scrcpy_inject_denied;
    if (try_scrcpy) {
        uint8_t pkt[14];
        size_t len = sx_serialize_keycode_event(pkt, sizeof(pkt), action, keycode, 0, 0);
        if (len == 14 && send_all(sess->control_fd, pkt, len)) {
            return true;
        }
        sx_scrcpy_drain_control_in(sess);
        sx_scrcpy_drain_server_logs(sess);
        if (sess->control_mode == 1) return false;
    }
    if ((sess->control_mode == 2 || sess->control_mode == 0) && action == AKEY_EVENT_ACTION_DOWN) {
        if (ensure_adb_pipe(sess)) {
            return sx_adb_pipe_keyevent(&sess->adb_pipe, keycode);
        }
    }
    return false;
}

bool sx_scrcpy_set_screen_power_mode(ScrcpySession *sess, uint8_t mode) {
    if (!sess || sess->control_fd < 0) return false;
    uint8_t pkt[2] = {SC_CONTROL_MSG_TYPE_SET_SCREEN_POWER_MODE, mode};
    return send_all(sess->control_fd, pkt, sizeof(pkt));
}

int sx_scrcpy_read_video_packet(ScrcpySession *sess, uint8_t *buf, size_t buf_cap,
                                uint64_t *out_pts_flags) {
    if (!sess || sess->video_fd < 0 || !buf) return -1;
    uint8_t meta[12];
    if (!recv_exact(sess->video_fd, meta, 12)) return -1;
    if (out_pts_flags) *out_pts_flags = read_be64(meta);
    uint32_t pkt_size = read_be32(meta + 8);
    if (pkt_size == 0 || pkt_size > buf_cap) return -1;
    if (!recv_exact(sess->video_fd, buf, pkt_size)) return -1;
    return (int)pkt_size;
}

static int run_adb_cmd_logged(const char *adb_bin, const char *serial, const char *args, bool log_err) {
    char cmd[SX_MAX_PATH * 2];
    if (serial && serial[0]) {
        snprintf(cmd, sizeof(cmd), "\"%s\" -s \"%s\" %s 2>&1", adb_bin, serial, args);
    } else {
        snprintf(cmd, sizeof(cmd), "\"%s\" %s 2>&1", adb_bin, args);
    }
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    char out[1024] = {0};
    size_t n = fread(out, 1, sizeof(out) - 1, fp);
    out[n] = '\0';
    int rc = pclose(fp);
    if (rc != 0 && log_err) {
        fprintf(stderr, "[adb error] (%s): %s\n", args, out);
    }
    return rc;
}

static int connect_video_wait_dummy(int port, ScrcpySession *sess) {
    for (int attempt = 0; attempt < 60; attempt++) {
        sx_scrcpy_drain_server_logs(sess);
        if (sess->server_pid > 0) {
            int st = 0;
            pid_t exited = waitpid(sess->server_pid, &st, WNOHANG);
            if (exited == sess->server_pid) {
                sx_scrcpy_drain_server_logs(sess);
                fprintf(stderr, "[scrcpy-server] Proceso termino prematuramente (status=%d).\n", st);
                sess->server_pid = -1;
                return -1;
            }
        }

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            uint8_t dummy = 0;
            ssize_t n = recv(fd, &dummy, 1, 0);
            if (n == 1) {
                return fd;
            }
            /* adb forward closes immediately with EOF (n==0) until Android scrcpy-server binds */
        }
        close(fd);
        struct timespec ts = {0, 100 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    sx_scrcpy_drain_server_logs(sess);
    return -1;
}

static int connect_local_port_with_server(int port, ScrcpySession *sess) {
    for (int attempt = 0; attempt < 35; attempt++) {
        sx_scrcpy_drain_server_logs(sess);
        if (sess->server_pid > 0) {
            int st = 0;
            pid_t exited = waitpid(sess->server_pid, &st, WNOHANG);
            if (exited == sess->server_pid) {
                sx_scrcpy_drain_server_logs(sess);
                fprintf(stderr, "[scrcpy-server] Proceso termino prematuramente (status=%d).\n", st);
                sess->server_pid = -1;
                return -1;
            }
        }

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            return fd;
        }
        close(fd);
        struct timespec ts = {0, 100 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
    sx_scrcpy_drain_server_logs(sess);
    return -1;
}

static void configure_low_latency_socket(int fd, bool is_control) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef IPTOS_LOWDELAY
    int tos = IPTOS_LOWDELAY;
    setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
#endif
    if (is_control) {
        int snd = 65536;
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &snd, sizeof(snd));
    } else {
        int rcv = 2 * 1024 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
    }
}

static bool start_native_attempt(ScrcpySession *sess, const PathProbeResult *probe,
                                 const LauncherConfig *cfg, bool use_low_latency_opts) {
    memset(sess, 0, sizeof(*sess));
    sess->video_fd = -1;
    sess->control_fd = -1;
    sess->server_log_fd = -1;
    sess->server_pid = -1;
    sess->scrcpy_pid = -1;
    sess->control_mode = cfg ? cfg->control_mode : 0;
    sx_adb_pipe_init(&sess->adb_pipe);

    sx_safe_strcpy(sess->adb_bin, sizeof(sess->adb_bin), probe->adb_bin_path);
    sx_safe_strcpy(sess->serial, sizeof(sess->serial), cfg->device_serial);
    sess->scid = (uint32_t)(time(NULL) & 0x7fffffff) ^ (use_low_latency_opts ? 0u : 0x1234u);
    sess->local_port = 27183 + (int)(sess->scid % 400);

    /* 1. Push scrcpy-server (only on first attempt) */
    if (use_low_latency_opts) {
        char push_args[SX_MAX_PATH + 64];
        snprintf(push_args, sizeof(push_args), "push \"%s\" /data/local/tmp/scrcpy-server.jar",
                 probe->scrcpy_server_path);
        if (run_adb_cmd_logged(sess->adb_bin, sess->serial, push_args, true) != 0) {
            return false;
        }
    }

    /* 2. Forward local TCP port to scrcpy abstract socket */
    char rm_args[64];
    snprintf(rm_args, sizeof(rm_args), "forward --remove tcp:%d", sess->local_port);
    run_adb_cmd_logged(sess->adb_bin, sess->serial, rm_args, false);

    char fwd_args[128];
    snprintf(fwd_args, sizeof(fwd_args), "forward tcp:%d localabstract:scrcpy_%08x",
             sess->local_port, sess->scid);
    if (run_adb_cmd_logged(sess->adb_bin, sess->serial, fwd_args, true) != 0) {
        return false;
    }

    /* 3. Launch scrcpy-server with safe low-latency AOSP MediaCodec tuning */
    const char *ver = probe->scrcpy_version[0] ? probe->scrcpy_version : "3.3.3";
    const char *codec = cfg->video_codec[0] ? cfg->video_codec : "h264";
    const char *codec_opts = use_low_latency_opts
        ? " video_codec_options=priority:int=0,i-frame-interval:int=5"
        : "";
    sess->used_codec_opts = use_low_latency_opts;
    char server_cmd[768];
    snprintf(server_cmd, sizeof(server_cmd),
             "CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server %s "
             "scid=%08x log_level=info video=true audio=false control=true "
             "tunnel_forward=true max_size=%d max_fps=%d video_bit_rate=%d video_codec=%s%s%s",
             ver,
             sess->scid,
             cfg->max_size > 0 ? cfg->max_size : 1920,
             cfg->max_fps > 0 ? cfg->max_fps : 60,
             (cfg->bit_rate_mbps > 0 ? cfg->bit_rate_mbps : 16) * 1000000,
             codec,
             codec_opts,
             cfg->stay_awake ? " stay_awake=true" : "");

    int log_pipe[2] = {-1, -1};
    if (pipe(log_pipe) != 0) {
        log_pipe[0] = log_pipe[1] = -1;
    }

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        if (log_pipe[1] >= 0) {
            dup2(log_pipe[1], STDOUT_FILENO);
            dup2(log_pipe[1], STDERR_FILENO);
            close(log_pipe[0]);
            close(log_pipe[1]);
        }
        execl(sess->adb_bin, sess->adb_bin, "-s", sess->serial, "shell", server_cmd, (char *)NULL);
        _exit(127);
    }
    sess->server_pid = pid;
    if (log_pipe[0] >= 0) {
        close(log_pipe[1]);
        int flags = fcntl(log_pipe[0], F_GETFL, 0);
        fcntl(log_pipe[0], F_SETFL, flags | O_NONBLOCK);
        sess->server_log_fd = log_pipe[0];
    }

    /* 4. Retry connecting video socket until Android scrcpy-server binds and sends dummy 0x00 byte */
    sess->video_fd = connect_video_wait_dummy(sess->local_port, sess);
    if (sess->video_fd < 0) {
        fprintf(stderr, "[scrcpy] Timeout/error esperando handshake dummy de video (codec=%s, opts=%s, version=%s).\n",
                codec, use_low_latency_opts ? "low-latency" : "default", ver);
        sx_scrcpy_stop_session(sess);
        return false;
    }

    sess->control_fd = connect_local_port_with_server(sess->local_port, sess);
    if (sess->control_fd < 0) {
        fprintf(stderr, "[scrcpy] No se pudo conectar socket de control.\n");
        sx_scrcpy_stop_session(sess);
        return false;
    }
    configure_low_latency_socket(sess->video_fd, false);
    configure_low_latency_socket(sess->control_fd, true);

    /* 5. Read 64B device name + 4B codec + 4B width + 4B height */
    uint8_t hdr[76];
    if (!recv_exact(sess->video_fd, hdr, sizeof(hdr))) {
        sx_scrcpy_drain_server_logs(sess);
        fprintf(stderr, "[scrcpy] Error leyendo metadata de dispositivo/resolucion.\n");
        sx_scrcpy_stop_session(sess);
        return false;
    }

    memcpy(sess->device_name, hdr, 64);
    sess->device_name[64] = '\0';
    sess->codec_id = read_be32(hdr + 64);
    sess->screen_w = (uint16_t)read_be32(hdr + 68);
    sess->screen_h = (uint16_t)read_be32(hdr + 72);
    if (sess->screen_w == 0) sess->screen_w = 1080;
    if (sess->screen_h == 0) sess->screen_h = 2400;
    sess->active = true;
    printf("[scrcpy] Conectado codec=%s (%dx%d) | baja latencia=%s\n",
           codec, (int)sess->screen_w, (int)sess->screen_h,
           use_low_latency_opts ? "ACTIVA (priority=0,i-frame=1)" : "estandar");
    fflush(stdout);
    if (sess->control_mode == 2) {
        if (sx_adb_pipe_start(&sess->adb_pipe, sess->adb_bin, sess->serial)) {
            printf("[Control] Modo ADB persistente activo para %s.\n", sess->serial);
        } else {
            fprintf(stderr, "[Control] No se pudo iniciar pipe ADB persistente.\n");
        }
        fflush(stdout);
    }
    sx_scrcpy_drain_server_logs(sess);
    return true;
}

bool sx_scrcpy_start_native_session_ex(ScrcpySession *sess, const PathProbeResult *probe,
                                       const LauncherConfig *cfg, bool allow_codec_opts) {
    if (!probe || !probe->has_scrcpy_server || !probe->adb_bin_path[0] || !cfg->device_serial[0]) {
        fprintf(stderr, "[scrcpy] Faltan scrcpy-server, adb o serial del dispositivo.\n");
        return false;
    }
    if (allow_codec_opts) {
        if (start_native_attempt(sess, probe, cfg, true)) {
            return true;
        }
        fprintf(stderr, "[scrcpy] Reintentando sin video_codec_options por compatibilidad del encoder...\n");
        fflush(stderr);
    }
    return start_native_attempt(sess, probe, cfg, false);
}

bool sx_scrcpy_start_native_session(ScrcpySession *sess, const PathProbeResult *probe,
                                    const LauncherConfig *cfg) {
    return sx_scrcpy_start_native_session_ex(sess, probe, cfg, true);
}

bool sx_scrcpy_launch_binary(ScrcpySession *sess, const PathProbeResult *probe,
                             const LauncherConfig *cfg) {
    memset(sess, 0, sizeof(*sess));
    sess->video_fd = -1;
    sess->control_fd = -1;
    sess->server_log_fd = -1;
    sess->server_pid = -1;
    sess->scrcpy_pid = -1;
    sess->control_mode = cfg ? cfg->control_mode : 0;
    sx_adb_pipe_init(&sess->adb_pipe);

    if (!probe || !probe->has_scrcpy_bin || !cfg->device_serial[0]) return false;

    sx_safe_strcpy(sess->adb_bin, sizeof(sess->adb_bin), probe->adb_bin_path);
    sx_safe_strcpy(sess->serial, sizeof(sess->serial), cfg->device_serial);

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        char max_size_arg[32];
        char max_fps_arg[32];
        char bitrate_arg[32];
        char codec_arg[32];

        snprintf(max_size_arg, sizeof(max_size_arg), "%d", cfg->max_size > 0 ? cfg->max_size : 1920);
        snprintf(max_fps_arg, sizeof(max_fps_arg), "%d", cfg->max_fps > 0 ? cfg->max_fps : 60);
        snprintf(bitrate_arg, sizeof(bitrate_arg), "%dM", cfg->bit_rate_mbps > 0 ? cfg->bit_rate_mbps : 16);
        snprintf(codec_arg, sizeof(codec_arg), "%s", cfg->video_codec[0] ? cfg->video_codec : "h264");

        const char *argv[32];
        int argc = 0;
        argv[argc++] = probe->scrcpy_bin_path;
        argv[argc++] = "-s";
        argv[argc++] = cfg->device_serial;
        argv[argc++] = "--max-size";
        argv[argc++] = max_size_arg;
        argv[argc++] = "--max-fps";
        argv[argc++] = max_fps_arg;
        argv[argc++] = "--video-bit-rate";
        argv[argc++] = bitrate_arg;
        argv[argc++] = "--video-codec";
        argv[argc++] = codec_arg;
        argv[argc++] = "--window-title";
        argv[argc++] = "scrcpy [XeSS Launcher]";
        if (cfg->no_audio) argv[argc++] = "--no-audio";
        if (cfg->turn_screen_off) argv[argc++] = "--turn-screen-off";
        if (cfg->stay_awake) argv[argc++] = "--stay-awake";
        argv[argc] = NULL;

        execv(probe->scrcpy_bin_path, (char *const *)argv);
        _exit(127);
    }

    sess->scrcpy_pid = pid;
    sess->screen_w = 1080;
    sess->screen_h = 2400;
    sess->active = true;
    return true;
}

void sx_scrcpy_stop_session(ScrcpySession *sess) {
    if (!sess) return;
    sx_adb_pipe_stop(&sess->adb_pipe);
    if (sess->video_fd >= 0) {
        close(sess->video_fd);
        sess->video_fd = -1;
    }
    if (sess->control_fd >= 0) {
        close(sess->control_fd);
        sess->control_fd = -1;
    }
    if (sess->server_log_fd >= 0) {
        close(sess->server_log_fd);
        sess->server_log_fd = -1;
    }
    if (sess->server_pid > 0) {
        kill(sess->server_pid, SIGTERM);
        waitpid(sess->server_pid, NULL, 0);
        sess->server_pid = -1;
    }
    if (sess->scrcpy_pid > 0) {
        kill(sess->scrcpy_pid, SIGTERM);
        waitpid(sess->scrcpy_pid, NULL, 0);
        sess->scrcpy_pid = -1;
    }
    if (sess->adb_bin[0] && sess->local_port > 0) {
        char rm_cmd[128];
        snprintf(rm_cmd, sizeof(rm_cmd), "forward --remove tcp:%d", sess->local_port);
        run_adb_cmd_logged(sess->adb_bin, sess->serial, rm_cmd, false);
    }
    sess->active = false;
}
