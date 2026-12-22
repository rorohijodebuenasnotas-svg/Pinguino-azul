#include "keymapper.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sx_keymap_init(KeymapState *km) {
    memset(km, 0, sizeof(*km));
    km->dpad_cur_nx = 0.2f;
    km->dpad_cur_ny = 0.7f;
    km->aim_cur_nx = 0.5f;
    km->aim_cur_ny = 0.5f;
}

static void str_upper(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; src[i] && i + 1 < dst_size; i++) {
        dst[i] = (char)toupper((unsigned char)src[i]);
    }
    dst[i] = '\0';
}

void sx_keymap_canonical_key(char *dst, size_t dst_size, const char *src) {
    char up[32];
    str_upper(up, sizeof(up), src);
    if (strcmp(up, "MOUSE_LEFT") == 0 || strcmp(up, "MOUSE1") == 0) {
        sx_safe_strcpy(dst, dst_size, "LMB");
    } else if (strcmp(up, "MOUSE_RIGHT") == 0 || strcmp(up, "MOUSE2") == 0) {
        sx_safe_strcpy(dst, dst_size, "RMB");
    } else if (strcmp(up, "MOUSE_MIDDLE") == 0 || strcmp(up, "MOUSE3") == 0) {
        sx_safe_strcpy(dst, dst_size, "MMB");
    } else if (strcmp(up, "MOUSE_X1") == 0) {
        sx_safe_strcpy(dst, dst_size, "MOUSE4");
    } else if (strcmp(up, "MOUSE_X2") == 0) {
        sx_safe_strcpy(dst, dst_size, "MOUSE5");
    } else {
        sx_safe_strcpy(dst, dst_size, up);
    }
}

bool sx_keymap_is_mouse_button(const char *key_name) {
    if (!key_name) return false;
    char k[24];
    sx_keymap_canonical_key(k, sizeof(k), key_name);
    return strcmp(k, "LMB") == 0 || strcmp(k, "RMB") == 0 ||
           strcmp(k, "MMB") == 0 || strcmp(k, "MOUSE4") == 0 ||
           strcmp(k, "MOUSE5") == 0;
}

