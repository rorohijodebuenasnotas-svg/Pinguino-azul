#ifndef SCRCPY_XESS_PROTO_H
#define SCRCPY_XESS_PROTO_H

#include "common.h"
#include "adb_boost.h"
#include <sys/types.h>

#define SC_CONTROL_MSG_TYPE_INJECT_KEYCODE 0
#define SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT 2
#define SC_CONTROL_MSG_TYPE_BACK_OR_SCREEN_ON 4
#define SC_CONTROL_MSG_TYPE_SET_SCREEN_POWER_MODE 10

#define AMOTION_EVENT_ACTION_DOWN 0
#define AMOTION_EVENT_ACTION_UP 1
#define AMOTION_EVENT_ACTION_MOVE 2

#define AKEY_EVENT_ACTION_DOWN 0
#define AKEY_EVENT_ACTION_UP 1

typedef struct {
    int video_fd;
    int control_fd;
    int server_log_fd;
    pid_t server_pid;
    pid_t scrcpy_pid;
    uint16_t screen_w;
    uint16_t screen_h;
    char device_name[65];
    uint32_t codec_id;
    uint32_t scid;
    int local_port;
    bool active;
    bool used_codec_opts;
    bool scrcpy_inject_denied;
    bool adb_inject_warned;
    uint32_t touch_sent_count;
    uint16_t last_touch_w;
    uint16_t last_touch_h;
    uint32_t rot_touch_logs;
    int control_mode; /* 0 = auto (scrcpy + ADB fallback), 1 = scrcpy, 2 = adb */
    AdbInputPipe adb_pipe;
    char adb_bin[SX_MAX_PATH];
    char serial[128];
} ScrcpySession;

size_t sx_serialize_touch_event(uint8_t *buf, size_t buf_size,
                                uint8_t action, uint64_t pointer_id,
                                int32_t x, int32_t y,
                                uint16_t screen_w, uint16_t screen_h,
                                uint16_t pressure,
                                uint32_t action_button, uint32_t buttons);

size_t sx_serialize_keycode_event(uint8_t *buf, size_t buf_size,
                                  uint8_t action, int32_t keycode,
                                  uint32_t repeat, uint32_t metastate);

bool sx_scrcpy_has_control(const ScrcpySession *sess);
void sx_scrcpy_drain_server_logs(ScrcpySession *sess);
void sx_scrcpy_drain_control_in(ScrcpySession *sess);
bool sx_scrcpy_test_adb_touch(const char *adb_bin, const char *serial, char *out_msg, size_t msg_size);
bool sx_scrcpy_query_display_dims(const ScrcpySession *sess, int *out_w, int *out_h);

bool sx_scrcpy_send_touch(ScrcpySession *sess, uint8_t action, uint64_t pointer_id,
                          int32_t x, int32_t y, uint16_t pressure);

bool sx_scrcpy_send_keycode(ScrcpySession *sess, uint8_t action, int32_t keycode);

bool sx_scrcpy_set_screen_power_mode(ScrcpySession *sess, uint8_t mode);

/* Reads one scrcpy frame packet (12B header + payload) from video_fd */
int sx_scrcpy_read_video_packet(ScrcpySession *sess, uint8_t *buf, size_t buf_cap,
                                uint64_t *out_pts_flags);

bool sx_scrcpy_start_native_session(ScrcpySession *sess, const PathProbeResult *probe,
                                    const LauncherConfig *cfg);

bool sx_scrcpy_start_native_session_ex(ScrcpySession *sess, const PathProbeResult *probe,
                                       const LauncherConfig *cfg, bool allow_codec_opts);

bool sx_scrcpy_launch_binary(ScrcpySession *sess, const PathProbeResult *probe,
                             const LauncherConfig *cfg);

void sx_scrcpy_stop_session(ScrcpySession *sess);

#endif
