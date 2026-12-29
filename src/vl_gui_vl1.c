#include "vl_gui.h"
#include "vl_gfx.h"
#include "vl_vl1_panel_hw.h"

#include <commdlg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define VL1_SHOW_MODULE_SUFFIX 0

#define PANEL_W 1200
#define PANEL_H 330
#define PERF_Y  338
#define PERF_H  98
#define BAR_Y   444
#define BAR_H   26
#define DOCK_H  148
#define WIN_W   PANEL_W
#define WIN_H   (PANEL_H + DOCK_H)

#define DRAWER_H 32

#define LCD_X 300
#define LCD_Y 64
#define LCD_W 504
#define LCD_H 148
#define LCD_COLS 240
#define LCD_ROWS 64

#define PIANO_X 346
#define PIANO_Y PERF_Y
#define PIANO_W 842
#define PIANO_H PERF_H
#define PIANO_FIRST_NOTE 36
#define PIANO_OCTAVES 5
#define PIANO_WHITES (PIANO_OCTAVES * 7 + 1)

#define COL_DOCK_BG       vl_rgb(20, 22, 26)
#define COL_SILK_PRI      vl_rgb(228, 230, 235)
#define COL_SILK_SEC      vl_rgb(156, 163, 175)
#define COL_GOLD          vl_rgb(212, 175, 90)
#define COL_RED_TEXT      vl_rgb(235, 86, 78)
#define COL_RED_TEXT_HOV  vl_rgb(255, 118, 108)

typedef struct {
    const char *name;
    uint32_t glass_c, glass_m, glass_e;
    uint32_t lit_rgb, unlit_rgb, shadow_rgb;
    int unlit_alpha;
} LcdTheme;

static const LcdTheme LCD_THEMES[3] = {
    { "Ice-Green",  0xFFC4E8D2u, 0xFFA6D4BAu, 0xFF84B89Cu, 0xFF12261Du, 0xFF163024u, 0xFF10221Au, 30 },
    { "Blue-White", 0xFF2266CEu, 0xFF184EAEu, 0xFF103886u, 0xFFEBF5FFu, 0xFFD2E8FFu, 0xFF081636u, 24 },
    { "Amber",      0xFFF4B834u, 0xFFE09C20u, 0xFFBC7A12u, 0xFF2B1803u, 0xFF382006u, 0xFF241404u, 28 },
};

typedef enum {
    BTN_STYLE_MODE_GREEN,
    BTN_STYLE_MODE_RED,
    BTN_STYLE_SOFT,
    BTN_STYLE_RED_TEXT,
    BTN_STYLE_PILL,
    BTN_STYLE_TRI_UP,
    BTN_STYLE_TRI_DOWN,
    BTN_STYLE_TRI_LEFT,
    BTN_STYLE_TRI_RIGHT,
    BTN_STYLE_MINI_LED
} BtnStyle;

typedef struct {
    int x, y, w, h;
    Vl1Button code;
    BtnStyle style;
    const char *label;
    const char *sub;
    bool down;
    bool hovered;
    bool led_on;
} UiButton;

typedef enum {
    DRAG_NONE = 0,
    DRAG_VOL,
    DRAG_CONTRAST,
    DRAG_DIAL,
    DRAG_PB,
    DRAG_MW1,
    DRAG_MW2,
    DRAG_BREATH,
    DRAG_CS1,
    DRAG_CS2,
    DRAG_PIANO
} DragTarget;

typedef struct {
    VlEngine *eng;
    Vl1PanelState *ps;
    VlGfx gfx;

    HFONT font_name;
    HFONT font_b11;
    HFONT font_b10;
    HFONT font_b9;
    HFONT font_b8;
    HFONT font_r10;
    HFONT font_r8;

    bool powered_on;
    bool phones_muted;
    bool drawer_open;
    float saved_vol;
    float vol_norm;
    float contrast_norm;
    double dial_angle;
    int dial_last_y;
    double dial_accum;
    int theme_idx;

    int pb_val, mw1_val, mw2_val, breath_val, cs1_val, cs2_val;
    int active_note;
    bool auto_breath;

    DragTarget drag;
    int drag_start_y;
    float drag_start_val;
    int hover_x, hover_y;

    UiButton btns[48];
    int btn_count;

    uint8_t lcd_pixels[LCD_COLS * LCD_ROWS];
    bool has_lcd;

    const char *screenshot_path;
    double screenshot_sec;
    DWORD start_tick;
    bool screenshot_done;
    bool screenshot_ok;

    bool running;
} Vl1Gui;

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static int cur_win_h(const Vl1Gui *ui) { return WIN_H + (ui->drawer_open ? DRAWER_H : 0); }
static int perf_y(const Vl1Gui *ui) { return PERF_Y + (ui->drawer_open ? DRAWER_H : 0); }
static int bar_y(const Vl1Gui *ui) { return BAR_Y + (ui->drawer_open ? DRAWER_H : 0); }

