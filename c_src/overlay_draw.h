#ifndef SCRCPY_XESS_OVERLAY_DRAW_H
#define SCRCPY_XESS_OVERLAY_DRAW_H

#include "keymapper.h"

typedef struct {
    int x, y, w, h;
} SxSdlRect;

typedef enum {
    EDIT_TOOL_AUTO = 0,       /* Drag existing, click empty -> drop ? & wait for key */
    EDIT_TOOL_PLACE_TAP = 1,  /* Click anywhere -> drop ? & wait for key */
    EDIT_TOOL_PLACE_FIRE = 2, /* Click anywhere -> place LMB Disparar */
    EDIT_TOOL_PLACE_ADS = 3,  /* Click anywhere -> place RMB Apuntar */
    EDIT_TOOL_PLACE_AIM = 4,  /* Click anywhere -> place/move AIM 360 (TAB) */
    EDIT_TOOL_PLACE_DPAD = 5  /* Click anywhere -> place/move WASD joystick */
} SxEditTool;

typedef enum {
    TB_NONE = 0,
    TB_ADD_TAP = 1,
    TB_ADD_FIRE = 2,
    TB_ADD_ADS = 3,
    TB_ADD_AIM = 4,
    TB_ADD_DPAD = 5,
    TB_DELETE = 6,
    TB_SAVE = 7
} SxToolbarBtn;

typedef struct {
    int (*SetRenderDrawBlendMode)(void *ren, int mode);
    int (*SetRenderDrawColor)(void *ren, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
    int (*RenderFillRect)(void *ren, const SxSdlRect *rect);
    int (*RenderDrawRect)(void *ren, const SxSdlRect *rect);
    int (*RenderDrawLine)(void *ren, int x1, int y1, int x2, int y2);
} SxOverlayDrawApi;

typedef struct {
    bool show_overlay;
    bool edit_mode;
    bool waiting_for_key;
    int rebind_idx; /* >=0 if rebinding existing badge, -1 if creating new tap */
    SxEditTool edit_tool;
    int selected_idx;
    int drag_idx;
    bool resizing_dpad;
    float pending_nx;
    float pending_ny;
    double last_click_ms;
    int last_click_idx;
    /* Touch feedback ripple in normalized [0..1] screen coords */
    bool has_ripple;
    float ripple_nx;
    float ripple_ny;
    double ripple_until_ms;
    /* Brief status toast */
    char toast[128];
    double toast_until_ms;
    /* Warning indicator when Xiaomi blocks INJECT_EVENTS */
    bool inject_blocked;
    /* Live in-window FPS HUD (updated at ~4Hz using true SDL_RenderPresent counts) */
    bool show_fps;
    float fps_real;
    float fps_shown;
    int fps_fg_eff;
    bool fps_turbo;
    float fps_frame_ms;
} SxOverlayState;

void sx_overlay_init(SxOverlayState *st);
int sx_overlay_hit_test(const KeymapState *km, int mx, int my, const SxSdlRect *vp);
bool sx_overlay_hit_delete_badge(const KeymapState *km, int sel_idx, int mx, int my, const SxSdlRect *vp);
bool sx_overlay_hit_dpad_resize(const KeymapState *km, int sel_idx, int mx, int my, const SxSdlRect *vp);
SxToolbarBtn sx_overlay_hit_toolbar(int mx, int my, int cw, int ch);
void sx_overlay_render(const SxOverlayDrawApi *api, void *ren,
                       const KeymapState *km, const SxOverlayState *st,
                       int cw, int ch, const SxSdlRect *vp, double now_ms);

#endif
