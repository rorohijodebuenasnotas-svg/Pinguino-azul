#define _POSIX_C_SOURCE 200809L
#include "common.h"
#include "adb_monitor.h"
#include "adb_boost.h"
#include "dg2_translator.h"
#include "dg2_spirv_shaders.h"
#include "dg2_vulkan_compute.h"
#include "keymapper.h"
#include "overlay_draw.h"
#include "scrcpy_proto.h"
#include "sps_parser.h"
#include "video_pipeline.h"
#include "xess_bridge.h"

#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_running = 1;

static void on_sigint(int sig) {
    (void)sig;
    g_running = 0;
}

static void print_probe_json(const PathProbeResult *r) {
    char esc_scrcpy[SX_MAX_PATH * 2];
    char esc_srv[SX_MAX_PATH * 2];
    char esc_adb[SX_MAX_PATH * 2];
    char esc_ver[128];
    char esc_xess_so[SX_MAX_PATH * 2];
    char esc_xess_fg_so[SX_MAX_PATH * 2];
    char esc_xess_msg[1024];
    char esc_vk_dev[256];
    char esc_kdrv[64];

    sx_json_escape(r->scrcpy_bin_path, esc_scrcpy, sizeof(esc_scrcpy));
    sx_json_escape(r->scrcpy_server_path, esc_srv, sizeof(esc_srv));
    sx_json_escape(r->adb_bin_path, esc_adb, sizeof(esc_adb));
    sx_json_escape(r->scrcpy_version, esc_ver, sizeof(esc_ver));
    sx_json_escape(r->xess_so_path, esc_xess_so, sizeof(esc_xess_so));
    sx_json_escape(r->xess_fg_so_path, esc_xess_fg_so, sizeof(esc_xess_fg_so));
    sx_json_escape(r->xess_status_msg, esc_xess_msg, sizeof(esc_xess_msg));
    sx_json_escape(r->dg2.vulkan_device_name, esc_vk_dev, sizeof(esc_vk_dev));
    sx_json_escape(r->dg2.kernel_driver, esc_kdrv, sizeof(esc_kdrv));

    printf("{\n"
           "  \"scrcpy_dir_valid\": %s,\n"
           "  \"has_scrcpy_bin\": %s,\n"
           "  \"has_scrcpy_server\": %s,\n"
           "  \"has_adb\": %s,\n"
           "  \"scrcpy_bin_path\": \"%s\",\n"
           "  \"scrcpy_server_path\": \"%s\",\n"
           "  \"adb_bin_path\": \"%s\",\n"
           "  \"scrcpy_version\": \"%s\",\n"
           "  \"xess_dir_valid\": %s,\n"
           "  \"has_xess_headers\": %s,\n"
           "  \"has_xess_fg_header\": %s,\n"
           "  \"has_xess_linux_so\": %s,\n"
           "  \"has_xess_fg_linux_so\": %s,\n"
           "  \"has_xess_windows_dll\": %s,\n"
           "  \"xess_so_path\": \"%s\",\n"
           "  \"xess_fg_so_path\": \"%s\",\n"
           "  \"xess_status_msg\": \"%s\",\n"
           "  \"dg2_detected\": %s,\n"
           "  \"kernel_driver\": \"%s\",\n"
           "  \"vulkan_device\": \"%s\",\n"
           "  \"pe64_exports\": %d\n"
           "}\n",
           r->scrcpy_dir_valid ? "true" : "false",
           r->has_scrcpy_bin ? "true" : "false",
           r->has_scrcpy_server ? "true" : "false",
           (r->has_adb_in_dir || r->has_adb_in_path) ? "true" : "false",
           esc_scrcpy, esc_srv, esc_adb, esc_ver,
           r->xess_dir_valid ? "true" : "false",
           r->has_xess_headers ? "true" : "false",
           r->has_xess_fg_header ? "true" : "false",
           r->has_xess_linux_so ? "true" : "false",
           r->has_xess_fg_linux_so ? "true" : "false",
           r->has_xess_windows_dll ? "true" : "false",
           esc_xess_so, esc_xess_fg_so, esc_xess_msg,
           r->dg2.is_dg2 ? "true" : "false",
           esc_kdrv, esc_vk_dev, r->xess_pe.export_count);
}

static void print_devices_json(const AdbDeviceInfo *devs, int count, bool adb_found) {
    printf("{\n  \"adb_found\": %s,\n  \"devices\": [\n", adb_found ? "true" : "false");
    for (int i = 0; i < count; i++) {
        char e_ser[256], e_st[64], e_mod[128], e_prod[128], e_dev[128], e_usb[128];
        sx_json_escape(devs[i].serial, e_ser, sizeof(e_ser));
        sx_json_escape(devs[i].state_str, e_st, sizeof(e_st));
        sx_json_escape(devs[i].model, e_mod, sizeof(e_mod));
        sx_json_escape(devs[i].product, e_prod, sizeof(e_prod));
        sx_json_escape(devs[i].device_name, e_dev, sizeof(e_dev));
        sx_json_escape(devs[i].usb_path, e_usb, sizeof(e_usb));

        printf("    {\"serial\": \"%s\", \"state\": \"%s\", \"ready\": %s, \"is_usb\": %s, "
               "\"usb_path\": \"%s\", \"model\": \"%s\", \"product\": \"%s\", \"device\": \"%s\"}%s\n",
               e_ser, e_st,
               devs[i].state == DEV_STATE_DEVICE ? "true" : "false",
               devs[i].is_usb ? "true" : "false",
               e_usb, e_mod, e_prod, e_dev,
               (i + 1 < count) ? "," : "");
    }
    printf("  ]\n}\n");
}