static bool pt_in(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void add_btn(Vl1Gui *ui, int x, int y, int w, int h, Vl1Button code, BtnStyle style,
                    const char *label, const char *sub) {
    if (ui->btn_count >= 48) return;
    UiButton *b = &ui->btns[ui->btn_count++];
    memset(b, 0, sizeof(*b));
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->code = code; b->style = style;
    b->label = label; b->sub = sub;
}

static void init_buttons(Vl1Gui *ui) {
    ui->btn_count = 0;

    /* F1-F8 soft keys aligned under 240x64 LCD */
    static const char *f_lbls[8] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8" };
    for (int i = 0; i < 8; i++) {
        add_btn(ui, 316 + i * 60, 232, 52, 26, (Vl1Button)(VL1_BTN_F1 + i), BTN_STYLE_SOFT, f_lbls[i], NULL);
    }

    add_btn(ui, 858, 44, 78, 36, VL1_BTN_PLAY,    BTN_STYLE_MODE_GREEN, "PLAY",    NULL);
    add_btn(ui, 950, 44, 78, 36, VL1_BTN_EDIT,    BTN_STYLE_MODE_RED,   "EDIT",    "COMPARE");
    add_btn(ui, 1042, 44, 78, 36, VL1_BTN_UTILITY, BTN_STYLE_MODE_GREEN, "UTILITY", NULL);

    add_btn(ui, 142, 178, 52, 24, VL1_BTN_COPY,  BTN_STYLE_RED_TEXT, "COPY",  NULL);
    add_btn(ui, 202, 178, 52, 24, VL1_BTN_STORE, BTN_STYLE_RED_TEXT, "STORE", NULL);

    add_btn(ui, 888,  214, 48, 22, VL1_BTN_DEC_NO,      BTN_STYLE_PILL,      NULL, NULL);
    add_btn(ui, 970,  211, 38, 32, VL1_BTN_UP,          BTN_STYLE_TRI_UP,    NULL, NULL);
    add_btn(ui, 1042, 214, 48, 22, VL1_BTN_INC_YES,     BTN_STYLE_PILL,      NULL, NULL);
    add_btn(ui, 930,  239, 32, 36, VL1_BTN_LEFT,        BTN_STYLE_TRI_LEFT,  NULL, NULL);
    add_btn(ui, 1016, 239, 32, 36, VL1_BTN_RIGHT,       BTN_STYLE_TRI_RIGHT, NULL, NULL);
    add_btn(ui, 888,  276, 48, 22, VL1_BTN_EXIT,        BTN_STYLE_PILL,      NULL, NULL);
    add_btn(ui, 970,  270, 38, 32, VL1_BTN_DOWN,        BTN_STYLE_TRI_DOWN,  NULL, NULL);
    add_btn(ui, 1042, 276, 48, 22, VL1_BTN_ENTER_SOUND, BTN_STYLE_PILL,      NULL, NULL);

    int dy = PANEL_H + 4;
    add_btn(ui, 42, dy, 28, 24, VL1_BTN_OCTAVE_DOWN, BTN_STYLE_MINI_LED, "-", NULL);
    add_btn(ui, 74, dy, 28, 24, VL1_BTN_OCTAVE_UP,   BTN_STYLE_MINI_LED, "+", NULL);

    static const Vl1Button bank_codes[8] = {
        VL1_BTN_BANK_1, VL1_BTN_BANK_2, VL1_BTN_BANK_3, VL1_BTN_BANK_4,
        VL1_BTN_BANK_5, VL1_BTN_BANK_6, VL1_BTN_BANK_7, VL1_BTN_BANK_8
    };
    static const char *bank_lbls[8] = { "A", "B", "C", "D", "E", "F", "G", "H" };
    for (int i = 0; i < 8; i++) {
        add_btn(ui, 152 + i * 36, dy, 32, 24, bank_codes[i], BTN_STYLE_MINI_LED, bank_lbls[i], NULL);
    }

    static const Vl1Button voice_codes[16] = {
        VL1_BTN_VOICE_1, VL1_BTN_VOICE_2, VL1_BTN_VOICE_3, VL1_BTN_VOICE_4,
        VL1_BTN_VOICE_5, VL1_BTN_VOICE_6, VL1_BTN_VOICE_7, VL1_BTN_VOICE_8,
        VL1_BTN_VOICE_9, VL1_BTN_VOICE_10, VL1_BTN_VOICE_11, VL1_BTN_VOICE_12,
        VL1_BTN_VOICE_13, VL1_BTN_VOICE_14, VL1_BTN_VOICE_15, VL1_BTN_VOICE_16
    };
    static const char *voice_lbls[16] = {
        "1","2","3","4","5","6","7","8","9","10","11","12","13","14","15","16"
    };
    for (int i = 0; i < 16; i++) {
        add_btn(ui, 496 + i * 38, dy, 34, 24, voice_codes[i], BTN_STYLE_MINI_LED, voice_lbls[i], NULL);
    }
}

static bool is_drawer_btn(int idx) { return idx >= 21; }

static void draw_triangle_btn(VlGfx *g, const UiButton *b) {
    float x = (float)b->x, y = (float)b->y, w = (float)b->w, h = (float)b->h;
    float dy = b->down ? 1.0f : 0.0f;
    float pts[6];
    float pad = 2.5f;
    if (b->style == BTN_STYLE_TRI_UP) {
        pts[0] = x + w * 0.5f; pts[1] = y + pad + dy;
        pts[2] = x + w - pad;  pts[3] = y + h - pad + dy;
        pts[4] = x + pad;      pts[5] = y + h - pad + dy;
    } else if (b->style == BTN_STYLE_TRI_DOWN) {
        pts[0] = x + pad;      pts[1] = y + pad + dy;
        pts[2] = x + w - pad;  pts[3] = y + pad + dy;
        pts[4] = x + w * 0.5f; pts[5] = y + h - pad + dy;
    } else if (b->style == BTN_STYLE_TRI_LEFT) {
        pts[0] = x + pad;      pts[1] = y + h * 0.5f + dy;
        pts[2] = x + w - pad;  pts[3] = y + pad + dy;
        pts[4] = x + w - pad;  pts[5] = y + h - pad + dy;
    } else {
        pts[0] = x + w - pad;  pts[1] = y + h * 0.5f + dy;
        pts[2] = x + pad;      pts[3] = y + pad + dy;
        pts[4] = x + pad;      pts[5] = y + h - pad + dy;
    }
    if (!b->down) {
        float sh[6] = { pts[0], pts[1] + 2.0f, pts[2], pts[3] + 2.0f, pts[4], pts[5] + 2.0f };
        vl_gfx_fill_polygon(g, sh, 3, vl_rgba(4, 5, 7, 210));
    }
    uint32_t top = b->down ? vl_rgb(34, 37, 43) : (b->hovered ? vl_rgb(78, 82, 92) : vl_rgb(60, 64, 72));
    uint32_t bot = b->down ? vl_rgb(20, 22, 26) : vl_rgb(30, 33, 39);
    vl_gfx_fill_polygon_vgrad(g, pts, 3, top, bot);
    vl_gfx_draw_polygon_aa(g, pts, 3, 1.0f, b->hovered ? vl_rgba(140, 148, 162, 160) : vl_rgba(255, 255, 255, 36));
}

static void draw_ui_button(Vl1Gui *ui, const UiButton *b) {
    VlGfx *g = &ui->gfx;
    if (b->style == BTN_STYLE_TRI_UP || b->style == BTN_STYLE_TRI_DOWN ||
        b->style == BTN_STYLE_TRI_LEFT || b->style == BTN_STYLE_TRI_RIGHT) {
        draw_triangle_btn(g, b);
        return;
    }

    float x = (float)b->x, y = (float)b->y, w = (float)b->w, h = (float)b->h;
    float dy = b->down ? 1.0f : 0.0f;
    float corner = (b->style == BTN_STYLE_PILL) ? 8.0f : 5.0f;
    float cap_r  = (b->style == BTN_STYLE_PILL) ? 6.5f : 3.8f;

    vl_gfx_fill_round_rect(g, x, y, w, h, corner, vl_rgb(10, 11, 13));
    uint32_t rim = (b->style == BTN_STYLE_MINI_LED && b->led_on)
        ? vl_rgba(128, 226, 86, 200)
        : (b->hovered ? vl_rgb(98, 104, 116) : vl_rgb(54, 58, 66));
    vl_gfx_draw_round_rect(g, x, y, w, h, corner, 0.9f, rim);

    if (!b->down) {
        vl_gfx_fill_round_rect(g, x + 2.0f, y + 3.4f, w - 4.0f, h - 4.2f, cap_r, vl_rgba(5, 6, 8, 210));
    }

    uint32_t top, bot;
    if (b->style == BTN_STYLE_MINI_LED && b->led_on) {
        top = b->down ? vl_rgb(38, 66, 32) : vl_rgb(46, 78, 38);
        bot = vl_rgb(26, 46, 22);
    } else {
        top = b->down ? vl_rgb(34, 37, 43) : (b->hovered ? vl_rgb(74, 78, 88) : vl_rgb(58, 62, 70));
        bot = b->down ? vl_rgb(22, 24, 28) : vl_rgb(31, 34, 40);
    }
    vl_gfx_fill_round_rect_vgrad(g, x + 2.0f, y + 1.8f + dy, w - 4.0f, h - 4.2f, cap_r, top, bot);
    vl_gfx_fill_rect(g, b->x + 5, (int)(b->y + 2.5f + dy), b->w - 10, 1, vl_rgba(255, 255, 255, b->down ? 16 : 38));

    if (b->style == BTN_STYLE_MODE_GREEN || b->style == BTN_STYLE_MODE_RED) {
        bool is_red = (b->style == BTN_STYLE_MODE_RED);
        float lw = 20.0f, lh = 4.2f;
        float lx = x + (w - lw) * 0.5f;
        float ly = y + 6.0f + dy;
        if (b->led_on) {
            uint32_t glow_rgb = is_red ? vl_rgb(255, 76, 48) : vl_rgb(92, 232, 48);
            vl_gfx_glow_circle(g, x + w * 0.5f, ly + lh * 0.5f, 18.0f, glow_rgb, 145);
            uint32_t c0 = is_red ? vl_rgb(255, 175, 132) : vl_rgb(195, 255, 110);
            uint32_t c1 = is_red ? vl_rgb(255, 76, 48)   : vl_rgb(92, 232, 48);
            vl_gfx_fill_round_rect_vgrad(g, lx, ly, lw, lh, 2.0f, c0, c1);
        } else {
            vl_gfx_fill_round_rect(g, lx, ly, lw, lh, 2.0f, is_red ? vl_rgb(58, 32, 30) : vl_rgb(34, 52, 36));
        }
        if (b->label) {
            uint32_t tc = b->led_on ? vl_rgb(246, 248, 252) : vl_rgb(216, 220, 228);
            int ty = b->sub ? (b->y + 13 + (int)dy) : (b->y + 16 + (int)dy);
            vl_gfx_draw_text_centered(g, ui->font_b10, b->label, b->x + b->w / 2, ty, tc);
        }
        if (b->sub) {
            vl_gfx_draw_text_centered(g, ui->font_r8, b->sub, b->x + b->w / 2, b->y + 23 + (int)dy, vl_rgb(162, 168, 180));
        }
        return;
    }

    if (b->style == BTN_STYLE_MINI_LED) {
        vl_gfx_fill_circle(g, x + w - 6.0f, y + 6.0f + dy, 2.0f, b->led_on ? vl_rgb(160, 255, 92) : vl_rgb(36, 42, 38));
    }

    if (b->label && *b->label) {
        uint32_t fg = (b->style == BTN_STYLE_RED_TEXT)
            ? (b->hovered ? COL_RED_TEXT_HOV : COL_RED_TEXT)
            : (b->style == BTN_STYLE_MINI_LED && b->led_on ? vl_rgb(214, 255, 168) : vl_rgb(224, 228, 236));
        vl_gfx_draw_text_box_centered(g, ui->font_b9, b->label, b->x, b->y + (int)dy, b->w, b->h, fg);
    }
}

static void draw_knob(VlGfx *g, float cx, float cy, float r, float norm, bool compact, bool active) {
    float min_deg = -135.0f, max_deg = 135.0f;
    int ticks = compact ? 8 : 10;
    for (int i = 0; i <= ticks; i++) {
        float t = (float)i / (float)ticks;
        float rad = (min_deg + t * (max_deg - min_deg) - 90.0f) * (float)(M_PI / 180.0);
        float r1 = r + (compact ? 3.4f : 5.2f);
        float r2 = r + (compact ? ((i == 0 || i == ticks) ? 6.2f : 5.0f)
                                : ((i == 0 || i == ticks / 2 || i == ticks) ? 9.2f : 7.2f));
        uint32_t tc = (t <= norm + 0.001f && active)
            ? COL_GOLD
            : vl_rgba(176, 182, 192, (i == 0 || i == ticks) ? 210 : 130);
        vl_gfx_draw_line_aa(g, cx + cosf(rad) * r1, cy + sinf(rad) * r1,
                            cx + cosf(rad) * r2, cy + sinf(rad) * r2,
                            (i == 0 || i == ticks) ? 1.4f : 0.95f, tc);
    }
    vl_gfx_fill_circle(g, cx, cy + 1.0f, r + 2.2f, vl_rgba(8, 9, 11, 215));
    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx - r * 0.25f, cy - r * 0.30f,
                             active ? vl_rgb(78, 82, 90) : vl_rgb(60, 64, 72),
                             vl_rgb(16, 18, 22));
    vl_gfx_draw_circle(g, cx, cy, r, 1.0f, vl_rgb(10, 11, 13));

    float ir = r - (compact ? 2.6f : 3.6f);
    float rad = (min_deg + norm * (max_deg - min_deg) - 90.0f) * (float)(M_PI / 180.0);
    vl_gfx_draw_line_aa(g, cx + cosf(rad) * (ir * 0.25f), cy + sinf(rad) * (ir * 0.25f),
                        cx + cosf(rad) * (ir - 1.1f), cy + sinf(rad) * (ir - 1.1f),
                        compact ? 1.8f : 2.3f, active ? vl_rgb(242, 224, 168) : vl_rgb(235, 237, 242));
}

