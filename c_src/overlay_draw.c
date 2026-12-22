#include "overlay_draw.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SX_SDL_BLENDMODE_BLEND 1
#define SX_TB_HEIGHT 34

typedef struct {
    char ch;
    uint8_t rows[7]; /* 5-bit rows (bit 4..0) */
} Glyph5x7;

static const Glyph5x7 kFont5x7[] = {
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'|', {0x04,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}},
    {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
    {',', {0x00,0x00,0x00,0x00,0x04,0x04,0x08}},
    {'?', {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
};

typedef struct {
    SxToolbarBtn id;
    const char *label;
    const char *short_label;
    uint8_t r, g, b;
} ToolbarDef;

static const ToolbarDef kToolbarBtns[] = {
    {TB_ADD_TAP,  "+TECLA",   "+KEY", 0, 168, 255},
    {TB_ADD_FIRE, "+DISPARO", "LMB",  235, 87, 87},
    {TB_ADD_ADS,  "+APUNTAR", "RMB",  242, 153, 74},
    {TB_ADD_AIM,  "+MIRA",    "AIM",  255, 110, 110},
    {TB_ADD_DPAD, "+WASD",    "WASD", 46, 204, 113},
    {TB_DELETE,   "BORRAR",   "DEL",  200, 65, 65},
    {TB_SAVE,     "GUARDAR",  "SAVE", 46, 160, 67},
};

static const uint8_t *find_glyph(char c) {
    char u = (char)toupper((unsigned char)c);
    size_t n = sizeof(kFont5x7) / sizeof(kFont5x7[0]);
    for (size_t i = 0; i < n; i++) {
        if (kFont5x7[i].ch == u) return kFont5x7[i].rows;
    }
    return NULL;
}

static int text_width_px(const char *s, int scale) {
    if (!s || !s[0]) return 0;
    return (int)strlen(s) * (6 * scale) - scale;
}

static void draw_text(const SxOverlayDrawApi *api, void *ren,
                      int x, int y, const char *s, int scale,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!s || !api->RenderFillRect) return;
    api->SetRenderDrawColor(ren, r, g, b, a);
    int cx = x;
    for (size_t i = 0; s[i]; i++) {
        const uint8_t *rows = find_glyph(s[i]);
        if (rows) {
            for (int ry = 0; ry < 7; ry++) {
                uint8_t bits = rows[ry];
                int rx = 0;
                while (rx < 5) {
                    if (bits & (1u << (4 - rx))) {
                        int run = 1;
                        while (rx + run < 5 && (bits & (1u << (4 - (rx + run))))) {
                            run++;
                        }
                        SxSdlRect px = {cx + rx * scale, y + ry * scale, run * scale, scale};
                        api->RenderFillRect(ren, &px);
                        rx += run;
                    } else {
                        rx++;
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

static void draw_filled_circle(const SxOverlayDrawApi *api, void *ren,
                               int cx, int cy, int r,
                               uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    if (!api->RenderDrawLine) return;
    api->SetRenderDrawColor(ren, cr, cg, cb, ca);
    for (int dy = -r; dy <= r; dy++) {
        int dx = (int)sqrtf((float)(r * r - dy * dy));
        api->RenderDrawLine(ren, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

static void draw_ring(const SxOverlayDrawApi *api, void *ren,
                      int cx, int cy, int r, int thickness,
                      uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    if (!api->RenderDrawLine) return;
    api->SetRenderDrawColor(ren, cr, cg, cb, ca);
    const int segs = 32;
    const float two_pi = 6.2831853f;
    for (int t = 0; t < thickness; t++) {
        int rr = r - t;
        if (rr <= 1) break;
        int prev_x = cx + rr;
        int prev_y = cy;
        for (int i = 1; i <= segs; i++) {
            float ang = (two_pi * (float)i) / (float)segs;
            int nx = cx + (int)lroundf(cosf(ang) * (float)rr);
            int ny = cy + (int)lroundf(sinf(ang) * (float)rr);
            api->RenderDrawLine(ren, prev_x, prev_y, nx, ny);
            prev_x = nx;
            prev_y = ny;
        }
    }
}

static void draw_label_pill(const SxOverlayDrawApi *api, void *ren,
                            int cx, int y, const char *txt, int scale,
                            uint8_t tr, uint8_t tg, uint8_t tb) {
    if (!txt || !txt[0]) return;
    int tw = text_width_px(txt, scale);
    int th = 7 * scale;
    SxSdlRect bg = {cx - tw / 2 - 4, y - 2, tw + 8, th + 4};
    api->SetRenderDrawColor(ren, 8, 12, 18, 215);
    api->RenderFillRect(ren, &bg);
    draw_text(api, ren, cx - tw / 2, y, txt, scale, tr, tg, tb, 255);
}

static int badge_radius_px(const KeyBinding *b, int min_dim) {
    if (b->type == BIND_DPAD) {
        int r = (int)(b->radius * (float)min_dim);
        if (r < 28) r = 28;
        if (r > 110) r = 110;
        return r;
    }
    if (b->type == BIND_AIM) return 26;
    if (strcmp(b->key, "LMB") == 0 || strcmp(b->key, "RMB") == 0) return 24;
    return 20;
}

static void compute_toolbar_rect(int idx, int cw, SxSdlRect *out) {
    int count = (int)(sizeof(kToolbarBtns) / sizeof(kToolbarBtns[0]));
    int gap = 4;
    int pad_x = 6;
    int usable = cw - pad_x * 2 - gap * (count - 1);
    int bw = usable / count;
    if (bw < 38) bw = 38;
    out->x = pad_x + idx * (bw + gap);
    out->y = 5;
    out->w = bw;
    out->h = 24;
}

void sx_overlay_init(SxOverlayState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->show_overlay = true;
    st->edit_mode = false;
    st->waiting_for_key = false;
    st->rebind_idx = -1;
    st->edit_tool = EDIT_TOOL_AUTO;
    st->selected_idx = -1;
    st->drag_idx = -1;
    st->last_click_idx = -1;
    st->show_fps = true;
}

SxToolbarBtn sx_overlay_hit_toolbar(int mx, int my, int cw, int ch) {
    (void)ch;
    if (my < 0 || my > SX_TB_HEIGHT) return TB_NONE;
    int count = (int)(sizeof(kToolbarBtns) / sizeof(kToolbarBtns[0]));
    for (int i = 0; i < count; i++) {
        SxSdlRect r;
        compute_toolbar_rect(i, cw, &r);
        if (mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h) {
            return kToolbarBtns[i].id;
        }
    }
    return TB_NONE;
}

int sx_overlay_hit_test(const KeymapState *km, int mx, int my, const SxSdlRect *vp) {
    if (!km || !vp || vp->w <= 0 || vp->h <= 0) return -1;
    int min_dim = (vp->w < vp->h) ? vp->w : vp->h;
    for (int i = km->count - 1; i >= 0; i--) {
        const KeyBinding *b = &km->bindings[i];
        int cx = vp->x + (int)lroundf(b->nx * (float)vp->w);
        int cy = vp->y + (int)lroundf(b->ny * (float)vp->h);
        int r = badge_radius_px(b, min_dim) + 4;
        int dx = mx - cx;
        int dy = my - cy;
        if (dx * dx + dy * dy <= r * r) {
            return i;
        }
    }
    return -1;
}

bool sx_overlay_hit_delete_badge(const KeymapState *km, int sel_idx, int mx, int my, const SxSdlRect *vp) {
    if (!km || !vp || sel_idx < 0 || sel_idx >= km->count || vp->w <= 0 || vp->h <= 0) return false;
    int min_dim = (vp->w < vp->h) ? vp->w : vp->h;
    const KeyBinding *b = &km->bindings[sel_idx];
    int cx = vp->x + (int)lroundf(b->nx * (float)vp->w);
    int cy = vp->y + (int)lroundf(b->ny * (float)vp->h);
    int r = badge_radius_px(b, min_dim);
    int bx = cx + (int)lroundf((float)r * 0.72f);
    int by = cy - (int)lroundf((float)r * 0.72f);
    int dx = mx - bx;
    int dy = my - by;
    return (dx * dx + dy * dy) <= (11 * 11);
}

bool sx_overlay_hit_dpad_resize(const KeymapState *km, int sel_idx, int mx, int my, const SxSdlRect *vp) {
    if (!km || !vp || sel_idx < 0 || sel_idx >= km->count || vp->w <= 0 || vp->h <= 0) return false;
    const KeyBinding *b = &km->bindings[sel_idx];
    if (b->type != BIND_DPAD) return false;
    int min_dim = (vp->w < vp->h) ? vp->w : vp->h;
    int cx = vp->x + (int)lroundf(b->nx * (float)vp->w);
    int cy = vp->y + (int)lroundf(b->ny * (float)vp->h);
    int r = badge_radius_px(b, min_dim);
    int hx = cx + (int)lroundf((float)r * 0.72f);
    int hy = cy + (int)lroundf((float)r * 0.72f);
    int dx = mx - hx;
    int dy = my - hy;
    return (dx * dx + dy * dy) <= (12 * 12);
}

static bool is_tool_active(SxEditTool tool, SxToolbarBtn btn) {
    return (tool == EDIT_TOOL_PLACE_TAP  && btn == TB_ADD_TAP)  ||
           (tool == EDIT_TOOL_PLACE_FIRE && btn == TB_ADD_FIRE) ||
           (tool == EDIT_TOOL_PLACE_ADS  && btn == TB_ADD_ADS)  ||
           (tool == EDIT_TOOL_PLACE_AIM  && btn == TB_ADD_AIM)  ||
           (tool == EDIT_TOOL_PLACE_DPAD && btn == TB_ADD_DPAD);
}

void sx_overlay_render(const SxOverlayDrawApi *api, void *ren,
                       const KeymapState *km, const SxOverlayState *st,
                       int cw, int ch, const SxSdlRect *vp, double now_ms) {
    if (!api || !ren || !km || !st || cw <= 0 || ch <= 0) return;
    if (!api->SetRenderDrawColor || !api->RenderFillRect || !api->RenderDrawLine) return;

    SxSdlRect full_vp = {0, 0, cw, ch};
    const SxSdlRect *v = (vp && vp->w > 0 && vp->h > 0) ? vp : &full_vp;

    if (api->SetRenderDrawBlendMode) {
        api->SetRenderDrawBlendMode(ren, SX_SDL_BLENDMODE_BLEND);
    }

    /* Touch feedback ripple on direct phone click/drag */
    if (st->has_ripple && now_ms < st->ripple_until_ms) {
        int rx = v->x + (int)lroundf(st->ripple_nx * (float)v->w);
        int ry = v->y + (int)lroundf(st->ripple_ny * (float)v->h);
        float frac = (float)((st->ripple_until_ms - now_ms) / 220.0);
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        int rr = 8 + (int)((1.0f - frac) * 18.0f);
        draw_ring(api, ren, rx, ry, rr, 2, 0, 220, 255, (uint8_t)(220.0f * frac));
        draw_filled_circle(api, ren, rx, ry, 4, 220, 250, 255, (uint8_t)(180.0f * frac));
    }

    /* Always show compact red warning banner if Xiaomi rejected INJECT_EVENTS */
    if (st->inject_blocked && !st->edit_mode) {
        SxSdlRect wb = {0, ch - 24, cw, 24};
        api->SetRenderDrawColor(ren, 145, 28, 28, 225);
        api->RenderFillRect(ren, &wb);
        const char *wmsg = "XIAOMI BLOQUEO TOQUE: ACTIVA DEPURACION USB (AJUSTES DE SEGURIDAD)";
        int wtw = text_width_px(wmsg, 1);
        draw_text(api, ren, (cw > wtw) ? (cw - wtw) / 2 : 6, ch - 15, wmsg, 1, 255, 235, 230, 255);
    }

    /* Live in-window FPS HUD badge (always visible when show_fps is enabled, even if keymap overlay is hidden) */
    if (st->show_fps && cw >= 180) {
        char line1[32];
        char line2[40];
        int shown_i = (int)(st->fps_shown + 0.5f);
        int real_i = (int)(st->fps_real + 0.5f);
        int fg_i = (st->fps_fg_eff >= 1) ? st->fps_fg_eff : 1;
        snprintf(line1, sizeof(line1), "%d FPS", shown_i);
        if (st->fps_turbo) {
            snprintf(line2, sizeof(line2), "REAL %d | %dX TURBO", real_i, fg_i);
        } else if (fg_i >= 2) {
            snprintf(line2, sizeof(line2), "REAL %d | %dX FG", real_i, fg_i);
        } else {
            snprintf(line2, sizeof(line2), "REAL %d | 1X NAT", real_i);
        }
        int w1 = text_width_px(line1, 2);
        int w2 = text_width_px(line2, 1);
        int bw = ((w1 > w2) ? w1 : w2) + 16;
        int bh = 32;
        int bx = cw - bw - 8;
        int by = st->edit_mode ? (SX_TB_HEIGHT + 26) : 26;

        uint8_t ar = 115, ag = 210, ab = 255;
        if (st->fps_real < 15.0f && st->fps_shown < 20.0f) {
            ar = 255; ag = 110; ab = 100;
        } else if (st->fps_turbo) {
            ar = 255; ag = 205; ab = 75;
        } else if (fg_i >= 2 && st->fps_shown >= st->fps_real * 1.45f) {
            ar = 90; ag = 255; ab = 140;
        }

        SxSdlRect fbg = {bx, by, bw, bh};
        api->SetRenderDrawColor(ren, 8, 12, 18, 210);
        api->RenderFillRect(ren, &fbg);
        if (api->RenderDrawRect) {
            api->SetRenderDrawColor(ren, ar, ag, ab, 220);
            api->RenderDrawRect(ren, &fbg);
        }
        draw_text(api, ren, bx + 8, by + 5, line1, 2, ar, ag, ab, 255);
        draw_text(api, ren, bx + 8, by + 22, line2, 1, 220, 232, 244, 245);
    }

    if (!st->show_overlay && !st->edit_mode && !st->waiting_for_key) {
        return;
    }

    int min_dim = (v->w < v->h) ? v->w : v->h;
    uint8_t fill_a = st->edit_mode ? 115 : 58;
    uint8_t ring_a = st->edit_mode ? 245 : 165;

    for (int i = 0; i < km->count; i++) {
        const KeyBinding *b = &km->bindings[i];
        int cx = v->x + (int)lroundf(b->nx * (float)v->w);
        int cy = v->y + (int)lroundf(b->ny * (float)v->h);
        int r = badge_radius_px(b, min_dim);
        bool is_sel = st->edit_mode && (i == st->selected_idx);

        if (b->type == BIND_DPAD) {
            bool act = km->dpad_touch_down;
            draw_filled_circle(api, ren, cx, cy, r,
                               act ? 46 : 22, act ? 190 : 120, act ? 95 : 70, fill_a);
            draw_ring(api, ren, cx, cy, r, is_sel ? 3 : 2,
                      is_sel ? 255 : 46, is_sel ? 209 : 204, is_sel ? 102 : 113,
                      (is_sel || act) ? 255 : ring_a);
            /* Cardinal arrows inside joystick */
            int ar = r - 9;
            api->SetRenderDrawColor(ren, 180, 245, 200, 210);
            api->RenderDrawLine(ren, cx, cy - ar, cx - 4, cy - ar + 5);
            api->RenderDrawLine(ren, cx, cy - ar, cx + 4, cy - ar + 5);
            api->RenderDrawLine(ren, cx, cy + ar, cx - 4, cy + ar - 5);
            api->RenderDrawLine(ren, cx, cy + ar, cx + 4, cy + ar - 5);
            api->RenderDrawLine(ren, cx - ar, cy, cx - ar + 5, cy - 4);
            api->RenderDrawLine(ren, cx - ar, cy, cx - ar + 5, cy + 4);
            api->RenderDrawLine(ren, cx + ar, cy, cx + ar - 5, cy - 4);
            api->RenderDrawLine(ren, cx + ar, cy, cx + ar - 5, cy + 4);
            char txt[32];
            snprintf(txt, sizeof(txt), "%s/%s/%s/%s", b->key_up, b->key_left, b->key_down, b->key_right);
            draw_label_pill(api, ren, cx, cy - 4, txt, 1, 230, 245, 235);

            /* Resize handle dot when selected */
            if (is_sel) {
                int hx = cx + (int)lroundf((float)r * 0.72f);
                int hy = cy + (int)lroundf((float)r * 0.72f);
                draw_filled_circle(api, ren, hx, hy, 7, 255, 209, 102, 245);
                draw_ring(api, ren, hx, hy, 7, 1, 20, 24, 30, 255);
            }
        } else if (b->type == BIND_AIM) {
            bool act = km->aim_engaged;
            draw_filled_circle(api, ren, cx, cy, r,
                               act ? 220 : 175, act ? 75 : 58, act ? 75 : 58, act ? 110 : fill_a);
            draw_ring(api, ren, cx, cy, r, is_sel ? 3 : 2,
                      is_sel ? 255 : 255, is_sel ? 209 : 123, is_sel ? 102 : 114,
                      (is_sel || act) ? 255 : ring_a);
            api->SetRenderDrawColor(ren, 255, 195, 185, 240);
            api->RenderDrawLine(ren, cx - 15, cy, cx - 5, cy);
            api->RenderDrawLine(ren, cx + 5, cy, cx + 15, cy);
            api->RenderDrawLine(ren, cx, cy - 15, cx, cy - 5);
            api->RenderDrawLine(ren, cx, cy + 5, cx, cy + 15);
            char txt[48];
            if (st->edit_mode) {
                snprintf(txt, sizeof(txt), "AIM(%s) %.1fX", b->key[0] ? b->key : "TAB",
                         b->sensitivity > 0.0f ? b->sensitivity : 1.35f);
            } else {
                snprintf(txt, sizeof(txt), "AIM(%s)", b->key[0] ? b->key : "TAB");
            }
            draw_label_pill(api, ren, cx, cy + r + 3, txt, 1, 255, 200, 190);
        } else {
            bool is_fire = (strcmp(b->key, "LMB") == 0);
            bool is_ads = (strcmp(b->key, "RMB") == 0);
            bool act = b->active;
            uint8_t br = is_fire ? 235 : (is_ads ? 242 : 0);
            uint8_t bg = is_fire ? 80  : (is_ads ? 153 : 168);
            uint8_t bb = is_fire ? 80  : (is_ads ? 74  : 255);

            draw_filled_circle(api, ren, cx, cy, r,
                               act ? 255 : br, act ? 255 : bg, act ? 255 : bb,
                               act ? 165 : (uint8_t)(fill_a + 18));
            draw_ring(api, ren, cx, cy, r, (is_sel || act) ? 3 : 2,
                      is_sel ? 255 : br, is_sel ? 209 : bg, is_sel ? 102 : bb, 255);

            if (is_fire) {
                /* Small crosshair ticks inside LMB fire badge */
                api->SetRenderDrawColor(ren, 255, 225, 225, 210);
                api->RenderDrawLine(ren, cx, cy - r + 2, cx, cy - r + 7);
                api->RenderDrawLine(ren, cx, cy + r - 7, cx, cy + r - 2);
                api->RenderDrawLine(ren, cx - r + 2, cy, cx - r + 7, cy);
                api->RenderDrawLine(ren, cx + r - 7, cy, cx + r - 2, cy);
            } else if (is_ads) {
                /* Inner scope ring inside RMB ADS badge */
                draw_ring(api, ren, cx, cy, r - 6, 1, 255, 235, 200, 190);
            }

            int kscale = (strlen(b->key) <= 2) ? 2 : 1;
            int kw = text_width_px(b->key, kscale);
            int kh = 7 * kscale;
            draw_text(api, ren, cx - kw / 2, cy - kh / 2, b->key, kscale,
                      act ? 12 : 250, act ? 16 : 252, act ? 22 : 255, 255);

            if (st->edit_mode) {
                const char *lbl = is_fire ? "DISPARO" : (is_ads ? "APUNTAR" : b->label);
                if (lbl && lbl[0] && strcmp(lbl, b->key) != 0) {
                    draw_label_pill(api, ren, cx, cy + r + 3, lbl, 1, 215, 228, 240);
                }
            }
        }

        /* Clickable X delete dot on top-right of selected badge */
        if (is_sel) {
            int bx = cx + (int)lroundf((float)r * 0.72f);
            int by = cy - (int)lroundf((float)r * 0.72f);
            draw_filled_circle(api, ren, bx, by, 8, 230, 55, 55, 245);
            draw_text(api, ren, bx - 2, by - 3, "X", 1, 255, 255, 255, 255);
        }
    }

    /* Pulsing amber crosshair while waiting for key/mouse press */
    if (st->waiting_for_key) {
        int px = v->x + (int)lroundf(st->pending_nx * (float)v->w);
        int py = v->y + (int)lroundf(st->pending_ny * (float)v->h);
        draw_filled_circle(api, ren, px, py, 24, 255, 175, 0, 125);
        draw_ring(api, ren, px, py, 24, 3, 255, 225, 95, 255);
        draw_label_pill(api, ren, px, py - 4, "?", 2, 255, 250, 210);
        draw_label_pill(api, ren, px, py + 28, "PULSA TECLA...", 1, 255, 220, 120);
    }

    if (st->edit_mode) {
        /* Floating clickable toolbar background */
        SxSdlRect tb_bg = {0, 0, cw, SX_TB_HEIGHT};
        api->SetRenderDrawColor(ren, 12, 17, 24, 235);
        api->RenderFillRect(ren, &tb_bg);
        api->SetRenderDrawColor(ren, 55, 72, 96, 255);
        api->RenderDrawLine(ren, 0, SX_TB_HEIGHT, cw, SX_TB_HEIGHT);

        int count = (int)(sizeof(kToolbarBtns) / sizeof(kToolbarBtns[0]));
        bool use_short = (cw < 540);
        for (int i = 0; i < count; i++) {
            const ToolbarDef *def = &kToolbarBtns[i];
            SxSdlRect r;
            compute_toolbar_rect(i, cw, &r);
            bool active = is_tool_active(st->edit_tool, def->id);
            api->SetRenderDrawColor(ren,
                                    active ? def->r : 28,
                                    active ? def->g : 36,
                                    active ? def->b : 48,
                                    active ? 235 : 230);
            api->RenderFillRect(ren, &r);
            if (api->RenderDrawRect) {
                api->SetRenderDrawColor(ren, def->r, def->g, def->b, 255);
                api->RenderDrawRect(ren, &r);
            }
            const char *txt = use_short ? def->short_label : def->label;
            int tw = text_width_px(txt, 1);
            draw_text(api, ren, r.x + (r.w - tw) / 2, r.y + 8, txt, 1,
                      active ? 12 : 240, active ? 16 : 245, active ? 20 : 250, 255);
        }

        /* Slim instruction sub-bar */
        SxSdlRect sb = {0, SX_TB_HEIGHT + 1, cw, 20};
        api->SetRenderDrawColor(ren, st->waiting_for_key ? 95 : 18, st->waiting_for_key ? 58 : 34, st->waiting_for_key ? 8 : 58, 210);
        api->RenderFillRect(ren, &sb);
        const char *hint = "CLICK VACIO: +TECLA | ARRASTRA | RUEDA EN AIM: SENS | F2: SALIR";
        uint8_t hr = 215, hg = 230, hb = 248;
        if (st->waiting_for_key) {
            hint = "PULSA TECLA O BOTON DE RATON (ESC CANCELAR)";
            hr = 255; hg = 225; hb = 120;
        } else if (st->toast[0] && now_ms < st->toast_until_ms) {
            hint = st->toast;
            hr = 135; hg = 255; hb = 175;
        } else if (st->edit_tool == EDIT_TOOL_PLACE_FIRE) {
            hint = "CLICK EN EL BOTON DE DISPARO -> ASIGNAR LMB";
            hr = 255; hg = 175; hb = 170;
        } else if (st->edit_tool == EDIT_TOOL_PLACE_ADS) {
            hint = "CLICK EN EL BOTON DE APUNTAR/MIRA -> ASIGNAR RMB";
            hr = 255; hg = 205; hb = 145;
        } else if (st->edit_tool == EDIT_TOOL_PLACE_AIM) {
            hint = "CLICK EN ZONA LIBRE DE CAMARA -> MIRA 360 (TAB)";
            hr = 255; hg = 175; hb = 165;
        } else if (st->edit_tool == EDIT_TOOL_PLACE_DPAD) {
            hint = "CLICK EN EL JOYSTICK DEL JUEGO -> WASD";
            hr = 150; hg = 250; hb = 185;
        }
        int hw = text_width_px(hint, 1);
        draw_text(api, ren, (cw > hw) ? (cw - hw) / 2 : 6, SX_TB_HEIGHT + 7, hint, 1, hr, hg, hb, 255);
    } else {
        /* Unobtrusive top status bar in Play Mode */
        SxSdlRect bar = {0, 0, cw, 20};
        api->SetRenderDrawColor(ren, 10, 14, 22, 145);
        api->RenderFillRect(ren, &bar);
        const char *msg = NULL;
        uint8_t mr = 210, mg = 225, mb = 240;
        if (st->toast[0] && now_ms < st->toast_until_ms) {
            msg = st->toast;
            mr = 135; mg = 255; mb = 175;
        } else if (km->aim_engaged) {
            msg = "AIM ACTIVO: LMB DISPARO | RMB APUNTAR | TAB/ESC SOLTAR";
            mr = 255; mg = 175; mb = 165;
        } else if (km->count == 0) {
            msg = "SIN TECLAS: PULSA F2 O CARGA 'PRESET CODM' EN EL LAUNCHER";
            mr = 255; mg = 220; mb = 120;
        } else {
            msg = "CLICK: TOCAR | TAB: AIM+LMB/RMB | F1: MAPA | F2: EDITAR";
        }
        int tw = text_width_px(msg, 1);
        draw_text(api, ren, (cw > tw) ? (cw - tw) / 2 : 6, 6, msg, 1, mr, mg, mb, 255);
    }
}