static void print_boost_json(const AdbBoostResult *r, const char *action) {
    char esc_notes[1024];
    sx_json_escape(r->notes, esc_notes, sizeof(esc_notes));
    printf("{\n"
           "  \"action\": \"%s\",\n"
           "  \"ok\": %s,\n"
           "  \"ram_before_mb\": %ld,\n"
           "  \"ram_after_mb\": %ld,\n"
           "  \"apps_stopped\": %d,\n"
           "  \"telemetry_stopped\": %d,\n"
           "  \"telemetry_settings_set\": %s,\n"
           "  \"anims_disabled\": %s,\n"
           "  \"perf_mode_set\": %s,\n"
           "  \"refresh_hint_set\": %s,\n"
           "  \"notes\": \"%s\"\n"
           "}\n",
           action,
           r->ok ? "true" : "false",
           r->ram_before_mb,
           r->ram_after_mb,
           r->apps_stopped,
           r->telemetry_stopped,
           r->telemetry_settings_set ? "true" : "false",
           r->anims_disabled ? "true" : "false",
           r->perf_mode_set ? "true" : "false",
           r->refresh_hint_set ? "true" : "false",
           esc_notes);
}

static void print_watch_json(const AdbDiabloWatchStats *s, bool ok) {
    char esc_last[320];
    char esc_fg[320];
    sx_json_escape(s->last_killed, esc_last, sizeof(esc_last));
    sx_json_escape(s->foreground_pkg, esc_fg, sizeof(esc_fg));
    printf("{\"action\":\"watch\",\"cycle\":%d,\"ok\":%s,\"ram_mb\":%ld,"
           "\"apps_killed\":%d,\"telemetry_killed\":%d,\"settings_enforced\":%d,"
           "\"fg\":\"%s\",\"last_killed\":\"%s\"}\n",
           s->cycles, ok ? "true" : "false", s->ram_avail_mb,
           s->apps_killed, s->telemetry_killed, s->settings_enforced,
           esc_fg, esc_last);
    fflush(stdout);
}

static XessPreset parse_preset(const char *s) {
    if (!s) return XESS_PRESET_QUALITY;
    if (strcmp(s, "off") == 0) return XESS_PRESET_OFF;
    if (strcmp(s, "ultra_performance") == 0) return XESS_PRESET_ULTRA_PERFORMANCE;
    if (strcmp(s, "performance") == 0) return XESS_PRESET_PERFORMANCE;
    if (strcmp(s, "balanced") == 0) return XESS_PRESET_BALANCED;
    if (strcmp(s, "quality") == 0) return XESS_PRESET_QUALITY;
    if (strcmp(s, "ultra_quality") == 0) return XESS_PRESET_ULTRA_QUALITY;
    return XESS_PRESET_QUALITY;
}