static void draw_data_dial(Vl1Gui *ui, float cx, float cy) {
    VlGfx *g = &ui->gfx;
    float r = 36.0f;
    vl_gfx_fill_circle(g, cx, cy, r + 4.5f, vl_rgb(10, 11, 13));
    vl_gfx_draw_circle(g, cx, cy, r + 4.0f, 1.0f,
                       ui->drag == DRAG_DIAL ? vl_rgba(212, 175, 90, 130) : vl_rgba(74, 78, 86, 115));
    vl_gfx_fill_circle(g, cx + 0.8f, cy + 3.5f, r, vl_rgba(4, 5, 6, 220));
    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx - r * 0.25f, cy - r * 0.30f,
                             ui->drag == DRAG_DIAL ? vl_rgb(72, 76, 86) : vl_rgb(58, 62, 70),
                             vl_rgb(22, 24, 29));
    vl_gfx_draw_circle(g, cx, cy, r - 2.6f, 0.85f, vl_rgba(255, 255, 255, 24));

    float orbit = (r - 2.6f) * 0.54f;
    float dx = cx + (float)cos(ui->dial_angle) * orbit;
    float dy = cy + (float)sin(ui->dial_angle) * orbit;
    vl_gfx_fill_circle_rgrad(g, dx, dy, 9.5f, dx + 2.6f, dy + 2.8f, vl_rgb(74, 78, 88), vl_rgb(9, 10, 13));
    vl_gfx_fill_ellipse_rgrad(g, dx - 4.0f, dy - 4.6f, 5.2f, 3.3f,
                              vl_rgba(255, 255, 255, 65), vl_rgba(255, 255, 255, 0));
    vl_gfx_draw_circle(g, dx, dy, 9.5f, 0.85f, vl_rgba(255, 255, 255, 30));
}

static void draw_lcd(Vl1Gui *ui) {
    VlGfx *g = &ui->gfx;
    vl_gfx_fill_round_rect(g, (float)(LCD_X - 3), (float)(LCD_Y - 3), (float)(LCD_W + 6), (float)(LCD_H + 6), 5.0f, vl_rgb(6, 7, 8));
    vl_gfx_draw_round_rect(g, (float)(LCD_X - 3), (float)(LCD_Y - 3), (float)(LCD_W + 6), (float)(LCD_H + 6), 5.0f, 1.0f, vl_rgba(64, 68, 76, 150));

    if (!ui->powered_on) {
        vl_gfx_fill_rect_vgrad(g, LCD_X + 2, LCD_Y + 2, LCD_W - 4, LCD_H - 4, vl_rgb(24, 28, 26), vl_rgb(16, 19, 18));
        return;
    }

    const LcdTheme *t = &LCD_THEMES[ui->theme_idx % 3];
    vl_gfx_fill_rect_vgrad(g, LCD_X + 1, LCD_Y + 1, LCD_W - 2, LCD_H - 2, t->glass_c, t->glass_e);
    vl_gfx_fill_rect_vgrad(g, LCD_X + 1, LCD_Y + 1, LCD_W - 2, 10,
                           vl_rgba((t->shadow_rgb >> 16) & 255, (t->shadow_rgb >> 8) & 255, t->shadow_rgb & 255, 95),
                           vl_rgba(0, 0, 0, 0));

    float contrast = clampf(ui->contrast_norm, 0.0f, 1.0f);
    int lit_a = clampi((int)(95 + contrast * 160), 45, 255);
    int ghost_a = clampi((int)(t->unlit_alpha * (0.35f + contrast * 0.95f)), 6, 85);
    uint32_t lit_c = (t->lit_rgb & 0x00FFFFFFu) | ((uint32_t)lit_a << 24);
    uint32_t unlit_c = (t->unlit_rgb & 0x00FFFFFFu) | ((uint32_t)ghost_a << 24);

    if (ui->ps) {
        vl1_panel_copy_lcd_pixels(ui->ps, ui->lcd_pixels);
        ui->has_lcd = true;
    }

    int ox = LCD_X + 12, oy = LCD_Y + 10;
    for (int row = 0; row < LCD_ROWS; row++) {
        int py = oy + row * 2;
        const uint8_t *src = &ui->lcd_pixels[row * LCD_COLS];
        for (int col = 0; col < LCD_COLS; col++) {
            int px = ox + col * 2;
            uint32_t c = (ui->has_lcd && src[col]) ? lit_c : unlit_c;
            vl_gfx_fill_rect(g, px, py, 2, 2, c);
        }
    }
}

static void draw_floppy(Vl1Gui *ui) {
    VlGfx *g = &ui->gfx;
    int x = 68, y = 228, w = 184, h = 68;
    vl_gfx_fill_round_rect_vgrad(g, (float)x, (float)y, (float)w, (float)h, 6.0f, vl_rgb(24, 26, 30), vl_rgb(14, 15, 18));
    vl_gfx_draw_round_rect(g, (float)x, (float)y, (float)w, (float)h, 6.0f, 1.0f, vl_rgb(46, 50, 58));
    vl_gfx_fill_round_rect_vgrad(g, (float)(x + 4), (float)(y + 4), (float)(w - 8), (float)(h - 8), 4.0f, vl_rgb(34, 36, 42), vl_rgb(20, 22, 26));

    vl_gfx_fill_round_rect(g, (float)(x + 14), (float)(y + 18), (float)(w - 28), 11.0f, 3.0f, vl_rgb(8, 9, 11));
    const char *disk = ui->ps ? vl1_panel_get_mounted_disk_name(ui->ps) : NULL;
    if (disk && *disk) {
        vl_gfx_fill_round_rect(g, (float)(x + 17), (float)(y + 20), (float)(w - 34), 7.0f, 2.0f, vl_rgb(46, 54, 68));
        vl_gfx_fill_rect(g, x + 52, y + 20, 42, 7, vl_rgba(140, 148, 162, 130));
    } else {
        vl_gfx_fill_rect(g, x + 16, y + 21, w - 32, 4, vl_rgb(28, 30, 34));
    }

    bool act = ui->ps ? vl1_panel_is_fdd_activity(ui->ps) : false;
    if (act) vl_gfx_glow_circle(g, (float)(x + 25), (float)(y + 48), 12.0f, vl_rgb(255, 200, 64), 160);
    vl_gfx_fill_round_rect(g, (float)(x + 18), (float)(y + 46), 14.0f, 5.0f, 2.0f, act ? vl_rgb(255, 218, 96) : vl_rgb(44, 40, 30));

    char tag[24];
    if (disk && *disk) {
        snprintf(tag, sizeof(tag), "%.13s", disk);
    } else {
        strcpy(tag, "3.5\" 2DD/2HD");
    }
    vl_gfx_draw_text(g, ui->font_r8, tag, x + 38, y + 43, (disk && *disk) ? vl_rgb(172, 224, 156) : vl_rgb(122, 128, 140));

    int ex = x + 136, ey = y + 42, ew = 34, eh = 15;
    vl_gfx_fill_round_rect_vgrad(g, (float)ex, (float)ey, (float)ew, (float)eh, 3.0f, vl_rgb(58, 62, 70), vl_rgb(26, 28, 33));
    vl_gfx_draw_round_rect(g, (float)ex, (float)ey, (float)ew, (float)eh, 3.0f, 0.9f, vl_rgb(90, 94, 104));
    float tri[6] = { (float)(ex + ew / 2), (float)(ey + 4), (float)(ex + ew / 2 - 4), (float)(ey + 8), (float)(ex + ew / 2 + 4), (float)(ey + 8) };
    vl_gfx_fill_polygon(g, tri, 3, vl_rgb(188, 192, 200));
    vl_gfx_fill_rect(g, ex + ew / 2 - 4, ey + 10, 8, 1, vl_rgb(188, 192, 200));
}

