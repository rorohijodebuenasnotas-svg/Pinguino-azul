#ifndef SCRCPY_XESS_KEYMAPPER_H
#define SCRCPY_XESS_KEYMAPPER_H

#include "common.h"
#include "scrcpy_proto.h"

typedef enum {
    BIND_TAP = 0,
    BIND_DPAD = 1,
    BIND_AIM = 2
} KeyBindType;

typedef struct {
    KeyBindType type;
    char label[32];
    char key[24];       /* Primary key or toggle key for AIM */
    char key_up[24];
    char key_down[24];
    char key_left[24];
    char key_right[24];
    float nx;           /* Normalized X [0.0, 1.0] */
    float ny;           /* Normalized Y [0.0, 1.0] */
    float radius;       /* Normalized radius for DPAD */
    float sensitivity;  /* Multiplier for AIM */
    uint64_t pointer_id;
    bool active;
} KeyBinding;

typedef struct {
    KeyBinding bindings[SX_MAX_BINDINGS];
    int count;

    /* DPAD runtime state */
    bool dpad_up;
    bool dpad_down;
    bool dpad_left;
    bool dpad_right;
    bool dpad_touch_down;
    float dpad_cur_nx;
    float dpad_cur_ny;

    /* AIM runtime state */
    bool aim_engaged;
    bool aim_touch_down;
    float aim_cur_nx;
    float aim_cur_ny;
} KeymapState;

void sx_keymap_init(KeymapState *km);
bool sx_keymap_load_json(KeymapState *km, const char *path);
bool sx_keymap_parse_json_str(KeymapState *km, const char *json_str);
bool sx_keymap_save_json(const KeymapState *km, const char *path, int screen_w, int screen_h);

int sx_keymap_add_binding(KeymapState *km, KeyBindType type,
                          const char *key, const char *label,
                          float nx, float ny);
bool sx_keymap_remove_binding(KeymapState *km, int idx);
void sx_keymap_reset_runtime(KeymapState *km);
int sx_keymap_release_all(KeymapState *km, ScrcpySession *sess);

/* Canonicalizes mouse button aliases (MOUSE_LEFT->LMB, etc.) and uppercases key names */
void sx_keymap_canonical_key(char *dst, size_t dst_size, const char *src);
bool sx_keymap_is_mouse_button(const char *key_name);

/* Computes normalized (x, y) touch target for current DPAD state */
bool sx_keymap_compute_dpad_pos(const KeymapState *km, const KeyBinding *b,
                                float *out_nx, float *out_ny);

/* Dispatch keyboard/mouse inputs into scrcpy/ADB control backend */
int sx_keymap_handle_key(KeymapState *km, ScrcpySession *sess,
                         const char *key_name, bool is_down);
int sx_keymap_handle_mouse_delta(KeymapState *km, ScrcpySession *sess,
                                 float dx, float dy);

#endif