static int run_self_tests(void) {
    printf("[TEST] 1. scrcpy --version 3.3.3 line parser...\n");
    char ver[64];
    sx_parse_scrcpy_version_line("scrcpy 3.3.3 <https://github.com/Genymobile/scrcpy>\n", ver, sizeof(ver));
    assert(strcmp(ver, "3.3.3") == 0);
    sx_parse_scrcpy_version_line("scrcpy 2.7", ver, sizeof(ver));
    assert(strcmp(ver, "2.7") == 0);

    printf("[TEST] 2. ADB devices -l USB parser...\n");
    const char *sample_adb =
        "List of devices attached\n"
        "MJC6P7EM9TEATCRO       device usb:1-3 product:m1 model:AndroidPhone device:m1 transport_id:4\n"
        "emulator-5554          unauthorized transport_id:2\n"
        "192.168.1.44:5555      device product:coral model:Pixel_4_XL transport_id:5\n";

    AdbDeviceInfo devs[8];
    int n = sx_parse_adb_devices_output(sample_adb, devs, 8);
    assert(n == 3);
    assert(strcmp(devs[0].serial, "MJC6P7EM9TEATCRO") == 0);
    assert(devs[0].state == DEV_STATE_DEVICE);
    assert(devs[0].is_usb == true);
    assert(devs[1].state == DEV_STATE_UNAUTHORIZED);
    assert(devs[2].is_usb == false);

    printf("[TEST] 3. scrcpy binary control protocol serialization...\n");
    uint8_t pkt[32];
    size_t len = sx_serialize_touch_event(pkt, sizeof(pkt), AMOTION_EVENT_ACTION_DOWN,
                                          500, 540, 1200, 1080, 2400, 0xffff, 0, 0);
    assert(len == 32);
    assert(pkt[0] == SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT);
    assert(pkt[1] == AMOTION_EVENT_ACTION_DOWN);

    printf("[TEST] 4. Keymapper JSON parser + WASD vector math...\n");
    const char *sample_km =
        "{\"bindings\":["
        "{\"type\":\"dpad\",\"label\":\"Move\",\"nx\":0.2,\"ny\":0.75,\"radius\":0.1,"
        "\"key_up\":\"W\",\"key_down\":\"S\",\"key_left\":\"A\",\"key_right\":\"D\"},"
        "{\"type\":\"tap\",\"label\":\"Jump\",\"key\":\"SPACE\",\"nx\":0.85,\"ny\":0.8},"
        "{\"type\":\"aim\",\"label\":\"Look\",\"key\":\"TAB\",\"nx\":0.65,\"ny\":0.5,\"sensitivity\":1.5}"
        "]}";
    KeymapState km;
    assert(sx_keymap_parse_json_str(&km, sample_km));
    assert(km.count == 3);

    ScrcpySession dummy_sess;
    memset(&dummy_sess, 0, sizeof(dummy_sess));
    dummy_sess.video_fd = -1;
    dummy_sess.control_fd = -1;
    dummy_sess.screen_w = 1080;
    dummy_sess.screen_h = 2400;

    sx_keymap_handle_key(&km, &dummy_sess, "W", true);
    sx_keymap_handle_key(&km, &dummy_sess, "D", true);
    float nx = 0.0f, ny = 0.0f;
    assert(sx_keymap_compute_dpad_pos(&km, &km.bindings[0], &nx, &ny));
    assert(nx > 0.26f && nx < 0.28f);
    assert(ny > 0.67f && ny < 0.69f);

    printf("[TEST] 5. Intel DG2 probe + CAS upscaler + optical-flow FG...\n");
    Dg2DeviceInfo dg2;
    sx_probe_dg2_driver(&dg2);

    XessContext xctx;
    assert(sx_xess_init(&xctx, NULL, 32, 32, XESS_PRESET_QUALITY, true));
    assert(xctx.output_width == 48 && xctx.output_height == 48);

    uint8_t *prev = (uint8_t *)calloc(32 * 32 * 4, 1);
    uint8_t *curr = (uint8_t *)calloc(32 * 32 * 4, 1);
    uint8_t *mid = (uint8_t *)calloc(32 * 32 * 4, 1);
    uint8_t *upscaled = (uint8_t *)calloc(48 * 48 * 4, 1);
    assert(prev && curr && mid && upscaled);

    for (int y = 8; y < 16; y++) {
        for (int x = 8; x < 16; x++) {
            size_t pi = ((size_t)y * 32 + (size_t)x) * 4;
            prev[pi] = prev[pi + 1] = prev[pi + 2] = prev[pi + 3] = 255;
            size_t ci = ((size_t)y * 32 + (size_t)(x + 4)) * 4;
            curr[ci] = curr[ci + 1] = curr[ci + 2] = curr[ci + 3] = 255;
        }
    }

    SxMotionVec mvs[16];
    sx_estimate_motion_vectors(prev, curr, 32, 32, mvs, 8, 6);
    sx_xess_interpolate_frame(prev, curr, mvs, 32, 32, 8, 0.5f, mid);
    sx_xess_upscale_rgba(&xctx, curr, upscaled);
    assert(upscaled[((18 * 48) + 21) * 4] > 200);

    sx_xess_shutdown(&xctx);
    free(prev);
    free(curr);
    free(mid);
    free(upscaled);

    printf("[TEST] 6. SPIR-V compute shader module validation...\n");
    assert(dg2_upscale_cas_spv[0] == 0x07230203u && dg2_upscale_cas_spv[1] == 0x00010000u);
    assert(dg2_frame_interp_spv[0] == 0x07230203u && dg2_frame_interp_spv[1] == 0x00010000u);
    assert(dg2_block_me_spv[0] == 0x07230203u && dg2_block_me_spv[1] == 0x00010000u);
    assert(dg2_upscale_nv12_cas_spv[0] == 0x07230203u && dg2_upscale_nv12_cas_spv[1] == 0x00010000u);
    assert(dg2_fg_upscale_nv12_spv[0] == 0x07230203u && dg2_fg_upscale_nv12_spv[1] == 0x00010000u);
    assert(dg2_block_me_spv_size > 20u && (dg2_block_me_spv_size % 4u) == 0u);
    assert(dg2_upscale_nv12_cas_spv_size > 20u && (dg2_upscale_nv12_cas_spv_size % 4u) == 0u);
    assert(dg2_fg_upscale_nv12_spv_size > 20u && (dg2_fg_upscale_nv12_spv_size % 4u) == 0u);
    /* Fused NV12 FG shader (with 4-block bilinear MV + bilinear UV + RCAS) must stay leaner than legacy RGBA shader */
    assert(dg2_fg_upscale_nv12_spv_size < dg2_frame_interp_spv_size);

    printf("[TEST] 7. Mouse button mapping + Modo Diablo package safety...\n");
    char canon[24];
    sx_keymap_canonical_key(canon, sizeof(canon), "mouse_left");
    assert(strcmp(canon, "LMB") == 0);
    sx_keymap_canonical_key(canon, sizeof(canon), "MOUSE_RIGHT");
    assert(strcmp(canon, "RMB") == 0);
    sx_keymap_canonical_key(canon, sizeof(canon), "mouse_middle");
    assert(strcmp(canon, "MMB") == 0);
    sx_keymap_canonical_key(canon, sizeof(canon), "MOUSE_X1");
    assert(strcmp(canon, "MOUSE4") == 0);
    assert(sx_keymap_is_mouse_button("LMB"));
    assert(sx_keymap_is_mouse_button("mouse_right"));
    assert(!sx_keymap_is_mouse_button("SPACE"));

    const char *mouse_km_json =
        "{\"bindings\":["
        "{\"type\":\"aim\",\"label\":\"Cam\",\"key\":\"TAB\",\"nx\":0.6,\"ny\":0.5},"
        "{\"type\":\"tap\",\"label\":\"Fire\",\"key\":\"MOUSE_LEFT\",\"nx\":0.85,\"ny\":0.63},"
        "{\"type\":\"tap\",\"label\":\"ADS\",\"key\":\"RMB\",\"nx\":0.92,\"ny\":0.5}"
        "]}";
    KeymapState mkm;
    assert(sx_keymap_parse_json_str(&mkm, mouse_km_json));
    assert(sx_keymap_handle_key(&mkm, &dummy_sess, "TAB", true) == 0);
    assert(mkm.aim_engaged == true);
    assert(sx_keymap_handle_key(&mkm, &dummy_sess, "LMB", true) == 1);
    assert(mkm.bindings[1].active == true);
    assert(mkm.aim_engaged == true);
    assert(sx_keymap_handle_key(&mkm, &dummy_sess, "RMB", true) == 1);
    assert(mkm.bindings[2].active == true);
    assert(sx_keymap_handle_key(&mkm, &dummy_sess, "MOUSE_LEFT", false) == 1);
    assert(mkm.bindings[1].active == false);

    assert(sx_adb_should_skip_package("com.activision.callofduty.shooter") == true);
    assert(sx_adb_should_skip_package("com.garena.game.codm") == true);
    assert(sx_adb_should_skip_package("com.miui.home") == true);
    assert(sx_adb_should_skip_package("com.google.android.inputmethod.latin") == true);
    assert(sx_adb_should_skip_package("com.instagram.android") == false);
    assert(sx_adb_should_skip_package("com.whatsapp") == false);
    assert(sx_adb_is_safe_pkg_name("com.instagram.android") == true);
    assert(sx_adb_is_safe_pkg_name("com.bad;rm -rf /") == false);
    assert(sx_adb_is_telemetry_package("com.miui.analytics") == true);
    assert(sx_adb_is_telemetry_package("com.miui.daemon") == true);
    assert(sx_adb_is_telemetry_package("com.miui.msa.global") == true);
    assert(sx_adb_is_telemetry_package("com.activision.callofduty.shooter") == false);
    assert(sx_adb_is_telemetry_package("com.miui.home") == false);
    assert(sx_adb_is_telemetry_package("com.google.android.gms") == false);

    printf("[TEST] 8. Live overlay hit-test + toolbar + delete/resize + LMB/RMB upsert...\n");
    KeymapState okm;
    sx_keymap_init(&okm);
    int idx_dpad = sx_keymap_add_binding(&okm, BIND_DPAD, NULL, "Mover", 0.2f, 0.7f);
    int idx_fire = sx_keymap_add_binding(&okm, BIND_TAP, "MOUSE_LEFT", "Disparar", 0.8f, 0.6f);
    int idx_ads = sx_keymap_add_binding(&okm, BIND_TAP, "MOUSE_RIGHT", "Apuntar", 0.9f, 0.5f);
    assert(idx_dpad == 0 && idx_fire == 1 && idx_ads == 2 && okm.count == 3);
    /* Upserting LMB must move existing badge instead of duplicating */
    int idx_fire2 = sx_keymap_add_binding(&okm, BIND_TAP, "LMB", "Disparo", 0.82f, 0.62f);
    assert(idx_fire2 == idx_fire && okm.count == 3);
    SxSdlRect tvp = {0, 0, 1000, 600};
    assert(sx_overlay_hit_test(&okm, 820, 372, &tvp) == idx_fire);
    assert(sx_overlay_hit_test(&okm, 500, 100, &tvp) == -1);
    /* Letterboxed viewport offset must map badges inside video frame, not black bars */
    SxSdlRect lvp = {100, 50, 800, 500};
    assert(sx_overlay_hit_test(&okm, 100 + (int)(0.82f * 800), 50 + (int)(0.62f * 500), &lvp) == idx_fire);
    assert(sx_overlay_hit_test(&okm, 10, 10, &lvp) == -1);
    /* Toolbar button hit-test across 7 buttons */
    assert(sx_overlay_hit_toolbar(60, 16, 700, 500) == TB_ADD_TAP);
    assert(sx_overlay_hit_toolbar(150, 16, 700, 500) == TB_ADD_FIRE);
    assert(sx_overlay_hit_toolbar(250, 16, 700, 500) == TB_ADD_ADS);
    assert(sx_overlay_hit_toolbar(660, 16, 700, 500) == TB_SAVE);
    assert(sx_overlay_hit_toolbar(350, 120, 700, 500) == TB_NONE);
    /* Selected badge delete dot (top-right) and dpad resize dot (bottom-right) */
    assert(sx_overlay_hit_delete_badge(&okm, idx_fire, 820 + 17, 372 - 17, &tvp) == true);
    assert(sx_overlay_hit_delete_badge(&okm, idx_fire, 820, 372, &tvp) == false);
    int dpad_r = (int)(okm.bindings[idx_dpad].radius * 600.0f);
    int dpad_off = (int)((float)dpad_r * 0.72f);
    assert(sx_overlay_hit_dpad_resize(&okm, idx_dpad, 200 + dpad_off, 420 + dpad_off, &tvp) == true);
    assert(sx_overlay_hit_dpad_resize(&okm, idx_fire, 820 + 17, 372 + 17, &tvp) == false);

    const char *tmp_km = "/tmp/sx_test_overlay_keymap.json";
    assert(sx_keymap_save_json(&okm, tmp_km, 1280, 720));
    KeymapState rkm;
    assert(sx_keymap_load_json(&rkm, tmp_km));
    assert(rkm.count == 3);
    assert(strcmp(rkm.bindings[1].key, "LMB") == 0);
    assert(strcmp(rkm.bindings[2].key, "RMB") == 0);
    assert(sx_keymap_remove_binding(&rkm, 1) && rkm.count == 2);
    remove(tmp_km);

    printf("[TEST] 9. H.264 SPS rotation parser (720x1600 <-> 1600x720) + upscale cap...\n");
    /* Minimal valid Annex-B Baseline H.264 SPS: 720x1600 (45x100 MBs, frame_mbs_only=1) */
    const uint8_t sps_portrait[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x28,
        0xE9, 0x01, 0x68, 0x19, 0x20
    };
    /* Build 720x1600 and 1600x720 programmatically via Exp-Golomb sanity check using real known SPS bytes */
    int pw = 0, ph = 0;
    /* Construct exact SPS bitstream for 720x1600 (pic_width_in_mbs_minus1=44, pic_height_in_map_units_minus1=99) */
    /* Standard H.264 Baseline profile 0x42 0xC0 0x28:
       sps_id=0 (1), log2_max_frame_num_minus4=0 (1), poc_type=0 (1), log2_max_poc_lsb_minus4=0 (1),
       max_num_ref_frames=1 (010), gaps=0 (0),
       w=44 -> ue(44)=00000 101101 (45=0b101101, 11 bits),
       h=99 -> ue(99)=000000 1100100 (100=0b1100100, 13 bits),
       frame_mbs_only=1 (1), direct_8x8=1 (1), crop=0 (0)
       Bits: 1111 0100 | 0000 0101 | 1010 0000 | 0110 0100 | 1101 0000 */
    const uint8_t sps_720x1600[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x28,
        0xF4, 0x05, 0xA0, 0x64, 0xD0
    };
    assert(sx_sps_parse_dims(sps_720x1600, sizeof(sps_720x1600), false, &pw, &ph));
    assert(pw == 720 && ph == 1600);
    /* Landscape 1600x720 (w=99, h=44):
       Bits: 1111 0100 | 0000 0011 | 0010 0000 | 0010 1101 | 1101 0000 */
    const uint8_t sps_1600x720[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x28,
        0xF4, 0x03, 0x20, 0x2D, 0xD0
    };
    (void)sps_portrait;
    assert(sx_sps_parse_dims(sps_1600x720, sizeof(sps_1600x720), false, &pw, &ph));
    assert(pw == 1600 && ph == 720);

    /* AUD-preceded landscape SPS (what Xiaomi MediaCodec often emits on CoDM rotation) */
    const uint8_t aud_plus_sps_1600x720[] = {
        0x00, 0x00, 0x01, 0x09, 0xF0,
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x28,
        0xF4, 0x03, 0x20, 0x2D, 0xD0
    };
    assert(sx_sps_parse_dims(aud_plus_sps_1600x720, sizeof(aud_plus_sps_1600x720), false, &pw, &ph));
    assert(pw == 1600 && ph == 720);

    /* Real CoDM profile parsing + release_all stuck-pointer prevention */
    KeymapState codm_km;
    assert(sx_keymap_load_json(&codm_km, "profiles/codm_emulator.json"));
    assert(codm_km.count == 15);
    assert(sx_keymap_handle_key(&codm_km, &dummy_sess, "W", true) == 2);
    assert(sx_keymap_handle_key(&codm_km, &dummy_sess, "TAB", true) == 0);
    assert(sx_keymap_handle_key(&codm_km, &dummy_sess, "LMB", true) == 1);
    assert(codm_km.dpad_touch_down == true && codm_km.aim_engaged == true);
    int rel_n = sx_keymap_release_all(&codm_km, &dummy_sess);
    assert(rel_n == 2);
    assert(codm_km.dpad_touch_down == false && codm_km.aim_engaged == false);
    assert(codm_km.bindings[2].active == false);

    XessContext cap_ctx;
    assert(sx_xess_init(&cap_ctx, NULL, 1920, 864, XESS_PRESET_PERFORMANCE, true));
    assert(cap_ctx.output_width == 2560 && (cap_ctx.output_height & 1) == 0);
    sx_xess_shutdown(&cap_ctx);

    printf("[TEST] ALL C CORE SELF-TESTS PASSED.\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [--probe-paths | --list-devices | --run | --diablo-boost | --diablo-watch | --diablo-restore | --test-touch | --test-self]\n", argv[0]);
        return 1;
    }

    const char *mode = argv[1];
    if (strcmp(mode, "--test-self") == 0) {
        return run_self_tests();
    }

    LauncherConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    sx_safe_strcpy(cfg.video_codec, sizeof(cfg.video_codec), "h264");
    cfg.max_size = 1920;
    cfg.max_fps = 60;
    cfg.bit_rate_mbps = 16;
    cfg.xess_preset = XESS_PRESET_QUALITY;
    cfg.fg_multiplier = 4;
    cfg.fg_profile = 1;    /* default CoDM anti-distortion + HUD shield */
    cfg.codm_hud_mode = 0; /* default MP (Multijugador) */
    cfg.control_mode = 0;  /* default auto (scrcpy + ADB fallback) */
    int watch_interval_sec = 4;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--scrcpy-dir") == 0 && i + 1 < argc) {
            sx_safe_strcpy(cfg.scrcpy_dir, sizeof(cfg.scrcpy_dir), argv[++i]);
        } else if (strcmp(argv[i], "--xess-dir") == 0 && i + 1 < argc) {
            sx_safe_strcpy(cfg.xess_dir, sizeof(cfg.xess_dir), argv[++i]);
        } else if (strcmp(argv[i], "--serial") == 0 && i + 1 < argc) {
            sx_safe_strcpy(cfg.device_serial, sizeof(cfg.device_serial), argv[++i]);
        } else if (strcmp(argv[i], "--keymap") == 0 && i + 1 < argc) {
            sx_safe_strcpy(cfg.keymap_path, sizeof(cfg.keymap_path), argv[++i]);
        } else if (strcmp(argv[i], "--xess-preset") == 0 && i + 1 < argc) {
            cfg.xess_preset = parse_preset(argv[++i]);
        } else if (strcmp(argv[i], "--frame-gen") == 0) {
            cfg.enable_frame_gen = true;
        } else if (strcmp(argv[i], "--fg-mult") == 0 && i + 1 < argc) {
            int mult = atoi(argv[++i]);
            if (mult == 2 || mult == 4) {
                cfg.fg_multiplier = mult;
                cfg.enable_frame_gen = true;
            } else {
                cfg.fg_multiplier = 1;
                cfg.enable_frame_gen = false;
            }
        } else if (strcmp(argv[i], "--fg-profile") == 0 && i + 1 < argc) {
            const char *pf = argv[++i];
            if (strcmp(pf, "standard") == 0) cfg.fg_profile = 0;
            else if (strcmp(pf, "sharp") == 0) cfg.fg_profile = 2;
            else cfg.fg_profile = 1;
        } else if (strcmp(argv[i], "--codm-mode") == 0 && i + 1 < argc) {
            const char *cm = argv[++i];
            if (strcmp(cm, "br") == 0 || strcmp(cm, "BR") == 0) cfg.codm_hud_mode = 1;
            else cfg.codm_hud_mode = 0;
        } else if (strcmp(argv[i], "--control-mode") == 0 && i + 1 < argc) {
            const char *ctrl = argv[++i];
            if (strcmp(ctrl, "scrcpy") == 0) cfg.control_mode = 1;
            else if (strcmp(ctrl, "adb") == 0) cfg.control_mode = 2;
            else cfg.control_mode = 0;
        } else if (strcmp(argv[i], "--pipeline-mode") == 0) {
            cfg.pipeline_mode = true;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            cfg.no_audio = true;
        } else if (strcmp(argv[i], "--turn-screen-off") == 0) {
            cfg.turn_screen_off = true;
        } else if (strcmp(argv[i], "--stay-awake") == 0) {
            cfg.stay_awake = true;
        } else if (strcmp(argv[i], "--max-size") == 0 && i + 1 < argc) {
            cfg.max_size = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--max-fps") == 0 && i + 1 < argc) {
            cfg.max_fps = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bitrate") == 0 && i + 1 < argc) {
            cfg.bit_rate_mbps = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--codec") == 0 && i + 1 < argc) {
            sx_safe_strcpy(cfg.video_codec, sizeof(cfg.video_codec), argv[++i]);
        } else if (strcmp(argv[i], "--watch-interval") == 0 && i + 1 < argc) {
            int iv = atoi(argv[++i]);
            if (iv < 2) iv = 2;
            if (iv > 30) iv = 30;
            watch_interval_sec = iv;
        }
    }

    PathProbeResult probe;
    sx_probe_paths(cfg.scrcpy_dir, cfg.xess_dir, &probe);

    if (strcmp(mode, "--diablo-boost") == 0) {
        AdbBoostResult res;
        bool ok = sx_adb_diablo_boost(probe.adb_bin_path, cfg.device_serial, &res);
        print_boost_json(&res, "boost");
        return ok ? 0 : 1;
    }

    if (strcmp(mode, "--diablo-restore") == 0) {
        AdbBoostResult res;
        bool ok = sx_adb_diablo_restore(probe.adb_bin_path, cfg.device_serial, &res);
        print_boost_json(&res, "restore");
        return ok ? 0 : 1;
    }

    if (strcmp(mode, "--diablo-watch") == 0) {
        signal(SIGINT, on_sigint);
        signal(SIGTERM, on_sigint);
        g_running = 1;

        AdbBoostResult init_res;
        bool init_ok = sx_adb_diablo_boost(probe.adb_bin_path, cfg.device_serial, &init_res);
        char esc_notes[1024];
        sx_json_escape(init_res.notes, esc_notes, sizeof(esc_notes));
        printf("{\"action\":\"boost_init\",\"ok\":%s,\"ram_before_mb\":%ld,\"ram_after_mb\":%ld,"
               "\"apps_stopped\":%d,\"telemetry_stopped\":%d,\"notes\":\"%s\"}\n",
               init_ok ? "true" : "false", init_res.ram_before_mb, init_res.ram_after_mb,
               init_res.apps_stopped, init_res.telemetry_stopped, esc_notes);
        fflush(stdout);

        char *third_pkgs = (char *)malloc(32768);
        char *all_pkgs = (char *)malloc(131072);
        if (!third_pkgs || !all_pkgs) {
            free(third_pkgs);
            free(all_pkgs);
            return 1;
        }
        sx_adb_diablo_fetch_packages(probe.adb_bin_path, cfg.device_serial,
                                     third_pkgs, 32768, all_pkgs, 131072);

        AdbDiabloWatchStats stats;
        memset(&stats, 0, sizeof(stats));
        stats.ram_avail_mb = init_res.ram_after_mb;

        while (g_running) {
            /* Sleep in small slices so SIGTERM/SIGINT stops cleanly without delay */
            for (int t = 0; t < watch_interval_sec * 10 && g_running; t++) {
                struct timespec ts = {0, 100 * 1000 * 1000};
                nanosleep(&ts, NULL);
            }
            if (!g_running) break;

            /* Refresh installed package cache every 30 cycles */
            if (stats.cycles > 0 && (stats.cycles % 30) == 0) {
                sx_adb_diablo_fetch_packages(probe.adb_bin_path, cfg.device_serial,
                                             third_pkgs, 32768, all_pkgs, 131072);
            }
            bool cok = sx_adb_diablo_watchdog_cycle(probe.adb_bin_path, cfg.device_serial,
                                                    third_pkgs, all_pkgs, &stats);
            print_watch_json(&stats, cok);
        }

        free(third_pkgs);
        free(all_pkgs);
        printf("{\"action\":\"watch_stop\",\"cycles\":%d,\"apps_killed\":%d,"
               "\"telemetry_killed\":%d,\"settings_enforced\":%d}\n",
               stats.cycles, stats.apps_killed, stats.telemetry_killed, stats.settings_enforced);
        fflush(stdout);
        return 0;
    }

    if (strcmp(mode, "--test-touch") == 0) {
        char msg[512] = {0};
        char esc_msg[1024] = {0};
        bool ok = sx_scrcpy_test_adb_touch(probe.adb_bin_path, cfg.device_serial, msg, sizeof(msg));
        sx_json_escape(msg, esc_msg, sizeof(esc_msg));
        printf("{\n  \"ok\": %s,\n  \"message\": \"%s\"\n}\n", ok ? "true" : "false", esc_msg);
        return ok ? 0 : 1;
    }

    if (strcmp(mode, "--probe-paths") == 0) {
        print_probe_json(&probe);
        return 0;
    }

    if (strcmp(mode, "--list-devices") == 0) {
        AdbDeviceInfo devs[SX_MAX_DEVICES];
        int count = sx_list_adb_devices(probe.adb_bin_path, devs, SX_MAX_DEVICES);
        if (count < 0) {
            print_devices_json(devs, 0, false);
            return 1;
        }
        print_devices_json(devs, count, true);
        return 0;
    }

    if (strcmp(mode, "--run") == 0) {
        if (!probe.scrcpy_dir_valid || !cfg.device_serial[0]) {
            fprintf(stderr, "ERROR: Carpeta scrcpy o serial del dispositivo invalido.\n");
            return 1;
        }

        signal(SIGINT, on_sigint);
        signal(SIGTERM, on_sigint);

        KeymapState km;
        sx_keymap_init(&km);
        if (cfg.keymap_path[0]) {
            if (sx_keymap_load_json(&km, cfg.keymap_path)) {
                printf("[Keymap] Cargadas %d asignaciones desde %s\n", km.count, cfg.keymap_path);
            } else {
                printf("[Keymap] No se pudo cargar %s, continuando sin mapeo.\n", cfg.keymap_path);
            }
            fflush(stdout);
        }

        ScrcpySession sess;
        bool native_ok = false;

        if (cfg.pipeline_mode && probe.has_scrcpy_server) {
            char pipe_reason[256] = {0};
            if (sx_video_pipeline_available(pipe_reason, sizeof(pipe_reason))) {
                printf("[scrcpy] Conectando sockets nativos (version=%s)...\n",
                       probe.scrcpy_version[0] ? probe.scrcpy_version : "3.3.3");
                fflush(stdout);
                if (sx_scrcpy_start_native_session(&sess, &probe, &cfg)) {
                    native_ok = true;
                    XessContext xctx;
                    sx_xess_init(&xctx, &probe, sess.screen_w, sess.screen_h,
                                 cfg.xess_preset, cfg.enable_frame_gen);
                    printf("[XeSS] %s (%ux%u -> %dx%d)\n",
                           xctx.backend_summary, sess.screen_w, sess.screen_h,
                           xctx.output_width, xctx.output_height);
                    fflush(stdout);

                    int prc = sx_video_pipeline_run(&sess, &xctx, &km, &cfg);
                    sx_scrcpy_stop_session(&sess);
                    sx_xess_shutdown(&xctx);

                    if (prc == SX_PIPELINE_RETRY_NO_OPTS) {
                        fprintf(stderr, "[scrcpy] Reintentando sesion completa sin video_codec_options...\n");
                        fflush(stderr);
                        if (sx_scrcpy_start_native_session_ex(&sess, &probe, &cfg, false)) {
                            sx_xess_init(&xctx, &probe, sess.screen_w, sess.screen_h,
                                         cfg.xess_preset, cfg.enable_frame_gen);
                            sx_video_pipeline_run(&sess, &xctx, &km, &cfg);
                            sx_scrcpy_stop_session(&sess);
                            sx_xess_shutdown(&xctx);
                        }
                    }
                    printf("[SESSION] Detenida.\n");
                    return 0;
                } else {
                    fprintf(stderr, "[scrcpy] Fallo sesion nativa de sockets, intentando binario scrcpy...\n");
                }
            } else {
                printf("[Pipeline] %s Usando binario scrcpy directo...\n", pipe_reason);
                fflush(stdout);
            }
        }

        if (!native_ok) {
            XessContext xctx;
            sx_xess_init(&xctx, &probe, 1080, 2400, cfg.xess_preset, cfg.enable_frame_gen);
            printf("[XeSS] %s\n", xctx.backend_summary);
            printf("[scrcpy] Ejecutando binario scrcpy (%s) para %s...\n",
                   probe.scrcpy_bin_path, cfg.device_serial);
            fflush(stdout);

            if (!sx_scrcpy_launch_binary(&sess, &probe, &cfg)) {
                fprintf(stderr, "ERROR: No se pudo iniciar scrcpy en el dispositivo %s.\n", cfg.device_serial);
                sx_xess_shutdown(&xctx);
                return 1;
            }

            printf("[SESSION] Ventana scrcpy activa.\n");
            fflush(stdout);

            char line[512];
            while (g_running) {
                if (sess.scrcpy_pid > 0) {
                    int st = 0;
                    if (waitpid(sess.scrcpy_pid, &st, WNOHANG) == sess.scrcpy_pid) {
                        sess.scrcpy_pid = -1;
                        break;
                    }
                }
                fd_set rfds;
                FD_ZERO(&rfds);
                FD_SET(STDIN_FILENO, &rfds);
                struct timeval tv = {0, 150000};
                int ready = select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv);
                if (ready > 0 && FD_ISSET(STDIN_FILENO, &rfds)) {
                    if (!fgets(line, sizeof(line), stdin)) break;
                    line[strcspn(line, "\r\n")] = '\0';
                    if (strcmp(line, "QUIT") == 0) break;
                }
            }

            sx_scrcpy_stop_session(&sess);
            sx_xess_shutdown(&xctx);
            printf("[SESSION] Detenida.\n");
        }
        return 0;
    }

    fprintf(stderr, "Modo desconocido: %s\n", mode);
    return 1;
}