static void draw_vert_ctrl(Vl1Gui *ui, int x, int y, int w, int h, const char *lbl,
                           int val, bool spring, bool wheel, uint32_t accent) {
    VlGfx *g = &ui->gfx;
    vl_gfx_draw_text_centered(g, ui->font_b8, lbl, x + w / 2, y + 1, vl_rgb(172, 178, 190));
    int top = y + 14, bot = y + h - 6, th = bot - top;
    int tw = wheel ? 22 : 12;
    int tx = x + (w - tw) / 2;
    vl_gfx_fill_round_rect(g, (float)tx, (float)top, (float)tw, (float)th, 4.0f, vl_rgb(10, 11, 14));
    vl_gfx_draw_round_rect(g, (float)tx, (float)top, (float)tw, (float)th, 4.0f, 1.0f, vl_rgb(46, 50, 58));

    float frac = val / 127.0f;
    int py = bot - (int)(frac * th + 0.5f);
    if (wheel) {
        vl_gfx_fill_round_rect_vgrad(g, (float)(tx + 2), (float)(top + 2), (float)(tw - 4), (float)(th - 4), 3.0f,
                                     vl_rgb(38, 41, 48), vl_rgb(20, 22, 27));
        if (spring) {
            int my = top + th / 2;
            vl_gfx_fill_rect(g, tx - 3, my, 3, 1, vl_rgba(212, 175, 90, 110));
            vl_gfx_fill_rect(g, tx + tw, my, 3, 1, vl_rgba(212, 175, 90, 110));
        }
        int ry = clampi(py - 4, top + 3, bot - 11);
        vl_gfx_fill_round_rect(g, (float)(tx + 2), (float)ry, (float)(tw - 4), 8.0f, 2.0f, vl_rgb(12, 13, 16));
        vl_gfx_fill_rect(g, tx + 4, ry + 3, tw - 8, 2, accent);
    } else {
        int fh = bot - py - 2;
        if (fh > 0) vl_gfx_fill_round_rect(g, (float)(tx + 2), (float)py, (float)(tw - 4), (float)fh, 2.0f, accent);
        int thm_w = 24, thm_h = 9;
        int thm_x = x + (w - thm_w) / 2;
        int thm_y = clampi(py - thm_h / 2, top, bot - thm_h);
        vl_gfx_fill_round_rect_vgrad(g, (float)thm_x, (float)thm_y, (float)thm_w, (float)thm_h, 3.0f,
                                     vl_rgb(86, 90, 100), vl_rgb(36, 39, 46));
        vl_gfx_fill_rect(g, thm_x + 4, thm_y + 4, thm_w - 8, 1, accent);
    }
}

static bool has_sharp(int white) {
    return white < PIANO_WHITES - 1 && white % 7 != 2 && white % 7 != 6;
}
static int white_note(int white) {
    static const int wn[7] = { 0, 2, 4, 5, 7, 9, 11 };
    return PIANO_FIRST_NOTE + (white / 7) * 12 + wn[white % 7];
}
static int piano_note_at(const Vl1Gui *ui, int px, int py) {
    int y0 = perf_y(ui);
    if (px < PIANO_X || px >= PIANO_X + PIANO_W || py < y0 || py >= y0 + PIANO_H) return -1;
    int lx = px - PIANO_X, ly = py - y0;
    float w = (float)PIANO_W / (float)PIANO_WHITES;
    if (ly < (int)(PIANO_H * 0.6f)) {
        int edge = (int)lroundf((float)lx / w) - 1;
        if (edge >= 0 && has_sharp(edge) && fabsf((float)lx - (edge + 1) * w) < w * 0.3f) {
            return white_note(edge) + 1;
        }
    }
    return white_note(clampi((int)((float)lx / w), 0, PIANO_WHITES - 1));
}

static void draw_piano(Vl1Gui *ui) {
    VlGfx *g = &ui->gfx;
    int y0 = perf_y(ui);
    vl_gfx_fill_rect(g, PIANO_X, y0, PIANO_W, PIANO_H, vl_rgb(14, 15, 18));
    float w = (float)PIANO_W / (float)PIANO_WHITES;
    for (int i = 0; i < PIANO_WHITES; i++) {
        int kx = PIANO_X + (int)lroundf(i * w);
        int nx = PIANO_X + (int)lroundf((i + 1) * w);
        int kw = nx - kx - 1;
        if (kw < 1) kw = 1;
        bool act = (white_note(i) == ui->active_note);
        vl_gfx_fill_round_rect_vgrad(g, (float)kx, (float)(y0 + 1), (float)kw, (float)(PIANO_H - 2), 2.5f,
                                     act ? vl_rgb(172, 236, 198) : vl_rgb(220, 222, 218),
                                     act ? vl_rgb(104, 196, 146) : vl_rgb(242, 241, 236));
        vl_gfx_fill_rect(g, kx, y0 + 1, kw, 3, vl_rgba(0, 0, 0, 62));
        if (i % 7 == 0) {
            char lbl[8];
            snprintf(lbl, sizeof(lbl), "C%d", PIANO_FIRST_NOTE / 12 - 1 + i / 7);
            vl_gfx_draw_text_centered(g, ui->font_b8, lbl, kx + kw / 2, y0 + PIANO_H - 14,
                                      act ? vl_rgb(18, 42, 28) : vl_rgb(128, 130, 134));
        }
    }
    int bh = (int)(PIANO_H * 0.6f);
    for (int i = 0; i < PIANO_WHITES; i++) {
        if (!has_sharp(i)) continue;
        int bx = PIANO_X + (int)lroundf((i + 1) * w - w * 0.3f);
        int bw = (int)lroundf(w * 0.6f);
        if (bw < 2) bw = 2;
        bool act = (white_note(i) + 1 == ui->active_note);
        vl_gfx_fill_round_rect(g, (float)(bx - 1), (float)(y0 + 1), (float)(bw + 2), (float)(bh + 2), 2.5f, vl_rgba(0, 0, 0, 88));
        vl_gfx_fill_round_rect_vgrad(g, (float)bx, (float)(y0 + 1), (float)bw, (float)bh, 2.5f,
                                     act ? vl_rgb(224, 192, 110) : vl_rgb(56, 58, 64),
                                     act ? vl_rgb(164, 128, 52)  : vl_rgb(20, 21, 25));
        vl_gfx_fill_rect(g, bx + 1, y0 + bh - 5, bw - 2, 2, act ? vl_rgb(242, 218, 146) : vl_rgba(74, 78, 86, 160));
    }
}

static void draw_dock_pill(Vl1Gui *ui, int x, int y, int w, int h, const char *text, bool active) {
    VlGfx *g = &ui->gfx;
    bool hov = pt_in(ui->hover_x, ui->hover_y, x, y, w, h);
    uint32_t bg = active ? vl_rgb(38, 72, 52) : (hov ? vl_rgb(42, 46, 54) : vl_rgb(32, 35, 42));
    uint32_t bd = active ? vl_rgb(114, 214, 148) : (hov ? vl_rgb(92, 98, 112) : vl_rgb(56, 62, 72));
    vl_gfx_fill_round_rect(g, (float)x, (float)y, (float)w, (float)h, 6.0f, bg);
    vl_gfx_draw_round_rect(g, (float)x, (float)y, (float)w, (float)h, 6.0f, 1.0f, bd);
    vl_gfx_draw_text_box_centered(g, ui->font_b9, text, x, y, w, h, active ? vl_rgb(218, 255, 228) : vl_rgb(214, 220, 230));
}