static bool extract_json_str(const char *obj_start, const char *obj_end,
                             const char *field, char *out, size_t out_size) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char *p = strstr(obj_start, pat);
    if (!p || p >= obj_end) return false;
    p += strlen(pat);
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if (p >= obj_end || *p != '"') return false;
    p++;
    size_t i = 0;
    while (p < obj_end && *p != '"' && i + 1 < out_size) {
        if (*p == '\\' && p + 1 < obj_end) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static bool extract_json_float(const char *obj_start, const char *obj_end,
                               const char *field, float *out_val) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char *p = strstr(obj_start, pat);
    if (!p || p >= obj_end) return false;
    p += strlen(pat);
    while (p < obj_end && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if (p >= obj_end) return false;
    char *endptr = NULL;
    float val = strtof(p, &endptr);
    if (endptr == p) return false;
    *out_val = val;
    return true;
}

bool sx_keymap_parse_json_str(KeymapState *km, const char *json_str) {
    if (!km || !json_str) return false;
    sx_keymap_init(km);

    const char *arr = strstr(json_str, "\"bindings\"");
    if (!arr) return false;
    arr = strchr(arr, '[');
    if (!arr) return false;

    const char *cur = arr + 1;
    while (*cur && km->count < SX_MAX_BINDINGS) {
        const char *obj_start = strchr(cur, '{');
        const char *arr_end = strchr(cur, ']');
        if (!obj_start || (arr_end && obj_start > arr_end)) break;
        const char *obj_end = strchr(obj_start, '}');
        if (!obj_end) break;

        KeyBinding b;
        memset(&b, 0, sizeof(b));
        b.radius = 0.08f;
        b.sensitivity = 1.0f;
        b.nx = 0.5f;
        b.ny = 0.5f;

        char type_str[32] = {0};
        extract_json_str(obj_start, obj_end, "type", type_str, sizeof(type_str));
        if (strcmp(type_str, "dpad") == 0) {
            b.type = BIND_DPAD;
            b.pointer_id = 500;
        } else if (strcmp(type_str, "aim") == 0) {
            b.type = BIND_AIM;
            b.pointer_id = 600;
        } else {
            b.type = BIND_TAP;
            b.pointer_id = (uint64_t)(1000 + km->count);
        }

        extract_json_str(obj_start, obj_end, "label", b.label, sizeof(b.label));
        char tmp_key[24] = {0};
        if (extract_json_str(obj_start, obj_end, "key", tmp_key, sizeof(tmp_key))) {
            sx_keymap_canonical_key(b.key, sizeof(b.key), tmp_key);
        }
        if (extract_json_str(obj_start, obj_end, "key_up", tmp_key, sizeof(tmp_key))) {
            sx_keymap_canonical_key(b.key_up, sizeof(b.key_up), tmp_key);
        } else {
            sx_safe_strcpy(b.key_up, sizeof(b.key_up), "W");
        }
        if (extract_json_str(obj_start, obj_end, "key_down", tmp_key, sizeof(tmp_key))) {
            sx_keymap_canonical_key(b.key_down, sizeof(b.key_down), tmp_key);
        } else {
            sx_safe_strcpy(b.key_down, sizeof(b.key_down), "S");
        }
        if (extract_json_str(obj_start, obj_end, "key_left", tmp_key, sizeof(tmp_key))) {
            sx_keymap_canonical_key(b.key_left, sizeof(b.key_left), tmp_key);
        } else {
            sx_safe_strcpy(b.key_left, sizeof(b.key_left), "A");
        }
        if (extract_json_str(obj_start, obj_end, "key_right", tmp_key, sizeof(tmp_key))) {
            sx_keymap_canonical_key(b.key_right, sizeof(b.key_right), tmp_key);
        } else {
            sx_safe_strcpy(b.key_right, sizeof(b.key_right), "D");
        }

        extract_json_float(obj_start, obj_end, "nx", &b.nx);
        extract_json_float(obj_start, obj_end, "ny", &b.ny);
        extract_json_float(obj_start, obj_end, "radius", &b.radius);
        extract_json_float(obj_start, obj_end, "sensitivity", &b.sensitivity);

        if (b.nx < 0.0f) b.nx = 0.0f; else if (b.nx > 1.0f) b.nx = 1.0f;
        if (b.ny < 0.0f) b.ny = 0.0f; else if (b.ny > 1.0f) b.ny = 1.0f;
        if (b.radius < 0.01f) b.radius = 0.01f; else if (b.radius > 0.45f) b.radius = 0.45f;

        km->bindings[km->count++] = b;
        cur = obj_end + 1;
    }

    return km->count > 0;
}

bool sx_keymap_load_json(KeymapState *km, const char *path) {
    if (!km || !path || !path[0]) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(fp);
        return false;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t read_n = fread(buf, 1, (size_t)sz, fp);
    buf[read_n] = '\0';
    fclose(fp);

    bool ok = sx_keymap_parse_json_str(km, buf);
    free(buf);
    return ok;
}

bool sx_keymap_save_json(const KeymapState *km, const char *path, int screen_w, int screen_h) {
    if (!km || !path || !path[0]) return false;
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;

    const char *orient = (screen_w >= screen_h) ? "landscape" : "portrait";
    fprintf(fp, "{\n  \"name\": \"Live Overlay Keymap\",\n  \"orientation\": \"%s\",\n  \"bindings\": [\n", orient);
    for (int i = 0; i < km->count; i++) {
        const KeyBinding *b = &km->bindings[i];
        char elabel[128], ekey[64], eup[64], edown[64], eleft[64], eright[64];
        sx_json_escape(b->label, elabel, sizeof(elabel));
        sx_json_escape(b->key, ekey, sizeof(ekey));
        sx_json_escape(b->key_up, eup, sizeof(eup));
        sx_json_escape(b->key_down, edown, sizeof(edown));
        sx_json_escape(b->key_left, eleft, sizeof(eleft));
        sx_json_escape(b->key_right, eright, sizeof(eright));

        if (b->type == BIND_DPAD) {
            fprintf(fp,
                    "    {\n"
                    "      \"type\": \"dpad\",\n"
                    "      \"label\": \"%s\",\n"
                    "      \"nx\": %.4f,\n"
                    "      \"ny\": %.4f,\n"
                    "      \"radius\": %.4f,\n"
                    "      \"key_up\": \"%s\",\n"
                    "      \"key_down\": \"%s\",\n"
                    "      \"key_left\": \"%s\",\n"
                    "      \"key_right\": \"%s\"\n"
                    "    }%s\n",
                    elabel[0] ? elabel : "Mover",
                    b->nx, b->ny, b->radius,
                    eup[0] ? eup : "W", edown[0] ? edown : "S",
                    eleft[0] ? eleft : "A", eright[0] ? eright : "D",
                    (i + 1 < km->count) ? "," : "");
        } else if (b->type == BIND_AIM) {
            fprintf(fp,
                    "    {\n"
                    "      \"type\": \"aim\",\n"
                    "      \"label\": \"%s\",\n"
                    "      \"key\": \"%s\",\n"
                    "      \"nx\": %.4f,\n"
                    "      \"ny\": %.4f,\n"
                    "      \"sensitivity\": %.3f\n"
                    "    }%s\n",
                    elabel[0] ? elabel : "Camara",
                    ekey[0] ? ekey : "TAB",
                    b->nx, b->ny, b->sensitivity > 0.0f ? b->sensitivity : 1.35f,
                    (i + 1 < km->count) ? "," : "");
        } else {
            fprintf(fp,
                    "    {\n"
                    "      \"type\": \"tap\",\n"
                    "      \"label\": \"%s\",\n"
                    "      \"key\": \"%s\",\n"
                    "      \"nx\": %.4f,\n"
                    "      \"ny\": %.4f\n"
                    "    }%s\n",
                    elabel[0] ? elabel : ekey,
                    ekey[0] ? ekey : "?",
                    b->nx, b->ny,
                    (i + 1 < km->count) ? "," : "");
        }
    }
    fprintf(fp, "  ]\n}\n");
    fclose(fp);
    return true;
}

int sx_keymap_add_binding(KeymapState *km, KeyBindType type,
                          const char *key, const char *label,
                          float nx, float ny) {
    if (!km || km->count >= SX_MAX_BINDINGS) return -1;
    if (nx < 0.02f) nx = 0.02f; else if (nx > 0.98f) nx = 0.98f;
    if (ny < 0.02f) ny = 0.02f; else if (ny > 0.98f) ny = 0.98f;

    char canon_key[24] = {0};
    if (key && key[0]) {
        sx_keymap_canonical_key(canon_key, sizeof(canon_key), key);
    }

    /* For DPAD and AIM, replace existing binding of same type so there is only one active */
    if (type == BIND_DPAD || type == BIND_AIM) {
        for (int i = 0; i < km->count; i++) {
            if (km->bindings[i].type == type) {
                km->bindings[i].nx = nx;
                km->bindings[i].ny = ny;
                if (canon_key[0]) {
                    sx_safe_strcpy(km->bindings[i].key, sizeof(km->bindings[i].key), canon_key);
                }
                if (label && label[0]) {
                    sx_safe_strcpy(km->bindings[i].label, sizeof(km->bindings[i].label), label);
                }
                return i;
            }
        }
    }

    /* For LMB (Fire) and RMB (ADS), move/update existing badge instead of duplicating */
    if (type == BIND_TAP && (strcmp(canon_key, "LMB") == 0 || strcmp(canon_key, "RMB") == 0)) {
        for (int i = 0; i < km->count; i++) {
            if (km->bindings[i].type == BIND_TAP && strcmp(km->bindings[i].key, canon_key) == 0) {
                km->bindings[i].nx = nx;
                km->bindings[i].ny = ny;
                if (label && label[0]) {
                    sx_safe_strcpy(km->bindings[i].label, sizeof(km->bindings[i].label), label);
                }
                return i;
            }
        }
    }

    KeyBinding b;
    memset(&b, 0, sizeof(b));
    b.type = type;
    b.nx = nx;
    b.ny = ny;
    b.radius = 0.11f;
    b.sensitivity = 1.35f;
    if (type == BIND_DPAD) {
        b.pointer_id = 500;
        sx_safe_strcpy(b.label, sizeof(b.label), (label && label[0]) ? label : "Mover");
        sx_safe_strcpy(b.key_up, sizeof(b.key_up), "W");
        sx_safe_strcpy(b.key_down, sizeof(b.key_down), "S");
        sx_safe_strcpy(b.key_left, sizeof(b.key_left), "A");
        sx_safe_strcpy(b.key_right, sizeof(b.key_right), "D");
    } else if (type == BIND_AIM) {
        b.pointer_id = 600;
        sx_keymap_canonical_key(b.key, sizeof(b.key), (key && key[0]) ? key : "TAB");
        sx_safe_strcpy(b.label, sizeof(b.label), (label && label[0]) ? label : "Camara");
    } else {
        b.pointer_id = (uint64_t)(1000 + km->count + 1);
        sx_keymap_canonical_key(b.key, sizeof(b.key), (key && key[0]) ? key : "?");
        sx_safe_strcpy(b.label, sizeof(b.label), (label && label[0]) ? label : b.key);
    }

    int idx = km->count++;
    km->bindings[idx] = b;
    return idx;
}

bool sx_keymap_remove_binding(KeymapState *km, int idx) {
    if (!km || idx < 0 || idx >= km->count) return false;
    for (int i = idx; i + 1 < km->count; i++) {
        km->bindings[i] = km->bindings[i + 1];
    }
    km->count--;
    memset(&km->bindings[km->count], 0, sizeof(KeyBinding));
    return true;
}

static void to_px(const ScrcpySession *sess, float nx, float ny, int32_t *px, int32_t *py);

void sx_keymap_reset_runtime(KeymapState *km) {
    if (!km) return;
    for (int i = 0; i < km->count; i++) {
        km->bindings[i].active = false;
    }
    km->dpad_up = km->dpad_down = km->dpad_left = km->dpad_right = false;
    km->dpad_touch_down = false;
    km->aim_engaged = false;
    km->aim_touch_down = false;
}

int sx_keymap_release_all(KeymapState *km, ScrcpySession *sess) {
    if (!km) return 0;
    int released = 0;
    bool can_send = sx_scrcpy_has_control(sess);

    for (int i = 0; i < km->count; i++) {
        KeyBinding *b = &km->bindings[i];
        if (b->type == BIND_TAP && b->active) {
            if (can_send) {
                int32_t px, py;
                to_px(sess, b->nx, b->ny, &px, &py);
                sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
            }
            b->active = false;
            released++;
        } else if (b->type == BIND_DPAD && km->dpad_touch_down) {
            if (can_send) {
                int32_t px, py;
                to_px(sess, km->dpad_cur_nx, km->dpad_cur_ny, &px, &py);
                sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
            }
            km->dpad_touch_down = false;
            released++;
        } else if (b->type == BIND_AIM && km->aim_touch_down) {
            if (can_send) {
                int32_t px, py;
                to_px(sess, km->aim_cur_nx, km->aim_cur_ny, &px, &py);
                sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
            }
            km->aim_touch_down = false;
            released++;
        }
    }

    sx_keymap_reset_runtime(km);
    return released;
}

bool sx_keymap_compute_dpad_pos(const KeymapState *km, const KeyBinding *b,
                                float *out_nx, float *out_ny) {
    if (!km || !b || !out_nx || !out_ny) return false;
    float dx = 0.0f;
    float dy = 0.0f;
    if (km->dpad_left) dx -= 1.0f;
    if (km->dpad_right) dx += 1.0f;
    if (km->dpad_up) dy -= 1.0f;
    if (km->dpad_down) dy += 1.0f;

    if (dx == 0.0f && dy == 0.0f) {
        *out_nx = b->nx;
        *out_ny = b->ny;
        return false;
    }

    float len = sqrtf(dx * dx + dy * dy);
    dx /= len;
    dy /= len;

    float tx = b->nx + dx * b->radius;
    float ty = b->ny + dy * b->radius;
    if (tx < 0.0f) tx = 0.0f; else if (tx > 1.0f) tx = 1.0f;
    if (ty < 0.0f) ty = 0.0f; else if (ty > 1.0f) ty = 1.0f;

    *out_nx = tx;
    *out_ny = ty;
    return true;
}

static void to_px(const ScrcpySession *sess, float nx, float ny, int32_t *px, int32_t *py) {
    uint16_t w = (sess && sess->screen_w > 0) ? sess->screen_w : 1080;
    uint16_t h = (sess && sess->screen_h > 0) ? sess->screen_h : 2400;
    *px = (int32_t)lroundf(nx * (float)(w - 1));
    *py = (int32_t)lroundf(ny * (float)(h - 1));
}

int sx_keymap_handle_key(KeymapState *km, ScrcpySession *sess,
                         const char *key_name, bool is_down) {
    if (!km || !key_name) return 0;
    char k[24];
    sx_keymap_canonical_key(k, sizeof(k), key_name);
    int actions_sent = 0;
    bool can_send = sx_scrcpy_has_control(sess);

    for (int i = 0; i < km->count; i++) {
        KeyBinding *b = &km->bindings[i];
        if (b->type == BIND_TAP && strcmp(b->key, k) == 0) {
            if (is_down && !b->active) {
                b->active = true;
                int32_t px, py;
                to_px(sess, b->nx, b->ny, &px, &py);
                if (can_send) {
                    sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_DOWN, b->pointer_id, px, py, 0xffff);
                }
                actions_sent++;
            } else if (!is_down && b->active) {
                b->active = false;
                int32_t px, py;
                to_px(sess, b->nx, b->ny, &px, &py);
                if (can_send) {
                    sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
                }
                actions_sent++;
            }
        } else if (b->type == BIND_DPAD) {
            bool matched = false;
            if (strcmp(b->key_up, k) == 0) { km->dpad_up = is_down; matched = true; }
            if (strcmp(b->key_down, k) == 0) { km->dpad_down = is_down; matched = true; }
            if (strcmp(b->key_left, k) == 0) { km->dpad_left = is_down; matched = true; }
            if (strcmp(b->key_right, k) == 0) { km->dpad_right = is_down; matched = true; }

            if (matched) {
                float tx = b->nx, ty = b->ny;
                bool active_dir = sx_keymap_compute_dpad_pos(km, b, &tx, &ty);
                int32_t px, py;
                to_px(sess, tx, ty, &px, &py);

                if (active_dir && !km->dpad_touch_down) {
                    int32_t cx, cy;
                    to_px(sess, b->nx, b->ny, &cx, &cy);
                    if (can_send) {
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_DOWN, b->pointer_id, cx, cy, 0xffff);
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_MOVE, b->pointer_id, px, py, 0xffff);
                    }
                    km->dpad_cur_nx = tx;
                    km->dpad_cur_ny = ty;
                    km->dpad_touch_down = true;
                    actions_sent += 2;
                } else if (active_dir && km->dpad_touch_down) {
                    if (can_send) {
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_MOVE, b->pointer_id, px, py, 0xffff);
                    }
                    km->dpad_cur_nx = tx;
                    km->dpad_cur_ny = ty;
                    actions_sent++;
                } else if (!active_dir && km->dpad_touch_down) {
                    if (can_send) {
                        sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
                    }
                    km->dpad_cur_nx = b->nx;
                    km->dpad_cur_ny = b->ny;
                    km->dpad_touch_down = false;
                    actions_sent++;
                }
            }
        } else if (b->type == BIND_AIM && is_down && strcmp(b->key, k) == 0) {
            km->aim_engaged = !km->aim_engaged;
            if (!km->aim_engaged && km->aim_touch_down) {
                int32_t px, py;
                to_px(sess, km->aim_cur_nx, km->aim_cur_ny, &px, &py);
                if (can_send) {
                    sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, b->pointer_id, px, py, 0);
                }
                km->aim_touch_down = false;
                actions_sent++;
            } else if (km->aim_engaged) {
                km->aim_cur_nx = b->nx;
                km->aim_cur_ny = b->ny;
            }
        }
    }
    return actions_sent;
}

