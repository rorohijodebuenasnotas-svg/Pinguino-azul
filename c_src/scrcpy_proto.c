#define _POSIX_C_SOURCE 200809L
#include "scrcpy_proto.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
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

bool sx_scrcpy_send_touch(ScrcpySession *sess, uint8_t action, uint64_t pointer_id,
                          int32_t x, int32_t y, uint16_t pressure) {
    if (!sess || sess->control_fd < 0) return false;
    uint8_t pkt[32];
    size_t len = sx_serialize_touch_event(pkt, sizeof(pkt), action, pointer_id,
                                          x, y, sess->screen_w, sess->screen_h,
                                          pressure, 0, 0);
    return len == 32 && send_all(sess->control_fd, pkt, len);
}

bool sx_scrcpy_send_keycode(ScrcpySession *sess, uint8_t action, int32_t keycode) {
    if (!sess || sess->control_fd < 0) return false;
    uint8_t pkt[14];
    size_t len = sx_serialize_keycode_event(pkt, sizeof(pkt), action, keycode, 0, 0);
    return len == 14 && send_all(sess->control_fd, pkt, len);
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

static void drain_server_logs(int log_fd) {
    if (log_fd < 0) return;
    char buf[1024];
    ssize_t n;
    while ((n = read(log_fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        fprintf(stderr, "[scrcpy-server] %s", buf);
        if (strstr(buf, "INJECT_EVENTS") != NULL || strstr(buf, "Security settings") != NULL) {
            fprintf(stderr,
                    "[AVISO Xiaomi/MIUI] Activa \"Depuracion USB (Ajustes de seguridad)\" en Opciones de desarrollador del celular para permitir toques y keymapping.\n");
        }
    }
}

static int connect_video_wait_dummy(int port, ScrcpySession *sess) {
    for (int attempt = 0; attempt < 60; attempt++) {
        drain_server_logs(sess->server_log_fd);
        if (sess->server_pid > 0) {
            int st = 0;
            pid_t exited = waitpid(sess->server_pid, &st, WNOHANG);
            if (exited == sess->server_pid) {
                drain_server_logs(sess->server_log_fd);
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
    drain_server_logs(sess->server_log_fd);
    return -1;
}

static int connect_local_port_with_server(int port, ScrcpySession *sess) {
    for (int attempt = 0; attempt < 35; attempt++) {
        drain_server_logs(sess->server_log_fd);
        if (sess->server_pid > 0) {
            int st = 0;
            pid_t exited = waitpid(sess->server_pid, &st, WNOHANG);
            if (exited == sess->server_pid) {
                drain_server_logs(sess->server_log_fd);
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
    drain_server_logs(sess->server_log_fd);
    return -1;
}

bool sx_scrcpy_start_native_session(ScrcpySession *sess, const PathProbeResult *probe,
                                    const LauncherConfig *cfg) {
    memset(sess, 0, sizeof(*sess));
    sess->video_fd = -1;
    sess->control_fd = -1;
    sess->server_log_fd = -1;
    sess->server_pid = -1;
    sess->scrcpy_pid = -1;

    if (!probe || !probe->has_scrcpy_server || !probe->adb_bin_path[0] || !cfg->device_serial[0]) {
        fprintf(stderr, "[scrcpy] Faltan scrcpy-server, adb o serial del dispositivo.\n");
        return false;
    }

    sx_safe_strcpy(sess->adb_bin, sizeof(sess->adb_bin), probe->adb_bin_path);
    sx_safe_strcpy(sess->serial, sizeof(sess->serial), cfg->device_serial);
    sess->scid = (uint32_t)(time(NULL) & 0x7fffffff);
    sess->local_port = 27183 + (int)(sess->scid % 400);

    /* 1. Push scrcpy-server */
    char push_args[SX_MAX_PATH + 64];
    snprintf(push_args, sizeof(push_args), "push \"%s\" /data/local/tmp/scrcpy-server.jar",
             probe->scrcpy_server_path);
    if (run_adb_cmd_logged(sess->adb_bin, sess->serial, push_args, true) != 0) {
        return false;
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

    /* 3. Launch scrcpy-server via adb shell app_process (audio=false avoids 3rd socket deadlock) */
    const char *ver = probe->scrcpy_version[0] ? probe->scrcpy_version : "3.3.3";
    char server_cmd[640];
    snprintf(server_cmd, sizeof(server_cmd),
             "CLASSPATH=/data/local/tmp/scrcpy-server.jar app_process / com.genymobile.scrcpy.Server %s "
             "scid=%08x log_level=info video=true audio=false control=true "
             "tunnel_forward=true max_size=%d max_fps=%d video_bit_rate=%d video_codec=%s%s",
             ver,
             sess->scid,
             cfg->max_size > 0 ? cfg->max_size : 1920,
             cfg->max_fps > 0 ? cfg->max_fps : 60,
             (cfg->bit_rate_mbps > 0 ? cfg->bit_rate_mbps : 16) * 1000000,
             cfg->video_codec[0] ? cfg->video_codec : "h264",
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
        fprintf(stderr, "[scrcpy] Timeout/error esperando handshake dummy de video (version=%s, puerto=%d).\n",
                ver, sess->local_port);
        sx_scrcpy_stop_session(sess);
        return false;
    }

    sess->control_fd = connect_local_port_with_server(sess->local_port, sess);
    if (sess->control_fd < 0) {
        fprintf(stderr, "[scrcpy] No se pudo conectar socket de control.\n");
        sx_scrcpy_stop_session(sess);
        return false;
    }

    /* 5. Read 64B device name + 4B codec + 4B width + 4B height */
    uint8_t hdr[76];
    if (!recv_exact(sess->video_fd, hdr, sizeof(hdr))) {
        drain_server_logs(sess->server_log_fd);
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
    drain_server_logs(sess->server_log_fd);
    return true;
}

bool sx_scrcpy_launch_binary(ScrcpySession *sess, const PathProbeResult *probe,
                             const LauncherConfig *cfg) {
    memset(sess, 0, sizeof(*sess));
    sess->video_fd = -1;
    sess->control_fd = -1;
    sess->server_log_fd = -1;
    sess->server_pid = -1;
    sess->scrcpy_pid = -1;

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