static void render_frame(Vl1Gui *ui) {
    VlGfx *g = &ui->gfx;
    vl_gfx_clear(g, COL_DOCK_BG);

    vl_gfx_fill_rect_vgrad(g, 0, 0, PANEL_W, 6, vl_rgb(56, 60, 68), vl_rgb(22, 24, 28));
    vl_gfx_fill_rect_vgrad(g, 0, PANEL_H - 6, PANEL_W, 6, vl_rgb(26, 28, 34), vl_rgb(10, 11, 14));

    vl_gfx_fill_rect_vgrad(g, 48, 6, PANEL_W - 96, PANEL_H - 12, vl_rgb(44, 47, 54), vl_rgb(20, 21, 26));
    for (int row = 8; row < PANEL_H - 8; row += 2) {
        int seed = (row * 37) & 15;
        vl_gfx_fill_rect(g, 48, row, PANEL_W - 96, 1,
                         seed < 8 ? vl_rgba(255, 255, 255, 3 + (seed % 6)) : vl_rgba(0, 0, 0, 7 + (seed % 6)));
    }

    for (int side = 0; side < 2; side++) {
        int ex = side == 0 ? 0 : PANEL_W - 48;
        vl_gfx_fill_rect_hgrad(g, ex, 0, 48, PANEL_H, vl_rgb(36, 39, 45), vl_rgb(26, 28, 33));
        int sx = side == 0 ? ex + 47 : ex;
        vl_gfx_fill_rect(g, sx, 0, 1, PANEL_H, vl_rgb(10, 11, 13));
        for (int k = 0; k < 2; k++) {
            int hy = k == 0 ? 42 : PANEL_H - 42;
            vl_gfx_fill_round_rect(g, (float)(ex + 12), (float)(hy - 6), 24.0f, 12.0f, 6.0f, vl_rgb(10, 11, 13));
            vl_gfx_fill_circle_rgrad(g, (float)(ex + 24), (float)hy, 6.0f, (float)(ex + 22), (float)(hy - 2),
                                     vl_rgb(68, 72, 80), vl_rgb(24, 26, 30));
            vl_gfx_fill_rect(g, ex + 21, hy, 7, 1, vl_rgb(14, 15, 18));
            vl_gfx_fill_rect(g, ex + 24, hy - 3, 1, 7, vl_rgb(14, 15, 18));
        }
    }

    vl_gfx_fill_rect_hgrad(g, 64, 16, PANEL_W - 128, 2, vl_rgba(212, 175, 90, 90), vl_rgba(212, 175, 90, 190));

    vl_gfx_fill_round_rect(g, 276, 22, 552, 294, 11.0f, vl_rgb(8, 9, 11));
    vl_gfx_fill_round_rect_vgrad(g, 278, 24, 548, 290, 10.0f, vl_rgb(24, 26, 31), vl_rgb(13, 14, 17));
    vl_gfx_draw_round_rect(g, 279, 25, 546, 288, 9.0f, 1.0f, vl_rgba(255, 255, 255, 20));

    vl_gfx_draw_text(g, ui->font_name, "YAMAHA", LCD_X, 30, COL_SILK_PRI);
    const char *model = VL1_SHOW_MODULE_SUFFIX ? "VL1-m" : "VL1";
    int model_x = LCD_X + LCD_W - vl_gfx_text_width(g, ui->font_name, model);
    vl_gfx_draw_text(g, ui->font_name, model, model_x, 30, COL_SILK_PRI);
    const char *sub = VL1_SHOW_MODULE_SUFFIX ? "VIRTUAL ACOUSTIC TONE GENERATOR" : "VIRTUAL ACOUSTIC SYNTHESIZER";
    vl_gfx_draw_text(g, ui->font_r8, sub, model_x - vl_gfx_text_width(g, ui->font_r8, sub) - 10, 41, COL_SILK_SEC);

    draw_lcd(ui);
    for (int i = 0; i < 8; i++) {
        int cx = 316 + i * 60 + 26;
        vl_gfx_fill_rect(g, cx, LCD_Y + LCD_H + 5, 1, 10, vl_rgba(148, 154, 166, 90));
    }
    vl_gfx_draw_text(g, ui->font_b8, "CONTRAST", 706, 283, COL_SILK_SEC);
    draw_knob(g, 787.0f, 289.0f, 13.0f, ui->contrast_norm, true, ui->drag == DRAG_CONTRAST);

    vl_gfx_draw_text_centered(g, ui->font_b9, "POWER", 96, 24, COL_SILK_PRI);
    vl_gfx_fill_round_rect(g, 72, 40, 48, 30, 5.0f, vl_rgb(8, 9, 11));
    vl_gfx_fill_round_rect_vgrad(g, 74, (float)(42 + (ui->powered_on ? 1 : 0)), 44, (float)(26 - (ui->powered_on ? 1 : 0)),
                                 4.0f, vl_rgb(56, 60, 68), vl_rgb(24, 26, 30));
    vl_gfx_fill_round_rect(g, 88, (float)(62 + (ui->powered_on ? 1 : 0)), 16, 3, 1.5f,
                           ui->powered_on ? vl_rgb(114, 236, 152) : vl_rgb(82, 86, 94));

    vl_gfx_draw_text_centered(g, ui->font_b9, "MIDI", 198, 24, COL_SILK_PRI);
    bool midi_act = ui->powered_on && vl_engine_is_midi_activity(ui->eng);
    if (midi_act) vl_gfx_glow_circle(g, 198.0f, 54.0f, 14.0f, vl_rgb(64, 230, 96), 190);
    vl_gfx_fill_circle(g, 198.0f, 54.0f, 6.0f, vl_rgb(10, 11, 13));
    vl_gfx_fill_circle(g, 198.0f, 54.0f, 4.0f, midi_act ? vl_rgb(164, 255, 112) : vl_rgb(34, 48, 36));

    vl_gfx_draw_text_centered(g, ui->font_b9, ui->phones_muted ? "PHONES (MUTE)" : "PHONES", 96, 90, COL_SILK_PRI);
    vl_gfx_fill_circle_rgrad(g, 96.0f, 126.0f, 15.0f, 96.0f, 118.0f, vl_rgb(156, 162, 172), vl_rgb(56, 60, 68));
    vl_gfx_fill_circle(g, 96.0f, 126.0f, 11.2f, vl_rgb(98, 104, 114));
    vl_gfx_fill_circle(g, 96.0f, 126.0f, 8.8f, vl_rgb(6, 7, 9));

    vl_gfx_draw_text_centered(g, ui->font_b9, "VOLUME", 198, 74, COL_SILK_PRI);
    draw_knob(g, 198.0f, 128.0f, 19.5f, ui->vol_norm, false, ui->drag == DRAG_VOL);

    vl_gfx_draw_text_centered(g, ui->font_b9, "BREATH", 96, 162, COL_SILK_PRI);
    vl_gfx_fill_circle_rgrad(g, 96.0f, 192.0f, 10.5f, 96.0f, 186.0f, vl_rgb(96, 100, 108), vl_rgb(28, 30, 34));
    vl_gfx_fill_circle(g, 96.0f, 192.0f, 7.7f, vl_rgb(128, 132, 140));
    vl_gfx_fill_circle(g, 96.0f, 192.0f, 5.7f, vl_rgb(6, 7, 9));

    vl_gfx_draw_text_centered(g, ui->font_b8, "FLOPPY DISK DRIVE", 160, 212, COL_SILK_SEC);
    draw_floppy(ui);

    vl_gfx_draw_text_centered(g, ui->font_b8, "MODE", 989, 25, COL_SILK_SEC);
    vl_gfx_fill_rect(g, 858, 89, 262, 1, vl_rgba(255, 255, 255, 18));
    draw_data_dial(ui, 989.0f, 144.0f);
    vl_gfx_draw_text_centered(g, ui->font_b8, "DEC", 912, 198, COL_SILK_SEC);
    vl_gfx_draw_text_centered(g, ui->font_b8, "INC", 1066, 198, COL_SILK_SEC);
    vl_gfx_draw_text_centered(g, ui->font_b8, "EXIT", 912, 301, COL_SILK_SEC);
    vl_gfx_draw_text_centered(g, ui->font_b8, "ENTER / SOUND", 1066, 301, COL_SILK_SEC);

    int bank_bits = ui->ps ? vl1_panel_get_bank_led_bits(ui->ps) : 0;
    int voice_bits = ui->ps ? vl1_panel_get_voice_led_bits(ui->ps) : 0;
    for (int i = 0; i < ui->btn_count; i++) {
        UiButton *b = &ui->btns[i];
        if (is_drawer_btn(i) && !ui->drawer_open) continue;
        if (ui->ps) {
            switch (b->code) {
            case VL1_BTN_PLAY:        b->led_on = ui->powered_on && vl1_panel_is_play_led(ui->ps); break;
            case VL1_BTN_EDIT:        b->led_on = ui->powered_on && vl1_panel_is_edit_led(ui->ps); break;
            case VL1_BTN_UTILITY:     b->led_on = ui->powered_on && vl1_panel_is_utility_led(ui->ps); break;
            case VL1_BTN_OCTAVE_DOWN: b->led_on = ui->powered_on && vl1_panel_is_octave_down_led(ui->ps); break;
            case VL1_BTN_OCTAVE_UP:   b->led_on = ui->powered_on && vl1_panel_is_octave_up_led(ui->ps); break;
            default:
                if (i >= 23 && i < 31) b->led_on = ui->powered_on && ((bank_bits & (1 << (i - 23))) != 0);
                else if (i >= 31 && i < 47) b->led_on = ui->powered_on && ((voice_bits & (1 << (i - 31))) != 0);
                break;
            }
        }
        draw_ui_button(ui, b);
    }

    if (ui->drawer_open) {
        vl_gfx_fill_rect(g, 0, PANEL_H, PANEL_W, DRAWER_H, vl_rgb(18, 20, 24));
        vl_gfx_fill_rect(g, 0, PANEL_H + DRAWER_H - 1, PANEL_W, 1, vl_rgb(42, 46, 54));
        vl_gfx_draw_text(g, ui->font_b8, "OCT", 14, PANEL_H + 10, COL_SILK_SEC);
        vl_gfx_draw_text(g, ui->font_b8, "BANK", 114, PANEL_H + 10, COL_GOLD);
        vl_gfx_draw_text(g, ui->font_b8, "VOICE", 454, PANEL_H + 10, COL_SILK_SEC);
        for (int i = 21; i < ui->btn_count; i++) draw_ui_button(ui, &ui->btns[i]);
    }

    int py = perf_y(ui);
    vl_gfx_fill_rect(g, 12, py, 326, PERF_H, vl_rgb(22, 24, 29));
    vl_gfx_draw_rect(g, 12, py, 326, PERF_H, vl_rgb(44, 48, 56));
    draw_vert_ctrl(ui, 20,  py + 6, 42, 86, "PB",     ui->pb_val,     true,  true,  COL_GOLD);
    draw_vert_ctrl(ui, 66,  py + 6, 42, 86, "MW1",    ui->mw1_val,    false, true,  vl_rgb(128, 212, 172));
    draw_vert_ctrl(ui, 112, py + 6, 42, 86, "MW2",    ui->mw2_val,    false, true,  vl_rgb(110, 186, 226));
    draw_vert_ctrl(ui, 166, py + 6, 56, 68, "BREATH", ui->breath_val, false, false, vl_rgb(114, 236, 152));
    draw_dock_pill(ui, 166, py + 76, 56, 16, ui->auto_breath ? "AUTO BC" : "MANUAL", ui->auto_breath);
    draw_vert_ctrl(ui, 234, py + 6, 46, 86, "CS1",    ui->cs1_val,    false, false, vl_rgb(218, 184, 104));
    draw_vert_ctrl(ui, 284, py + 6, 46, 86, "CS2",    ui->cs2_val,    false, false, vl_rgb(218, 184, 104));
    draw_piano(ui);

    int by = bar_y(ui);
    char midi_lbl[96];
    int sel = vl_engine_get_selected_midi_input(ui->eng);
    if (sel >= 0) {
        char names[32][128];
        int cnt = vl_engine_list_midi_inputs(names, 32);
        snprintf(midi_lbl, sizeof(midi_lbl), "MIDI: %s", sel < cnt ? names[sel] : "Active");
    } else {
        strcpy(midi_lbl, "MIDI IN: None");
    }
    draw_dock_pill(ui, 12, by, 188, BAR_H, midi_lbl, sel >= 0);

    const char *disk = ui->ps ? vl1_panel_get_mounted_disk_name(ui->ps) : NULL;
    char fdd_lbl[48];
    snprintf(fdd_lbl, sizeof(fdd_lbl), (disk && *disk) ? "FDD: %.10s" : "FDD: Empty", (disk && *disk) ? disk : "");
    draw_dock_pill(ui, 208, by, 102, BAR_H, fdd_lbl, disk && *disk);

    bool fx = vl_engine_is_fx_enabled(ui->eng);
    draw_dock_pill(ui, 318, by, 68, BAR_H, fx ? "FX ON" : "FX BYP", fx);

    char th_lbl[32];
    snprintf(th_lbl, sizeof(th_lbl), "LCD: %s", LCD_THEMES[ui->theme_idx].name);
    draw_dock_pill(ui, 394, by, 118, BAR_H, th_lbl, false);
    draw_dock_pill(ui, 520, by, 68, BAR_H, "BANKS", ui->drawer_open);

    float pl = ui->powered_on ? vl_engine_get_peak_left(ui->eng) : 0.0f;
    float pr = ui->powered_on ? vl_engine_get_peak_right(ui->eng) : 0.0f;
    vl_gfx_fill_round_rect(g, 598, (float)(by + 3), 96.0f, 20.0f, 4.0f, vl_rgb(14, 16, 19));
    for (int ch = 0; ch < 2; ch++) {
        float lv = ch == 0 ? pl : pr;
        int lit = (int)(fminf(1.0f, lv) * 14.0f + 0.5f);
        for (int s = 0; s < 14; s++) {
            uint32_t col;
            if (s >= 12) col = (s < lit) ? vl_rgb(255, 74, 52) : vl_rgb(56, 26, 24);
            else if (s >= 9) col = (s < lit) ? vl_rgb(242, 198, 64) : vl_rgb(52, 46, 24);
            else col = (s < lit) ? vl_rgb(102, 232, 142) : vl_rgb(24, 42, 32);
            vl_gfx_fill_rect(g, 602 + s * 6, by + 6 + ch * 7, 4, 5, col);
        }
    }

    char vol_lbl[24];
    if (ui->phones_muted) strcpy(vol_lbl, "MUTED");
    else snprintf(vol_lbl, sizeof(vol_lbl), "VOL %d%%", (int)(ui->saved_vol * 100.0f + 0.5f));
    vl_gfx_draw_text(g, ui->font_b10, vol_lbl, 704, by + 5, COL_GOLD);

    const char *st = ui->powered_on ? vl_engine_get_status(ui->eng) : "POWER OFF (Standby)";
    char right_txt[160];
    if (vl_engine_smf_is_active(ui->eng)) {
        snprintf(right_txt, sizeof(right_txt), "SMF: %.24s %.0f/%.0fs",
                 vl_engine_smf_get_name(ui->eng),
                 vl_engine_smf_get_position_sec(ui->eng),
                 vl_engine_smf_get_duration_sec(ui->eng));
    } else {
        snprintf(right_txt, sizeof(right_txt), "%s", st ? st : "VL1 Ready");
    }
    int rtw = vl_gfx_text_width(g, ui->font_r10, right_txt);
    vl_gfx_draw_text(g, ui->font_r10, right_txt, WIN_W - 14 - rtw, by + 5, vl_rgb(168, 174, 186));
}