int sx_keymap_handle_mouse_delta(KeymapState *km, ScrcpySession *sess,
                                 float dx, float dy) {
    if (!km || !km->aim_engaged) return 0;
    if (dx == 0.0f && dy == 0.0f) return 0;
    const KeyBinding *aim = NULL;
    for (int i = 0; i < km->count; i++) {
        if (km->bindings[i].type == BIND_AIM) {
            aim = &km->bindings[i];
            break;
        }
    }
    if (!aim) return 0;

    /* Clamp single-step spikes so SDL warp / frame stalls never fling or drift the camera */
    if (dx > 48.0f) dx = 48.0f; else if (dx < -48.0f) dx = -48.0f;
    if (dy > 48.0f) dy = 48.0f; else if (dy < -48.0f) dy = -48.0f;

    bool can_send = sx_scrcpy_has_control(sess);
    int sent = 0;
    if (!km->aim_touch_down) {
        km->aim_cur_nx = aim->nx;
        km->aim_cur_ny = aim->ny;
        int32_t cx, cy;
        to_px(sess, km->aim_cur_nx, km->aim_cur_ny, &cx, &cy);
        if (can_send) {
            sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_DOWN, aim->pointer_id, cx, cy, 0xffff);
        }
        km->aim_touch_down = true;
        sent++;
    }

    uint16_t w = (sess && sess->screen_w > 0) ? sess->screen_w : 1080;
    uint16_t h = (sess && sess->screen_h > 0) ? sess->screen_h : 2400;
    float sens = (aim->sensitivity > 0.0f) ? aim->sensitivity : 1.0f;
    float scale_x = 0.00095f * sens;
    float scale_y = scale_x * ((float)w / (float)h);
    km->aim_cur_nx += dx * scale_x;
    km->aim_cur_ny += dy * scale_y;

    /* Clean edge recenter: lift finger (UP) and reset to anchor so next move starts fresh
     * with ZERO zero-gap UP+DOWN momentum drift in CoDM/Android! */
    if (km->aim_cur_nx < 0.10f || km->aim_cur_nx > 0.90f ||
        km->aim_cur_ny < 0.10f || km->aim_cur_ny > 0.90f) {
        int32_t old_x, old_y;
        to_px(sess, km->aim_cur_nx, km->aim_cur_ny, &old_x, &old_y);
        if (can_send) {
            sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_UP, aim->pointer_id, old_x, old_y, 0);
        }
        km->aim_cur_nx = aim->nx;
        km->aim_cur_ny = aim->ny;
        km->aim_touch_down = false;
        sent++;
    } else {
        int32_t px, py;
        to_px(sess, km->aim_cur_nx, km->aim_cur_ny, &px, &py);
        if (can_send) {
            sx_scrcpy_send_touch(sess, AMOTION_EVENT_ACTION_MOVE, aim->pointer_id, px, py, 0xffff);
        }
        sent++;
    }
    return sent;
}