static void mount_floppy_dialog(HWND hwnd, Vl1Gui *ui) {
    if (!ui->ps) return;
    char file_buf[MAX_PATH] = { 0 };
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = "Floppy Images (*.img;*.flp;*.ima;*.bin)\0*.img;*.flp;*.ima;*.bin\0All Files\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = "Mount 3.5\" VL1 Floppy Disk Image";
    if (GetOpenFileNameA(&ofn)) {
        vl1_panel_load_disk_image(ui->ps, file_buf);
    }
}

static void show_midi_menu(HWND hwnd, Vl1Gui *ui, int px, int py) {
    char names[32][128];
    int count = vl_engine_list_midi_inputs(names, 32);
    int cur = vl_engine_get_selected_midi_input(ui->eng);
    HMENU menu = CreatePopupMenu();
    AppendMenuA(menu, MF_STRING | (cur < 0 ? MF_CHECKED : 0), 1, "None");
    for (int i = 0; i < count; i++) {
        AppendMenuA(menu, MF_STRING | (cur == i ? MF_CHECKED : 0), (UINT_PTR)(2 + i), names[i]);
    }
    POINT pt = { px, py };
    ClientToScreen(hwnd, &pt);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd == 1) vl_engine_select_midi_input(ui->eng, -1);
    else if (cmd >= 2) vl_engine_select_midi_input(ui->eng, cmd - 2);
}

static int val_from_vert(int py, int top, int bot) {
    float t = 1.0f - (float)(py - top) / (float)(bot - top);
    return clampi((int)(t * 127.0f + 0.5f), 0, 127);
}

static void apply_piano(Vl1Gui *ui, int next, int py) {
    int y0 = perf_y(ui);
    int old = ui->active_note;
    int vel = clampi(44 + 83 * (py - y0) / PIANO_H, 1, 127);
    if (next == old) {
        if (next >= 0 && ui->auto_breath) {
            ui->breath_val = vel;
            vl_engine_send_midi_cc(ui->eng, 2, vel);
        }
        return;
    }
    ui->active_note = next;
    if (next >= 0) {
        if (ui->auto_breath) {
            ui->breath_val = vel;
            if (ui->ps) vl1_panel_set_breath(ui->ps, vel);
            vl_engine_send_midi_cc(ui->eng, 2, vel);
        }
        vl_engine_send_midi_note(ui->eng, next, vel, true);
    }
    if (old >= 0) {
        vl_engine_send_midi_note(ui->eng, old, 0, false);
    }
    if (next < 0 && ui->auto_breath) {
        ui->breath_val = 0;
        if (ui->ps) vl1_panel_set_breath(ui->ps, 0);
        vl_engine_send_midi_cc(ui->eng, 2, 0);
    }
}

static Vl1Button vk_to_btn(WPARAM vk) {
    switch (vk) {
    case VK_F1: return VL1_BTN_F1; case VK_F2: return VL1_BTN_F2;
    case VK_F3: return VL1_BTN_F3; case VK_F4: return VL1_BTN_F4;
    case VK_F5: return VL1_BTN_F5; case VK_F6: return VL1_BTN_F6;
    case VK_F7: return VL1_BTN_F7; case VK_F8: return VL1_BTN_F8;
    case 'P': return VL1_BTN_PLAY; case 'E': return VL1_BTN_EDIT;
    case 'U': return VL1_BTN_UTILITY; case 'C': return VL1_BTN_COPY;
    case 'S': return VL1_BTN_STORE;
    case VK_UP: return VL1_BTN_UP; case VK_DOWN: return VL1_BTN_DOWN;
    case VK_LEFT: return VL1_BTN_LEFT; case VK_RIGHT: return VL1_BTN_RIGHT;
    case VK_OEM_MINUS: case VK_OEM_4: return VL1_BTN_DEC_NO;
    case VK_OEM_PLUS:  case VK_OEM_6: return VL1_BTN_INC_YES;
    case VK_ESCAPE: return VL1_BTN_EXIT;
    case VK_RETURN: case VK_SPACE: return VL1_BTN_ENTER_SOUND;
    default: return (Vl1Button)-1;
    }
}

static void resize_window_for_drawer(HWND hwnd, Vl1Gui *ui) {
    RECT rc = { 0, 0, WIN_W, cur_win_h(ui) };
    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    AdjustWindowRect(&rc, style, FALSE);
    SetWindowPos(hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER);
    HDC hdc = GetDC(hwnd);
    VlGfx resized;
    if (vl_gfx_init(&resized, hdc, WIN_W, cur_win_h(ui))) {
        vl_gfx_destroy(&ui->gfx);
        ui->gfx = resized;
    }
    ReleaseDC(hwnd, hdc);
}

static LRESULT CALLBACK vl1_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Vl1Gui *ui = (Vl1Gui *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        ui = (Vl1Gui *)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ui);
        HDC hdc = GetDC(hwnd);
        bool gfx_ok = vl_gfx_init(&ui->gfx, hdc, WIN_W, cur_win_h(ui));
        ReleaseDC(hwnd, hdc);
        if (!gfx_ok) return -1;
        SetTimer(hwnd, 1, 30, NULL);
        return 0;
    }
    case WM_TIMER:
        if (ui) {
            if (ui->screenshot_path && !ui->screenshot_done) {
                double elapsed = (double)(GetTickCount() - ui->start_tick) / 1000.0;
                if (elapsed >= ui->screenshot_sec) {
                    ui->screenshot_done = true;
                    render_frame(ui);
                    ui->screenshot_ok = vl_gfx_save_png(ui->screenshot_path, ui->gfx.pixels, ui->gfx.width, ui->gfx.height);
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (ui) {
            render_frame(ui);
            vl_gfx_blit(&ui->gfx, hdc, 0, 0);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_RBUTTONDOWN:
        if (ui) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            if (pt_in(mx, my, LCD_X, LCD_Y, LCD_W, LCD_H)) {
                ui->theme_idx = (ui->theme_idx + 1) % 3;
                InvalidateRect(hwnd, NULL, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (ui) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            int py = perf_y(ui), by = bar_y(ui);
            SetCapture(hwnd);

            for (int i = 0; i < ui->btn_count; i++) {
                if (is_drawer_btn(i) && !ui->drawer_open) continue;
                UiButton *b = &ui->btns[i];
                if (pt_in(mx, my, b->x, b->y, b->w, b->h)) {
                    b->down = true;
                    if (ui->ps && ui->powered_on) vl1_panel_press_button(ui->ps, b->code);
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }

            if (pt_in(mx, my, 74, 42, 44, 26)) {
                ui->powered_on = !ui->powered_on;
                vl_engine_set_volume(ui->eng, (ui->powered_on && !ui->phones_muted) ? ui->saved_vol : 0.0f);
                return 0;
            }
            if (pt_in(mx, my, 78, 108, 36, 36)) {
                ui->phones_muted = !ui->phones_muted;
                vl_engine_set_volume(ui->eng, (ui->powered_on && !ui->phones_muted) ? ui->saved_vol : 0.0f);
                return 0;
            }
            if (pt_in(mx, my, 82, 178, 28, 28)) {
                ui->auto_breath = !ui->auto_breath;
                vl_engine_set_auto_breath(ui->eng, ui->auto_breath);
                return 0;
            }

            if (pt_in(mx, my, 68 + 136, 228 + 42, 34, 15)) {
                if (ui->ps) vl1_panel_eject_disk(ui->ps);
                return 0;
            }
            if (pt_in(mx, my, 68, 228, 184, 68)) {
                ReleaseCapture();
                mount_floppy_dialog(hwnd, ui);
                return 0;
            }

            if (pt_in(mx, my, 164, 94, 68, 68)) { ui->drag = DRAG_VOL; ui->drag_start_y = my; ui->drag_start_val = ui->vol_norm; return 0; }
            if (pt_in(mx, my, 766, 268, 42, 42)) { ui->drag = DRAG_CONTRAST; ui->drag_start_y = my; ui->drag_start_val = ui->contrast_norm; return 0; }
            if (pt_in(mx, my, 943, 98, 92, 92)) { ui->drag = DRAG_DIAL; ui->dial_last_y = my; ui->dial_accum = 0.0; return 0; }

            if (pt_in(mx, my, 20, py + 6, 42, 86)) { ui->drag = DRAG_PB; goto drag_ctrl; }
            if (pt_in(mx, my, 66, py + 6, 42, 86)) { ui->drag = DRAG_MW1; goto drag_ctrl; }
            if (pt_in(mx, my, 112, py + 6, 42, 86)) { ui->drag = DRAG_MW2; goto drag_ctrl; }
            if (pt_in(mx, my, 166, py + 6, 56, 68)) { ui->drag = DRAG_BREATH; goto drag_ctrl; }
            if (pt_in(mx, my, 166, py + 76, 56, 16)) {
                ui->auto_breath = !ui->auto_breath;
                vl_engine_set_auto_breath(ui->eng, ui->auto_breath);
                return 0;
            }
            if (pt_in(mx, my, 234, py + 6, 46, 86)) { ui->drag = DRAG_CS1; goto drag_ctrl; }
            if (pt_in(mx, my, 284, py + 6, 46, 86)) { ui->drag = DRAG_CS2; goto drag_ctrl; }

            if (pt_in(mx, my, PIANO_X, py, PIANO_W, PIANO_H)) {
                ui->drag = DRAG_PIANO;
                apply_piano(ui, piano_note_at(ui, mx, my), my);
                return 0;
            }

            if (pt_in(mx, my, 12, by, 188, BAR_H)) { ReleaseCapture(); show_midi_menu(hwnd, ui, 12, by); return 0; }
            if (pt_in(mx, my, 208, by, 102, BAR_H)) { ReleaseCapture(); mount_floppy_dialog(hwnd, ui); return 0; }
            if (pt_in(mx, my, 318, by, 68, BAR_H)) { vl_engine_set_fx_enabled(ui->eng, !vl_engine_is_fx_enabled(ui->eng)); return 0; }
            if (pt_in(mx, my, 394, by, 118, BAR_H)) { ui->theme_idx = (ui->theme_idx + 1) % 3; return 0; }
            if (pt_in(mx, my, 520, by, 68, BAR_H)) {
                ui->drawer_open = !ui->drawer_open;
                resize_window_for_drawer(hwnd, ui);
                return 0;
            }
            return 0;
        drag_ctrl:
            SendMessageW(hwnd, WM_MOUSEMOVE, wp, lp);
            return 0;
        }
        return 0;
    case WM_MOUSEMOVE:
        if (ui) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp);
            ui->hover_x = mx; ui->hover_y = my;
            for (int i = 0; i < ui->btn_count; i++) {
                ui->btns[i].hovered = (!is_drawer_btn(i) || ui->drawer_open) &&
                                      pt_in(mx, my, ui->btns[i].x, ui->btns[i].y, ui->btns[i].w, ui->btns[i].h);
            }
            int py = perf_y(ui);
            if (ui->drag == DRAG_VOL) {
                ui->vol_norm = clampf(ui->drag_start_val + (float)(ui->drag_start_y - my) / 120.0f, 0.0f, 1.0f);
                ui->saved_vol = VL1_MAX_VOLUME * ui->vol_norm * ui->vol_norm;
                if (ui->powered_on && !ui->phones_muted) vl_engine_set_volume(ui->eng, ui->saved_vol);
            } else if (ui->drag == DRAG_CONTRAST) {
                ui->contrast_norm = clampf(ui->drag_start_val + (float)(ui->drag_start_y - my) / 120.0f, 0.0f, 1.0f);
                if (ui->ps) vl1_panel_set_contrast(ui->ps, ui->contrast_norm);
            } else if (ui->drag == DRAG_DIAL) {
                ui->dial_accum += (double)(ui->dial_last_y - my);
                ui->dial_last_y = my;
                int steps = (int)(ui->dial_accum / 9.0);
                if (steps != 0) {
                    ui->dial_accum -= steps * 9.0;
                    ui->dial_angle += steps * (M_PI * 2.0 / 24.0);
                    if (ui->ps && ui->powered_on) vl1_panel_turn_data_dial(ui->ps, steps);
                }
            } else if (ui->drag == DRAG_PB) {
                ui->pb_val = val_from_vert(my, py + 20, py + 86);
                vl_engine_send_midi_pitch_bend(ui->eng, ui->pb_val);
            } else if (ui->drag == DRAG_MW1) {
                ui->mw1_val = val_from_vert(my, py + 20, py + 86);
                vl_engine_send_midi_cc(ui->eng, 1, ui->mw1_val);
            } else if (ui->drag == DRAG_MW2) {
                ui->mw2_val = val_from_vert(my, py + 20, py + 86);
                vl_engine_send_midi_cc(ui->eng, 4, ui->mw2_val);
            } else if (ui->drag == DRAG_BREATH) {
                ui->breath_val = val_from_vert(my, py + 20, py + 68);
                if (ui->ps) vl1_panel_set_breath(ui->ps, ui->breath_val);
                vl_engine_send_midi_cc(ui->eng, 2, ui->breath_val);
            } else if (ui->drag == DRAG_CS1) {
                ui->cs1_val = val_from_vert(my, py + 20, py + 86);
                vl_engine_send_midi_cc(ui->eng, 16, ui->cs1_val);
            } else if (ui->drag == DRAG_CS2) {
                ui->cs2_val = val_from_vert(my, py + 20, py + 86);
                vl_engine_send_midi_cc(ui->eng, 17, ui->cs2_val);
            } else if (ui->drag == DRAG_PIANO) {
                apply_piano(ui, piano_note_at(ui, mx, my), my);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (ui) {
            ReleaseCapture();
            for (int i = 0; i < ui->btn_count; i++) {
                if (ui->btns[i].down) {
                    ui->btns[i].down = false;
                    if (ui->ps) vl1_panel_release_button(ui->ps, ui->btns[i].code);
                }
            }
            if (ui->drag == DRAG_PB) {
                ui->pb_val = 64;
                vl_engine_send_midi_pitch_bend(ui->eng, 64);
            } else if (ui->drag == DRAG_PIANO) {
                apply_piano(ui, -1, 0);
            }
            ui->drag = DRAG_NONE;
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (ui) {
            POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
            ScreenToClient(hwnd, &pt);
            int delta = GET_WHEEL_DELTA_WPARAM(wp) / 120;
            if (pt_in(pt.x, pt.y, 943, 98, 92, 92)) {
                ui->dial_angle += delta * (M_PI * 2.0 / 24.0);
                if (ui->ps && ui->powered_on) vl1_panel_turn_data_dial(ui->ps, delta);
            } else if (pt_in(pt.x, pt.y, 164, 94, 68, 68)) {
                ui->vol_norm = clampf(ui->vol_norm + delta * 0.04f, 0.0f, 1.0f);
                ui->saved_vol = VL1_MAX_VOLUME * ui->vol_norm * ui->vol_norm;
                if (ui->powered_on && !ui->phones_muted) vl_engine_set_volume(ui->eng, ui->saved_vol);
            } else if (pt_in(pt.x, pt.y, 766, 268, 42, 42)) {
                ui->contrast_norm = clampf(ui->contrast_norm + delta * 0.04f, 0.0f, 1.0f);
                if (ui->ps) vl1_panel_set_contrast(ui->ps, ui->contrast_norm);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (ui && ((lp & (1L << 30)) == 0)) {
            if (wp == VK_PRIOR) { ui->dial_angle += M_PI * 2.0 / 24.0; if (ui->ps) vl1_panel_turn_data_dial(ui->ps, 1); return 0; }
            if (wp == VK_NEXT)  { ui->dial_angle -= M_PI * 2.0 / 24.0; if (ui->ps) vl1_panel_turn_data_dial(ui->ps, -1); return 0; }
            Vl1Button code = vk_to_btn(wp);
            if ((int)code >= 0) {
                for (int i = 0; i < ui->btn_count; i++) {
                    if (ui->btns[i].code == code) ui->btns[i].down = true;
                }
                if (ui->ps && ui->powered_on) vl1_panel_press_button(ui->ps, code);
            }
        }
        return 0;
    case WM_KEYUP:
        if (ui) {
            Vl1Button code = vk_to_btn(wp);
            if ((int)code >= 0) {
                for (int i = 0; i < ui->btn_count; i++) {
                    if (ui->btns[i].code == code) ui->btns[i].down = false;
                }
                if (ui->ps) vl1_panel_release_button(ui->ps, code);
            }
        }
        return 0;
    case WM_CLOSE:
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (ui) {
            vl_gfx_destroy(&ui->gfx);
            ui->running = false;
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int vl_gui_run_vl1(VlEngine *eng, const char *screenshot_path, double screenshot_sec) {
    Vl1Gui ui;
    memset(&ui, 0, sizeof(ui));
    ui.eng = eng;
    ui.ps = vl_engine_get_vl1_panel_state(eng);
    ui.powered_on = true;
    ui.saved_vol = vl_engine_get_volume(eng);
    ui.vol_norm = sqrtf(ui.saved_vol / VL1_MAX_VOLUME);
    ui.contrast_norm = ui.ps ? vl1_panel_get_contrast(ui.ps) : 0.68f;
    ui.dial_angle = -M_PI * 0.35;
    ui.pb_val = 64;
    ui.cs1_val = 64;
    ui.cs2_val = 64;
    ui.active_note = -1;
    ui.auto_breath = ui.ps ? vl1_panel_is_auto_breath(ui.ps) : true;
    ui.screenshot_path = screenshot_path;
    ui.screenshot_sec = screenshot_sec > 0.0 ? screenshot_sec : 2.5;
    ui.start_tick = GetTickCount();
    ui.running = true;

    ui.font_name = vl_gfx_create_font(L"Segoe UI", 20.0f, FW_BOLD);
    ui.font_b11 = vl_gfx_create_font(L"Segoe UI", 12.0f, FW_BOLD);
    ui.font_b10 = vl_gfx_create_font(L"Segoe UI", 11.0f, FW_BOLD);
    ui.font_b9  = vl_gfx_create_font(L"Segoe UI", 10.0f, FW_BOLD);
    ui.font_b8  = vl_gfx_create_font(L"Segoe UI", 9.0f,  FW_BOLD);
    ui.font_r10 = vl_gfx_create_font(L"Segoe UI", 11.0f, FW_NORMAL);
    ui.font_r8  = vl_gfx_create_font(L"Segoe UI", 9.0f,  FW_NORMAL);
    init_buttons(&ui);

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = vl1_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = L"YamahaVL1PanelWin";
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, WIN_W, WIN_H };
    AdjustWindowRect(&rc, style, FALSE);

    const wchar_t *title = VL1_SHOW_MODULE_SUFFIX ? L"Yamaha VL1-m" : L"Yamaha VL1";
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title, style,
                                CW_USEDEFAULT, CW_USEDEFAULT,
                                rc.right - rc.left, rc.bottom - rc.top,
                                NULL, NULL, hinst, &ui);
    if (!hwnd) return 1;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    DeleteObject(ui.font_name);
    DeleteObject(ui.font_b11);
    DeleteObject(ui.font_b10);
    DeleteObject(ui.font_b9);
    DeleteObject(ui.font_b8);
    DeleteObject(ui.font_r10);
    DeleteObject(ui.font_r8);
    return screenshot_path && !ui.screenshot_ok ? 1 : 0;
}

int vl_gui_run(VlEngine *eng, const char *screenshot_path, double screenshot_sec) {
    if (!eng) return 1;
    if (vl_engine_get_model(eng) == VL_MODEL_VL1) {
        return vl_gui_run_vl1(eng, screenshot_path, screenshot_sec);
    }
    return vl_gui_run_vl70(eng, screenshot_path, screenshot_sec);
}
