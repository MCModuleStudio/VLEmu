#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vl_t6963c.h"
#include "vl_gui.h"
#include "vl_gfx.h"
#include "vl_engine.h"
#include "vl_vl70_hw.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define PANEL_W   1080
#define PANEL_H   236
#define LCD_X     268
#define LCD_Y     49
#define LCD_W     440
#define LCD_H     138

#define DOCK_PAD_X   14
#define DOCK_PAD_TOP 6
#define DOCK_PAD_BOT 8
#define PIANO_X      DOCK_PAD_X
#define PIANO_Y      (PANEL_H + DOCK_PAD_TOP)
#define PIANO_W      (PANEL_W - DOCK_PAD_X * 2)
#define PIANO_H      56
#define BAR_GAP      6
#define BAR_Y        (PIANO_Y + PIANO_H + BAR_GAP)
#define BAR_H        24
#define WIN_W        PANEL_W
#define WIN_H        (BAR_Y + BAR_H + DOCK_PAD_BOT)

#define LCD_GLASS_X  (LCD_X + 2)
#define LCD_GLASS_Y  (LCD_Y + 2)
#define LCD_GLASS_W  (LCD_W - 4)
#define LCD_GLASS_H  (LCD_H - 4)

#define KNOB_CX      152.0f
#define KNOB_CY      168.0f
#define KNOB_X       118
#define KNOB_Y       138
#define KNOB_W       68
#define KNOB_H       62
#define KNOB_R       18.0f
#define KNOB_MAX_GAIN 4.0f

#define MIN_HOLD_MS  110u


#define PIANO_FIRST        36
#define PIANO_OCTAVES      5
#define PIANO_WHITES       (PIANO_OCTAVES * 7 + 1)
#define PIANO_BLACK_WIDTH  0.6f
#define PIANO_BLACK_HEIGHT 0.6f

#define MIDI_BTN_X   DOCK_PAD_X
#define MIDI_BTN_Y   (BAR_Y + 1)
#define MIDI_BTN_W   186
#define MIDI_BTN_H   22

#define METER_X      (MIDI_BTN_X + MIDI_BTN_W + 10)
#define METER_Y      (BAR_Y + 2)
#define METER_W      96
#define METER_H      20
#define METER_SEGS   14

#define VOL_LBL_X    (METER_X + METER_W + 10)
#define VOL_LBL_W    62

#define MEG_BTN_X    (VOL_LBL_X + VOL_LBL_W + 6)
#define MEG_BTN_Y    (BAR_Y + 2)
#define MEG_BTN_W    58
#define MEG_BTN_H    20

#define BC_BTN_X     (MEG_BTN_X + MEG_BTN_W + 6)
#define BC_BTN_Y     (BAR_Y + 2)
#define BC_BTN_W     60
#define BC_BTN_H     20

#define SMF_BTN_X    (BC_BTN_X + BC_BTN_W + 8)
#define SMF_BTN_Y    (BAR_Y + 2)
#define SMF_BTN_W    52
#define SMF_BTN_H    20

#define TIMER_ID     1
#define TIMER_MS     30

#define CMD_MIDI_BASE 2000

typedef struct {
    int key;
    int x, y, w, h;
    const char *label;
    bool is_led;
} Vl70BtnRect;

static const Vl70BtnRect g_buttons[15] = {
    { VL70_BTN_PLAY,         774,  41, 48, 50, "PLAY",   true  },
    { VL70_BTN_EDIT,         820,  41, 48, 50, "EDIT",   true  },
    { VL70_BTN_UTILITY,      774,  89, 48, 50, "UTIL",   true  },
    { VL70_BTN_EFFECT,       820,  89, 48, 50, "EFFECT", true  },
    { VL70_BTN_MODE,         774, 137, 48, 50, "MODE",   true  },
    { VL70_BTN_BREATH,       820, 137, 48, 50, "BREATH", true  },
    { VL70_BTN_MIDI_WX,      903,  54, 38, 38, NULL,     false },
    { VL70_BTN_PART_MINUS,   952,  54, 38, 38, NULL,     false },
    { VL70_BTN_PART_PLUS,   1001,  54, 38, 38, NULL,     false },
    { VL70_BTN_ENTER,        903, 102, 38, 38, NULL,     false },
    { VL70_BTN_SELECT_MINUS, 952, 102, 38, 38, NULL,     false },
    { VL70_BTN_SELECT_PLUS, 1001, 102, 38, 38, NULL,     false },
    { VL70_BTN_EXIT,         903, 150, 38, 38, NULL,     false },
    { VL70_BTN_VALUE_MINUS,  952, 150, 38, 38, NULL,     false },
    { VL70_BTN_VALUE_PLUS,  1001, 150, 38, 38, NULL,     false },
};

static const int g_white_notes[7] = { 0, 2, 4, 5, 7, 9, 11 };

typedef struct {
    VlEngine *eng;
    HWND hwnd;
    VlGfx gfx;

    uint32_t *bg_cache;
    bool bg_valid;

    uint32_t *lcd_glass;
    uint32_t *lcd_seg;      /* ARGB temporary for cutout punch-through */
    uint32_t *lcd_composed;
    bool lcd_cache_valid;
    bool lcd_cached_display_on;
    int  lcd_cached_chars[64];
    int  lcd_cached_cgram[16][8];
    double lcd_scale, lcd_off_x, lcd_off_y;

    HFONT f_lbl10;
    HFONT f_btn95;
    HFONT f_name;
    HFONT f_sub82;
    HFONT f_side75;
    HFONT f_bot80;
    HFONT f_ui11;
    HFONT f_ui11b;
    HFONT f_piano85;
    HFONT f_small75;

    bool key_down[15];
    bool mouse_down[15];
    bool pulse_active[15];
    DWORD press_start_ms[15];
    int hover_btn;
    int active_btn;

    /* POWER/VOL knob state (normalized 0..1; 0.5 => gain 1.0) */
    double knob_norm;
    bool knob_hover;
    bool knob_drag;
    int knob_drag_start_y;
    double knob_drag_start_norm;

    int piano_note;
    bool piano_drag;

    bool hover_midi_btn;
    bool hover_meg_btn;
    bool hover_bc_btn;
    bool hover_smf_btn;

    float meter_l;
    float meter_r;

    const char *screenshot_path;
    double screenshot_sec;
    DWORD start_tick;
    bool screenshot_done;
    bool screenshot_ok;

    bool stopped;
} Vl70Gui;

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static inline int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint32_t multi_stop_grad(float t, const float *pos, const uint32_t *col, int n) {
    if (t <= pos[0]) return col[0];
    for (int i = 0; i < n - 1; i++) {
        if (t <= pos[i + 1]) {
            float local = (t - pos[i]) / (pos[i + 1] - pos[i]);
            return vl_lerp_color(col[i], col[i + 1], local);
        }
    }
    return col[n - 1];
}

static void blend_buf_pixel(uint32_t *buf, int bw, int bh, int x, int y, uint32_t color) {
    if ((unsigned)x >= (unsigned)bw || (unsigned)y >= (unsigned)bh) return;
    uint32_t a = (color >> 24) & 255u;
    if (a == 0) return;
    uint32_t *dst = &buf[y * bw + x];
    if (a == 255) {
        *dst = color;
        return;
    }
    uint32_t d = *dst;
    uint32_t da = (d >> 24) & 255u;
    uint32_t ia = 255u - a;
    uint32_t out_a = a + ((da * ia + 127u) / 255u);
    if (out_a == 0) { *dst = 0; return; }
    uint32_t sr = (color >> 16) & 255u, sg = (color >> 8) & 255u, sb = color & 255u;
    uint32_t dr = (d >> 16) & 255u, dg = (d >> 8) & 255u, db = d & 255u;
    uint32_t r = (sr * a + dr * da * ia / 255u) / out_a;
    uint32_t g = (sg * a + dg * da * ia / 255u) / out_a;
    uint32_t b = (sb * a + db * da * ia / 255u) / out_a;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    *dst = (out_a << 24) | (r << 16) | (g << 8) | b;
}

static int get_font_ascent(VlGfx *g, HFONT font, float fallback_px) {
    if (!g || !g->hdc || !font) return (int)(fallback_px * 0.80f + 0.5f);
    HFONT old = (HFONT)SelectObject(g->hdc, font);
    TEXTMETRICW tm;
    int asc = GetTextMetricsW(g->hdc, &tm) ? (int)tm.tmAscent : (int)(fallback_px * 0.80f + 0.5f);
    SelectObject(g->hdc, old);
    return asc;
}

static void draw_text_baseline(VlGfx *g, HFONT font, const char *s, int x, int baseline_y, float px_h, uint32_t color) {
    int y = baseline_y - get_font_ascent(g, font, px_h);
    vl_gfx_draw_text(g, font, s, x, y, color);
}

static void draw_text_centered_baseline(VlGfx *g, HFONT font, const char *s, int cx, int baseline_y, float px_h, uint32_t color) {
    int y = baseline_y - get_font_ascent(g, font, px_h);
    vl_gfx_draw_text_centered(g, font, s, cx, y, color);
}

static void draw_text_right_baseline(VlGfx *g, HFONT font, const char *s, int right_x, int baseline_y, float px_h, uint32_t color) {
    int w = vl_gfx_text_width(g, font, s);
    draw_text_baseline(g, font, s, right_x - w, baseline_y, px_h, color);
}

static void compute_lcd_transform(Vl70Gui *ui) {
    const Vl70MuLcdSvg *svg = vl_engine_get_vl70_svg(ui->eng);
    double sw = (svg && svg->width > 0.0) ? svg->width : 202.1;
    double sh = (svg && svg->height > 0.0) ? svg->height : 61.1;
    double pad = 2.0;
    double sx = (LCD_GLASS_W - pad * 2.0) / sw;
    double sy = (LCD_GLASS_H - pad * 2.0) / sh;
    double s = sx < sy ? sx : sy;
    if (s <= 0.0) s = 1.0;
    ui->lcd_scale = s;
    ui->lcd_off_x = (LCD_GLASS_W - sw * s) * 0.5;
    ui->lcd_off_y = (LCD_GLASS_H - sh * s) * 0.5;
}

static double svg_to_x(const Vl70Gui *ui, double sx) {
    return ui->lcd_off_x + sx * ui->lcd_scale;
}

static double svg_to_y(const Vl70Gui *ui, double sy) {
    return ui->lcd_off_y + sy * ui->lcd_scale;
}

static void build_lcd_glass(Vl70Gui *ui) {
    int w = LCD_GLASS_W, h = LCD_GLASS_H;
    const Vl70MuLcdSvg *svg = vl_engine_get_vl70_svg(ui->eng);
    double sw = (svg && svg->width > 0.0) ? svg->width : 202.1;
    double sh = (svg && svg->height > 0.0) ? svg->height : 61.1;

    uint32_t bg = vl_rgb(14, 16, 14);
    for (int i = 0; i < w * h; i++) ui->lcd_glass[i] = bg;

    float gx = (float)ui->lcd_off_x;
    float gy = (float)ui->lcd_off_y;
    float gw = (float)(sw * ui->lcd_scale);
    float gh = (float)(sh * ui->lcd_scale);
    float cx = gx + gw * 0.48f;
    float cy = gy + gh * 0.56f;
    float rad = gw * 0.62f;
    if (rad < 20.0f) rad = 20.0f;

    static const float stops[3] = { 0.0f, 0.58f, 1.0f };
    const uint32_t cols[3] = {
        vl_rgb(184, 246, 12),
        vl_rgb(164, 232, 8),
        vl_rgb(132, 198, 6)
    };

    int x0 = clampi((int)floorf(gx), 0, w - 1);
    int y0 = clampi((int)floorf(gy), 0, h - 1);
    int x1 = clampi((int)ceilf(gx + gw) - 1, 0, w - 1);
    int y1 = clampi((int)ceilf(gy + gh) - 1, 0, h - 1);

    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx;
            float dy = (float)y - cy;
            float t = sqrtf(dx * dx + dy * dy) / rad;
            ui->lcd_glass[y * w + x] = multi_stop_grad(t, stops, cols, 3);
        }
    }

    for (int y = y0; y <= y1 && y < (int)gy + 8; y++) {
        float t = ((float)y - gy) / 8.0f;
        int a = (int)((1.0f - clampf(t, 0.0f, 1.0f)) * 88.0f);
        uint32_t sc = vl_rgba(18, 30, 4, a);
        for (int x = x0; x <= x1; x++) blend_buf_pixel(ui->lcd_glass, w, h, x, y, sc);
    }
    for (int y = y1; y >= y0 && y >= (int)(gy + gh) - 5; y--) {
        float t = ((gy + gh) - (float)y) / 5.0f;
        int a = (int)((1.0f - clampf(t, 0.0f, 1.0f)) * 52.0f);
        uint32_t sc = vl_rgba(18, 30, 4, a);
        for (int x = x0; x <= x1; x++) blend_buf_pixel(ui->lcd_glass, w, h, x, y, sc);
    }
    for (int x = x0; x <= x1 && x < (int)gx + 6; x++) {
        float t = ((float)x - gx) / 6.0f;
        int a = (int)((1.0f - clampf(t, 0.0f, 1.0f)) * 65.0f);
        uint32_t sc = vl_rgba(18, 30, 4, a);
        for (int y = y0; y <= y1; y++) blend_buf_pixel(ui->lcd_glass, w, h, x, y, sc);
    }
    for (int x = x1; x >= x0 && x >= (int)(gx + gw) - 6; x--) {
        float t = ((gx + gw) - (float)x) / 6.0f;
        int a = (int)((1.0f - clampf(t, 0.0f, 1.0f)) * 58.0f);
        uint32_t sc = vl_rgba(18, 30, 4, a);
        for (int y = y0; y <= y1; y++) blend_buf_pixel(ui->lcd_glass, w, h, x, y, sc);
    }

    uint32_t border = vl_rgba(45, 72, 10, 120);
    for (int x = x0; x <= x1; x++) {
        blend_buf_pixel(ui->lcd_glass, w, h, x, y0, border);
        blend_buf_pixel(ui->lcd_glass, w, h, x, y1, border);
    }
    for (int y = y0; y <= y1; y++) {
        blend_buf_pixel(ui->lcd_glass, w, h, x0, y, border);
        blend_buf_pixel(ui->lcd_glass, w, h, x1, y, border);
    }
}

static void rasterize_svg_segment(uint32_t *buf, int bw, int bh,
                                  const Vl70MuLcdSvg *svg, const Vl70SvgSegment *seg,
                                  double off_x, double off_y, double scale,
                                  uint32_t color, bool clear_cutout) {
    if (seg->contour_count == 0) return;

    float min_x = (float)(off_x + seg->min_x * scale);
    float max_x = (float)(off_x + seg->max_x * scale);
    float min_y = (float)(off_y + seg->min_y * scale);
    float max_y = (float)(off_y + seg->max_y * scale);

    int ix0 = clampi((int)floorf(min_x), 0, bw - 1);
    int ix1 = clampi((int)ceilf(max_x),  0, bw - 1);
    int iy0 = clampi((int)floorf(min_y), 0, bh - 1);
    int iy1 = clampi((int)ceilf(max_y),  0, bh - 1);
    if (ix0 > ix1 || iy0 > iy1) return;

    float xs[256];
    static const float sy_off[2] = { 0.25f, 0.75f };
    static const float sx_off[2] = { 0.25f, 0.75f };

    for (int py = iy0; py <= iy1; py++) {
        for (int px = ix0; px <= ix1; px++) {
            int hits = 0;
            for (int ry = 0; ry < 2; ry++) {
                float y = (float)py + sy_off[ry];
                int nxs = 0;
                for (uint32_t s = 0; s < seg->contour_count; s++) {
                    const Vl70SvgContour *sp = &svg->contours[seg->first_contour + s];
                    uint32_t cnt = sp->point_count;
                    if (cnt < 3) continue;
                    const Vl70SvgPoint *pts = &svg->points[sp->first_point];
                    for (uint32_t i = 0, j = cnt - 1; i < cnt; j = i++) {
                        float yi = (float)(off_y + pts[i].y * scale);
                        float yj = (float)(off_y + pts[j].y * scale);
                        if ((yi <= y && yj > y) || (yj <= y && yi > y)) {
                            float xi = (float)(off_x + pts[i].x * scale);
                            float xj = (float)(off_x + pts[j].x * scale);
                            float t = (y - yi) / (yj - yi);
                            if (nxs < 256) xs[nxs++] = xi + t * (xj - xi);
                        }
                    }
                }
                for (int rx = 0; rx < 2; rx++) {
                    float x = (float)px + sx_off[rx];
                    int inside = 0;
                    for (int k = 0; k < nxs; k++) {
                        if (xs[k] < x) inside ^= 1;
                    }
                    hits += inside;
                }
            }
            if (hits > 0) {
                if (clear_cutout) {
                    if (hits >= 3) {
                        buf[py * bw + px] = 0;
                    } else {
                        uint32_t d = buf[py * bw + px];
                        uint32_t da = (d >> 24) & 255u;
                        uint32_t na = (da * (uint32_t)(4 - hits)) / 4u;
                        buf[py * bw + px] = (d & 0x00FFFFFFu) | (na << 24);
                    }
                } else {
                    uint32_t a = (color >> 24) & 255u;
                    uint32_t aa = (a * (uint32_t)hits) / 4u;
                    if (aa > 0) {
                        uint32_t c = (color & 0x00FFFFFFu) | (aa << 24);
                        blend_buf_pixel(buf, bw, bh, px, py, c);
                    }
                }
            }
        }
    }
}

static const Vl70MuLcd *get_lcd(Vl70Gui *ui) {
    const Vl70MuLcd *lcd = vl_engine_get_vl70_lcd(ui->eng);
    if (!lcd) {
        Vl70Panel *p = vl_engine_get_vl70_panel(ui->eng);
        if (p) lcd = p->lcd;
    }
    return lcd;
}

static bool lcd_is_dirty(Vl70Gui *ui) {
    if (!ui->lcd_cache_valid) return true;
    const Vl70MuLcd *lcd = get_lcd(ui);
    if (!lcd) return false;
    if (vl_vl70_lcd_display_on(lcd) != ui->lcd_cached_display_on) return true;
    for (int c = 0; c < 64; c++) {
        if (vl_vl70_lcd_char_at(lcd, c) != ui->lcd_cached_chars[c]) return true;
    }
    for (int code = 0; code < 16; code++) {
        for (int r = 0; r < 8; r++) {
            if (vl_vl70_lcd_custom_row(lcd, code, r) != ui->lcd_cached_cgram[code][r]) return true;
        }
    }
    return false;
}

/* Character ROM, or the built-in ASCII font if there is no dump of it. */
static int lcd_glyph_row(const uint8_t *cgrom, int code, int row) {
    return cgrom ? vl_vl70_cgrom_row(cgrom, code, row) : vl_t6963c_font_row(code, row);
}

/* Place of a character cell on the 202.1 x 61.1 LCD, for drawing without mulcd.svg.
 * Cells 19, 23 and 63 drive icons and have no dot matrix. */
static bool lcd_cell_rect(int cell, double *x, double *y, double *w, double *h) {
    if (cell <= 16 || (cell >= 40 && cell <= 56)) {
        *x = 5.65 + (cell % 40) * 11.081;
        *y = cell < 40 ? 0.75 : 15.50;
        *w = 9.2;
        *h = 14.5;
        return true;
    }
    if (cell == 17 || cell == 18 || (cell >= 57 && cell <= 59)) {
        *x = 5.80 + (cell < 40 ? cell - 17 : cell - 55) * 10.5;
        *y = 43.80;
        *w = 8.1;
        *h = 13.2;
        return true;
    }
    if ((cell >= 20 && cell <= 22) || (cell >= 60 && cell <= 62)) {
        *x = 60.80 + (cell % 40 - 20) * 9.035;
        *y = cell < 40 ? 41.65 : 49.44;
        *w = 8.63;
        *h = 7.61;
        return true;
    }
    return false;
}

static void fill_lcd_dot(Vl70Gui *ui, double x, double y, double w, double h, uint32_t color) {
    double x0 = svg_to_x(ui, x), x1 = svg_to_x(ui, x + w);
    double y0 = svg_to_y(ui, y), y1 = svg_to_y(ui, y + h);
    for (int py = (int)y0; py < y1; py++) {
        double cy = fmin(y1, py + 1.0) - fmax(y0, py);
        for (int px = (int)x0; px < x1; px++) {
            double cover = cy * (fmin(x1, px + 1.0) - fmax(x0, px));
            uint32_t a = (uint32_t)((color >> 24) * cover + 0.5);
            if (a) blend_buf_pixel(ui->lcd_seg, LCD_GLASS_W, LCD_GLASS_H, px, py, (a << 24) | (color & 0xFFFFFFu));
        }
    }
}

static void rebuild_lcd_frame(Vl70Gui *ui) {
    int w = LCD_GLASS_W, h = LCD_GLASS_H;
    const Vl70MuLcd *lcd = get_lcd(ui);
    const Vl70MuLcdSvg *svg = vl_engine_get_vl70_svg(ui->eng);
    const uint8_t *cgrom = vl_engine_get_vl70_cgrom(ui->eng);

    bool display_on = lcd ? vl_vl70_lcd_display_on(lcd) : true;
    int chars[64];
    int cgram[16][8];
    for (int c = 0; c < 64; c++) chars[c] = lcd ? vl_vl70_lcd_char_at(lcd, c) : ' ';
    for (int code = 0; code < 16; code++)
        for (int r = 0; r < 8; r++)
            cgram[code][r] = lcd ? vl_vl70_lcd_custom_row(lcd, code, r) : 0;

    uint32_t lit = vl_rgb(28, 46, 8);
    uint32_t unlit = vl_rgba(118, 174, 8, 62);

    memset(ui->lcd_seg, 0, (size_t)w * (size_t)h * sizeof(uint32_t));

    if (svg && svg->segments && svg->segment_count > 0) {
        for (size_t i = 0; i < svg->segment_count; i++) {
            const Vl70SvgSegment *seg = &svg->segments[i];
            if (seg->cutout) {
                rasterize_svg_segment(ui->lcd_seg, w, h, svg, seg,
                                      ui->lcd_off_x, ui->lcd_off_y, ui->lcd_scale,
                                      0, true);
            } else {
                int cell = (seg->cell < 64) ? (int)seg->cell : 0;
                int row = seg->row & 7;
                int code = chars[cell];
                int bits = (code < 16) ? cgram[code][row] : lcd_glyph_row(cgrom, code, row);
                bool on = display_on && ((bits & (1 << seg->bit)) != 0);
                rasterize_svg_segment(ui->lcd_seg, w, h, svg, seg,
                                      ui->lcd_off_x, ui->lcd_off_y, ui->lcd_scale,
                                      on ? lit : unlit, false);
            }
        }
    } else {
        for (int cell = 0; cell < 64; cell++) {
            double x, y, cw, ch;
            if (!lcd_cell_rect(cell, &x, &y, &cw, &ch)) continue;
            double dw = cw * 0.174, dh = ch * 0.11;
            double px = (cw - dw) / 4.0, py = (ch - dh) / 7.0;
            for (int row = 0; row < 8; row++) {
                int code = chars[cell];
                int bits = (code < 16) ? cgram[code][row] : lcd_glyph_row(cgrom, code, row);
                for (int col = 0; col < 5; col++) {
                    bool on = display_on && ((bits & (0x10 >> col)) != 0);
                    fill_lcd_dot(ui, x + col * px, y + row * py, dw, dh, on ? lit : unlit);
                }
            }
        }
    }

    memcpy(ui->lcd_composed, ui->lcd_glass, (size_t)w * (size_t)h * sizeof(uint32_t));
    for (int i = 0; i < w * h; i++) {
        uint32_t sc = ui->lcd_seg[i];
        uint32_t a = (sc >> 24) & 255u;
        if (a == 0) continue;
        if (a == 255) {
            ui->lcd_composed[i] = sc;
        } else {
            uint32_t d = ui->lcd_composed[i];
            uint32_t ia = 255u - a;
            uint32_t r = (((sc >> 16) & 255u) * a + ((d >> 16) & 255u) * ia + 127u) / 255u;
            uint32_t g = (((sc >> 8) & 255u) * a + ((d >> 8) & 255u) * ia + 127u) / 255u;
            uint32_t b = ((sc & 255u) * a + (d & 255u) * ia + 127u) / 255u;
            ui->lcd_composed[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }

    ui->lcd_cached_display_on = display_on;
    memcpy(ui->lcd_cached_chars, chars, sizeof(chars));
    memcpy(ui->lcd_cached_cgram, cgram, sizeof(cgram));
    ui->lcd_cache_valid = true;
}

static void draw_rubber_foot(VlGfx *g, float cx, float y, float w, float h) {
    float pts[8] = {
        cx - w * 0.5f, y,
        cx + w * 0.5f, y,
        cx + w * 0.5f - 4.0f, y + h,
        cx - w * 0.5f + 4.0f, y + h
    };
    vl_gfx_fill_polygon(g, pts, 4, vl_rgb(14, 14, 16));
}

static void draw_mini_din_socket(VlGfx *g, float cx, float cy, float r) {
    vl_gfx_fill_circle(g, cx, cy, r + 2.5f, vl_rgb(52, 48, 42));
    vl_gfx_draw_circle(g, cx, cy + 0.5f, r + 2.5f, 0.9f, vl_rgba(205, 198, 186, 100));
    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx, cy - 3.0f, vl_rgb(18, 19, 21), vl_rgb(10, 10, 12));
    float sr = r - 5.5f;
    vl_gfx_draw_circle(g, cx, cy, sr, 1.8f, vl_rgb(115, 118, 122));
    float ir = sr - 2.2f;
    vl_gfx_fill_circle(g, cx, cy, ir, vl_rgb(10, 11, 13));
    static const float pins[8][2] = {
        { -4.2f, -5.8f }, { 4.2f, -5.8f },
        { -8.2f, -0.5f }, { 0.0f, -0.5f }, { 8.2f, -0.5f },
        { -6.0f,  5.2f }, { 0.0f,  5.2f }, { 6.0f,  5.2f }
    };
    for (int i = 0; i < 8; i++) {
        vl_gfx_fill_circle(g, cx + pins[i][0], cy + pins[i][1], 1.35f, vl_rgb(152, 155, 158));
    }
    vl_gfx_fill_rect(g, (int)(cx - 3.0f), (int)(cy - sr - 0.5f), 6, 3, vl_rgb(28, 30, 33));
}

static void draw_jack_socket(VlGfx *g, float cx, float cy, float r) {
    vl_gfx_fill_circle(g, cx, cy, r + 2.0f, vl_rgb(44, 41, 37));
    vl_gfx_draw_circle(g, cx, cy + 0.6f, r + 2.0f, 0.85f, vl_rgba(210, 202, 190, 95));
    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx, cy - r * 0.6f, vl_rgb(68, 70, 74), vl_rgb(18, 19, 21));
    float br = r - 3.6f;
    vl_gfx_draw_circle(g, cx, cy, br, 1.3f, vl_rgb(98, 100, 104));
    vl_gfx_fill_circle(g, cx, cy, br - 1.2f, vl_rgb(6, 6, 8));
}

static void draw_molded_recess(VlGfx *g, float x, float y, float w, float h) {
    float r = h * 0.5f;
    vl_gfx_fill_round_rect(g, x - 0.8f, y - 0.9f, w + 1.6f, h + 1.4f, r + 0.7f, vl_rgba(44, 39, 34, 155));
    vl_gfx_draw_round_rect(g, x - 0.4f, y + 0.5f, w + 0.8f, h + 0.6f, r + 0.4f, 0.95f, vl_rgba(224, 216, 202, 115));
    vl_gfx_fill_round_rect_vgrad(g, x, y, w, h, r, vl_rgb(108, 100, 89), vl_rgb(156, 146, 132));

    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float bx = w * 0.5f - r;
    float by = h * 0.5f - r;
    if (bx < 0.0f) bx = 0.0f;
    if (by < 0.0f) by = 0.0f;
    const float sh_h = 7.0f;
    int ix0 = clampi((int)floorf(x), g->clip_x0, g->clip_x1 - 1);
    int ix1 = clampi((int)ceilf(x + w), g->clip_x0, g->clip_x1 - 1);
    int iy0 = clampi((int)floorf(y), g->clip_y0, g->clip_y1 - 1);
    int iy1 = clampi((int)ceilf(y + sh_h), g->clip_y0, g->clip_y1 - 1);
    for (int py = iy0; py <= iy1; py++) {
        float fy = (float)py + 0.5f;
        float t = (fy - y) / sh_h;
        if (t >= 1.0f) continue;
        float fade = 1.0f - clampf(t, 0.0f, 1.0f);
        float dy = fabsf(fy - cy) - by;
        if (dy < 0.0f) dy = 0.0f;
        for (int px = ix0; px <= ix1; px++) {
            float fx = (float)px + 0.5f;
            float dx = fabsf(fx - cx) - bx;
            if (dx < 0.0f) dx = 0.0f;
            float dist = sqrtf(dx * dx + dy * dy) - r;
            if (dist < 0.5f) {
                float cov = clampf(0.5f - dist, 0.0f, 1.0f);
                int a = (int)(120.0f * fade * cov + 0.5f);
                if (a > 0) {
                    vl_gfx_blend_pixel(g, px, py, vl_rgba(28, 24, 20, a));
                }
            }
        }
    }

    vl_gfx_draw_round_rect(g, x, y, w, h, r, 0.8f, vl_rgba(62, 56, 48, 125));
}

typedef enum { SIGN_MINUS, SIGN_PLUS, SIGN_LEFT, SIGN_RIGHT } SignGlyph;

static void draw_sign_circle(VlGfx *g, float cx, float cy, SignGlyph glyph) {
    uint32_t dark = vl_rgb(30, 28, 25);
    uint32_t fg = vl_rgb(172, 163, 149);
    vl_gfx_fill_circle(g, cx, cy, 4.6f, dark);
    switch (glyph) {
    case SIGN_MINUS:
        vl_gfx_draw_line_aa(g, cx - 2.0f, cy, cx + 2.0f, cy, 1.25f, fg);
        break;
    case SIGN_PLUS:
        vl_gfx_draw_line_aa(g, cx - 2.0f, cy, cx + 2.0f, cy, 1.25f, fg);
        vl_gfx_draw_line_aa(g, cx, cy - 2.0f, cx, cy + 2.0f, 1.25f, fg);
        break;
    case SIGN_LEFT: {
        float tri[6] = { cx + 1.8f, cy - 2.3f, cx - 2.1f, cy, cx + 1.8f, cy + 2.3f };
        vl_gfx_fill_polygon(g, tri, 3, fg);
        break;
    }
    case SIGN_RIGHT: {
        float tri[6] = { cx - 1.8f, cy - 2.3f, cx + 2.1f, cy, cx - 1.8f, cy + 2.3f };
        vl_gfx_fill_polygon(g, tri, 3, fg);
        break;
    }
    }
}

static void build_static_bg(Vl70Gui *ui) {
    VlGfx *g = &ui->gfx;
    vl_gfx_reset_clip(g);
    uint32_t dock_bg = vl_rgb(24, 25, 29);
    uint32_t bezel_text = vl_rgb(224, 222, 214);
    uint32_t bronze_text = vl_rgb(30, 28, 25);

    vl_gfx_clear(g, dock_bg);

    vl_gfx_fill_rect_vgrad(g, 0, 0, PANEL_W, 9, vl_rgb(46, 48, 52), vl_rgb(24, 25, 28));

    draw_rubber_foot(g, 160.0f, 224.0f, 48.0f, 8.0f);
    draw_rubber_foot(g, 920.0f, 224.0f, 48.0f, 8.0f);
    vl_gfx_fill_rect_vgrad(g, 0, 223, PANEL_W, 13, vl_rgba(0, 0, 0, 170), vl_rgba(0, 0, 0, 0));

    const int fp_top = 8, fp_h = 216;
    static const float mpos[6] = { 0.0f, 0.03f, 0.12f, 0.55f, 0.94f, 1.0f };
    const uint32_t mcol[6] = {
        vl_rgb(196, 188, 176),
        vl_rgb(164, 154, 141),
        vl_rgb(152, 142, 129),
        vl_rgb(144, 134, 121),
        vl_rgb(124, 115, 103),
        vl_rgb(86, 79, 70)
    };
    for (int row = 0; row < fp_h; row++) {
        uint32_t c = multi_stop_grad((float)row / (float)(fp_h - 1), mpos, mcol, 6);
        vl_gfx_fill_rect(g, 0, fp_top + row, PANEL_W, 1, c);
    }
    for (int row = fp_top + 3; row < fp_top + fp_h - 3; row += 2) {
        int seed = (row * 31) & 15;
        int alpha = 4 + (seed % 7);
        uint32_t hc = (seed < 8) ? vl_rgba(255, 250, 240, alpha) : vl_rgba(35, 30, 24, alpha);
        vl_gfx_fill_rect(g, 0, row, PANEL_W, 1, hc);
    }
    vl_gfx_fill_rect_hgrad(g, 0, fp_top, 8, fp_h, vl_rgba(35, 32, 28, 95), vl_rgba(35, 32, 28, 0));
    vl_gfx_fill_rect_hgrad(g, PANEL_W - 8, fp_top, 8, fp_h, vl_rgba(35, 32, 28, 0), vl_rgba(35, 32, 28, 95));

    float bzX = 232.0f, bzY = 18.0f, bzW = 651.0f, bzH = 193.0f;
    vl_gfx_fill_round_rect(g, bzX - 2.0f, bzY - 2.0f, bzW + 4.0f, bzH + 4.0f, 8.0f, vl_rgba(48, 43, 38, 210));
    vl_gfx_draw_round_rect(g, bzX - 2.0f, bzY - 1.2f, bzW + 4.0f, bzH + 4.0f, 8.0f, 1.0f, vl_rgba(214, 206, 194, 110));
    vl_gfx_fill_round_rect_vgrad(g, bzX, bzY, bzW, bzH, 7.0f, vl_rgb(40, 41, 44), vl_rgb(25, 26, 29));
    vl_gfx_draw_round_rect(g, bzX, bzY, bzW, bzH, 7.0f, 1.0f, vl_rgb(12, 12, 14));
    vl_gfx_draw_round_rect(g, bzX + 1.0f, bzY + 1.0f, bzW - 2.0f, bzH - 2.0f, 6.0f, 1.0f, vl_rgba(255, 255, 255, 22));

    vl_gfx_fill_round_rect(g, LCD_X - 1.0f, LCD_Y - 1.0f, LCD_W + 2.0f, LCD_H + 2.0f, 2.5f, vl_rgb(10, 11, 12));
    vl_gfx_draw_round_rect(g, LCD_X - 1.5f, LCD_Y - 1.5f, LCD_W + 3.0f, LCD_H + 3.0f, 3.0f, 0.9f, vl_rgba(68, 70, 74, 140));

    draw_text_centered_baseline(g, ui->f_lbl10, "WX IN", 64, 38, 10.0f, bronze_text);
    draw_mini_din_socket(g, 64.0f, 78.0f, 25.0f);
    vl_gfx_fill_circle(g, 96.5f, 50.5f, 2.5f, vl_rgb(28, 26, 23));

    draw_text_centered_baseline(g, ui->f_lbl10, "BREATH", 152, 38, 10.0f, bronze_text);
    for (int dy = 44; dy <= 60; dy += 4)
        vl_gfx_fill_rect(g, 151, dy, 2, 2, vl_rgba(38, 36, 32, 200));
    draw_jack_socket(g, 152.0f, 78.0f, 13.0f);

    draw_text_centered_baseline(g, ui->f_lbl10, "PHONES", 64, 134, 10.0f, bronze_text);
    draw_jack_socket(g, 64.0f, 166.0f, 13.0f);

    draw_text_centered_baseline(g, ui->f_lbl10, "POWER/VOL", 152, 134, 10.0f, bronze_text);
    draw_text_centered_baseline(g, ui->f_bot80, "PUSH ON/OFF", 152, 213, 8.0f, vl_rgb(36, 34, 30));

    draw_text_baseline(g, ui->f_name, "YAMAHA", LCD_X, 43, 20.0f, bezel_text);
    int model_x = LCD_X + LCD_W - vl_gfx_text_width(g, ui->f_name, "VL70-m");
    draw_text_baseline(g, ui->f_name, "VL70-m", model_x, 43, 20.0f, bezel_text);
    draw_text_right_baseline(g, ui->f_sub82, "VIRTUAL ACOUSTIC TONE GENERATOR",
                             model_x - 8, 43, 8.2f, vl_rgb(206, 204, 196));

    float col_x = (float)(LCD_X + LCD_W + 6);
    float col_w = 54.0f;
    int col_cx = (int)(col_x + col_w * 0.5f);
    draw_text_centered_baseline(g, ui->f_name, "VL", col_cx, 72, 20.0f, bezel_text);
    draw_text_centered_baseline(g, ui->f_lbl10, "for XG", col_cx, 84, 10.0f, bezel_text);

    int y_base = LCD_GLASS_Y;
    int y1 = y_base + (int)lround(svg_to_y(ui, 39.80));
    int y2 = y_base + (int)lround(svg_to_y(ui, 44.80));
    int y3 = y_base + (int)lround(svg_to_y(ui, 49.80));
    int y4 = y_base + (int)lround(svg_to_y(ui, 54.80));
    uint32_t side_col = vl_rgb(218, 216, 208);
    draw_text_baseline(g, ui->f_side75, "BC/WX",    (int)col_x + 2, y1 + 3,  7.5f, side_col);
    draw_text_baseline(g, ui->f_side75, "VELOCITY", (int)col_x + 2, y2 + 3,  7.5f, side_col);
    draw_text_baseline(g, ui->f_side75, "TOUCH EG", (int)col_x + 2, y3 + 3,  7.5f, side_col);
    draw_text_baseline(g, ui->f_side75, "VOICE",    (int)col_x + 2, y4 + 3,  7.5f, side_col);
    draw_text_baseline(g, ui->f_side75, "VL-XG",    (int)col_x + 2, y4 + 12, 7.5f, side_col);

    static const char *bot_names[10] = {
        "PART", "MIDI", "BANK/PGM#", "VOL", "EXP", "PAN", "REV", "CHO", "VAR", "KEY"
    };
    static const double bot_svg_x[10] = {
        14.95, 41.85, 74.15, 98.30, 112.30, 126.93, 141.65, 156.32, 171.00, 186.50
    };
    uint32_t bot_col = vl_rgb(210, 208, 200);
    for (int i = 0; i < 10; i++) {
        int cx = LCD_GLASS_X + (int)lround(svg_to_x(ui, bot_svg_x[i]));
        draw_text_centered_baseline(g, ui->f_bot80, bot_names[i], cx, 202, 8.0f, bot_col);
    }

    for (int i = 0; i < 6; i++) {
        const Vl70BtnRect *b = &g_buttons[i];
        int cx = b->x + b->w / 2;
        draw_text_centered_baseline(g, ui->f_btn95, b->label, cx, b->y + 15, 9.5f, vl_rgb(226, 226, 220));
    }

    const int c1 = 922, c2 = 971, c3 = 1020, mid = 996;
    const int row_c[3] = { 73, 121, 169 };
    for (int r = 0; r < 3; r++) {
        float cy = (float)row_c[r];
        draw_molded_recess(g, (float)c1 - 17.5f, cy - 17.5f, 35.0f, 35.0f);
        draw_molded_recess(g, (float)c2 - 18.5f, cy - 17.5f, (float)(c3 - c2) + 37.0f, 35.0f);
    }

    draw_text_centered_baseline(g, ui->f_btn95, "MIDI/", c1, 37, 9.5f, bronze_text);
    draw_text_centered_baseline(g, ui->f_btn95, "WX",    c1, 47, 9.5f, bronze_text);
    draw_sign_circle(g, (float)c2, 39.0f, SIGN_MINUS);
    draw_sign_circle(g, (float)c3, 39.0f, SIGN_PLUS);
    draw_text_centered_baseline(g, ui->f_btn95, "PART",  mid, 42, 9.5f, bronze_text);
    draw_text_centered_baseline(g, ui->f_small75, "ALL", mid, 51, 7.5f, bronze_text);
    vl_gfx_draw_line_aa(g, (float)c2, 49.0f, (float)(mid - 11), 49.0f, 0.95f, bronze_text);
    vl_gfx_draw_line_aa(g, (float)c2, 49.0f, (float)c2, 52.0f, 0.95f, bronze_text);
    vl_gfx_draw_line_aa(g, (float)(mid + 11), 49.0f, (float)c3, 49.0f, 0.95f, bronze_text);
    vl_gfx_draw_line_aa(g, (float)c3, 49.0f, (float)c3, 52.0f, 0.95f, bronze_text);

    draw_text_centered_baseline(g, ui->f_btn95, "ENTER",  c1, 99, 9.5f, bronze_text);
    draw_sign_circle(g, (float)(c2 - 3), 96.0f, SIGN_LEFT);
    draw_sign_circle(g, (float)(c3 + 3), 96.0f, SIGN_RIGHT);
    draw_text_centered_baseline(g, ui->f_btn95, "SELECT", mid, 99, 9.5f, bronze_text);

    draw_text_centered_baseline(g, ui->f_btn95, "EXIT",  c1, 147, 9.5f, bronze_text);
    draw_sign_circle(g, (float)c2, 144.0f, SIGN_MINUS);
    draw_sign_circle(g, (float)c3, 144.0f, SIGN_PLUS);
    draw_text_centered_baseline(g, ui->f_btn95, "VALUE", mid, 147, 9.5f, bronze_text);

    vl_gfx_draw_rect(g, PIANO_X - 1, PIANO_Y - 1, PIANO_W + 2, PIANO_H + 2, vl_rgb(44, 46, 52));

    memcpy(ui->bg_cache, g->pixels, (size_t)WIN_W * (size_t)WIN_H * sizeof(uint32_t));
    ui->bg_valid = true;
}

static void draw_knob(Vl70Gui *ui) {
    VlGfx *g = &ui->gfx;
    float cx = KNOB_CX, cy = KNOB_CY, r = KNOB_R;
    bool active_ui = ui->knob_hover || ui->knob_drag;

    for (int i = 0; i <= 10; i++) {
        double t = i / 10.0;
        double rad = (-135.0 + t * 270.0 - 90.0) * (M_PI / 180.0);
        float r1 = r + 5.0f;
        float r2 = r + ((i == 0 || i == 5 || i == 10) ? 8.8f : 7.0f);
        bool lit = (t <= ui->knob_norm + 0.001) && active_ui;
        uint32_t tc = lit ? vl_rgb(110, 175, 10)
            : (i == 5 ? vl_rgba(25, 24, 22, 220) : vl_rgba(40, 38, 35, 165));
        float th = (i == 0 || i == 5 || i == 10) ? 1.5f : 1.0f;
        vl_gfx_draw_line_aa(g, cx + (float)cos(rad) * r1, cy + (float)sin(rad) * r1,
                            cx + (float)cos(rad) * r2, cy + (float)sin(rad) * r2, th, tc);
    }

    vl_gfx_fill_circle(g, cx, cy + 0.6f, r + 2.5f, vl_rgba(28, 26, 24, 170));
    vl_gfx_fill_circle(g, cx + 0.5f, cy + 3.0f, r, vl_rgba(14, 13, 12, 195));

    double angle_rad = (-135.0 + ui->knob_norm * 270.0 - 90.0) * (M_PI / 180.0);
    for (int i = 0; i < 18; i++) {
        double a = angle_rad + i * (2.0 * M_PI / 18.0);
        float rx = cx + (float)cos(a) * (r - 0.6f);
        float ry = cy + (float)sin(a) * (r - 0.6f);
        double bright = 0.5 + 0.5 * (-sin(a));
        int c = (int)(18.0 + bright * (active_ui ? 34.0 : 24.0));
        vl_gfx_fill_circle(g, rx, ry, 2.2f, vl_rgb(c, c, c + 2));
    }

    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx, cy - r * 0.55f, vl_rgb(46, 48, 52), vl_rgb(14, 15, 17));
    vl_gfx_draw_circle(g, cx, cy, r, 1.0f, vl_rgb(12, 12, 14));
    float ir = r - 3.6f;
    uint32_t cap_in = active_ui ? vl_rgb(68, 70, 74) : vl_rgb(56, 58, 62);
    vl_gfx_fill_circle_rgrad(g, cx, cy, ir, cx - ir * 0.25f, cy - ir * 0.3f, cap_in, vl_rgb(16, 17, 19));

    float p1 = ir * 0.28f;
    float p2 = ir - 1.2f;
    vl_gfx_draw_line_aa(g, cx + (float)cos(angle_rad) * p1, cy + (float)sin(angle_rad) * p1,
                        cx + (float)cos(angle_rad) * p2, cy + (float)sin(angle_rad) * p2,
                        2.2f, vl_rgb(240, 240, 236));
}

static void draw_led_button(Vl70Gui *ui, int idx) {
    VlGfx *g = &ui->gfx;
    const Vl70BtnRect *b = &g_buttons[idx];
    Vl70Panel *p = vl_engine_get_vl70_panel(ui->eng);
    bool rom_on = p ? vl_vl70_panel_led_on(p, b->key) : false;
    bool lit = rom_on || ui->mouse_down[idx] || ui->key_down[idx] || ui->pulse_active[idx];
    bool hov = (ui->hover_btn == idx);

    float cx = (float)(b->x + b->w / 2);
    float cy = (float)(b->y + 32);
    float r = 10.0f;

    if (lit) {
        vl_gfx_glow_circle(g, cx, cy, 20.0f, vl_rgb(155, 245, 20), 175);
    }

    float sr = r + 2.4f;
    vl_gfx_fill_circle(g, cx, cy, sr, vl_rgb(12, 13, 15));
    vl_gfx_draw_circle(g, cx, cy, sr - 0.5f, 0.9f, hov ? vl_rgb(92, 96, 98) : vl_rgb(56, 58, 62));

    if (lit) {
        vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx - r * 0.12f, cy - r * 0.16f,
                                 vl_rgb(242, 255, 148), vl_rgb(96, 178, 2));
        vl_gfx_draw_circle(g, cx, cy, r, 0.9f, vl_rgba(220, 255, 120, 150));
    } else {
        uint32_t hi = hov ? vl_rgb(118, 124, 114) : vl_rgb(102, 107, 98);
        vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx - r * 0.25f, cy - r * 0.35f,
                                 hi, vl_rgb(44, 47, 43));
        vl_gfx_draw_circle(g, cx, cy, r, 0.8f, vl_rgb(28, 30, 28));
    }

    vl_gfx_fill_ellipse_rgrad(g, cx, cy - r * 0.42f, r * 0.52f, r * 0.32f,
                              vl_rgba(255, 255, 255, lit ? 115 : 58), vl_rgba(255, 255, 255, 0));
}

static void draw_tactile_button(Vl70Gui *ui, int idx) {
    VlGfx *g = &ui->gfx;
    const Vl70BtnRect *b = &g_buttons[idx];
    bool down = ui->mouse_down[idx] || ui->key_down[idx];
    bool hov = (ui->hover_btn == idx);

    float cx = (float)(b->x + b->w / 2);
    float base_cy = (float)(b->y + b->h / 2);
    float r = 12.2f;

    float well_r = r + 1.8f;
    vl_gfx_fill_circle(g, cx, base_cy + 0.2f, well_r, vl_rgba(28, 25, 22, 225));
    vl_gfx_draw_circle(g, cx, base_cy + 0.5f, well_r, 0.75f, vl_rgba(196, 188, 174, 80));

    if (!down) {
        vl_gfx_fill_circle(g, cx, base_cy + 1.8f, r, vl_rgba(12, 12, 13, 210));
    }

    float cy = base_cy + (down ? 1.2f : 0.0f);
    uint32_t hi = down ? vl_rgb(42, 44, 48) : (hov ? vl_rgb(74, 77, 82) : vl_rgb(62, 64, 69));
    uint32_t lo = down ? vl_rgb(12, 13, 15) : vl_rgb(14, 15, 18);
    vl_gfx_fill_circle_rgrad(g, cx, cy, r, cx - r * 0.22f, cy - r * 0.28f, hi, lo);
    vl_gfx_fill_ellipse_rgrad(g, cx, cy - r * 0.45f, r * 0.58f, r * 0.30f,
                              vl_rgba(255, 255, 255, down ? 18 : (hov ? 64 : 44)),
                              vl_rgba(255, 255, 255, 0));
    vl_gfx_draw_circle(g, cx, cy, r, 0.9f, vl_rgb(8, 9, 10));
}

static bool piano_has_sharp(int white) {
    return white < PIANO_WHITES - 1 && (white % 7) != 2 && (white % 7) != 6;
}
static int piano_white_note(int white) {
    return PIANO_FIRST + (white / 7) * 12 + g_white_notes[white % 7];
}
static int piano_note_at(int mx, int my) {
    int lx = mx - PIANO_X;
    int ly = my - PIANO_Y;
    if (lx < 0 || lx >= PIANO_W || ly < 0 || ly >= PIANO_H) return -1;
    float w = (float)PIANO_W / (float)PIANO_WHITES;
    if (ly < PIANO_H * PIANO_BLACK_HEIGHT) {
        int edge = (int)lroundf((float)lx / w) - 1;
        if (edge >= 0 && piano_has_sharp(edge) &&
            fabsf((float)lx - (edge + 1) * w) < w * PIANO_BLACK_WIDTH * 0.5f) {
            return piano_white_note(edge) + 1;
        }
    }
    int wi = (int)((float)lx / w);
    if (wi >= PIANO_WHITES) wi = PIANO_WHITES - 1;
    return piano_white_note(wi);
}

static void draw_piano_strip(Vl70Gui *ui) {
    VlGfx *g = &ui->gfx;
    vl_gfx_fill_rect(g, PIANO_X, PIANO_Y, PIANO_W, PIANO_H, vl_rgb(14, 15, 18));

    float kw_f = (float)PIANO_W / (float)PIANO_WHITES;
    for (int i = 0; i < PIANO_WHITES; i++) {
        int x = PIANO_X + (int)lroundf(i * kw_f);
        int next = PIANO_X + (int)lroundf((i + 1) * kw_f);
        int kw = next - x - 1;
        if (kw < 1) kw = 1;
        bool active = (piano_white_note(i) == ui->piano_note);
        if (active) {
            vl_gfx_fill_round_rect_vgrad(g, (float)x, (float)(PIANO_Y + 1), (float)kw, (float)(PIANO_H - 2),
                                         1.5f, vl_rgb(196, 250, 48), vl_rgb(138, 206, 12));
        } else {
            vl_gfx_fill_round_rect_vgrad(g, (float)x, (float)(PIANO_Y + 1), (float)kw, (float)(PIANO_H - 2),
                                         1.5f, vl_rgb(218, 218, 212), vl_rgb(240, 239, 234));
            vl_gfx_fill_rect(g, x, PIANO_Y + PIANO_H - 3, kw, 2, vl_rgb(175, 174, 168));
        }
        vl_gfx_fill_rect(g, x, PIANO_Y + 1, kw, 3, vl_rgba(0, 0, 0, 62));

        if ((i % 7) == 0) {
            char lbl[8];
            snprintf(lbl, sizeof(lbl), "C%d", PIANO_FIRST / 12 - 1 + i / 7);
            uint32_t lc = active ? vl_rgb(30, 48, 8) : vl_rgb(130, 130, 126);
            draw_text_centered_baseline(g, ui->f_piano85, lbl, x + kw / 2, PIANO_Y + PIANO_H - 6, 8.5f, lc);
        }
    }

    int bh = (int)lroundf(PIANO_H * PIANO_BLACK_HEIGHT);
    for (int i = 0; i < PIANO_WHITES; i++) {
        if (!piano_has_sharp(i)) continue;
        int bx = PIANO_X + (int)lroundf((i + 1) * kw_f - kw_f * PIANO_BLACK_WIDTH * 0.5f);
        int bw = (int)lroundf(kw_f * PIANO_BLACK_WIDTH);
        if (bw < 2) bw = 2;
        bool active = (piano_white_note(i) + 1 == ui->piano_note);
        vl_gfx_fill_round_rect(g, (float)(bx - 1), (float)(PIANO_Y + 1), (float)(bw + 2), (float)(bh + 2),
                               1.5f, vl_rgba(0, 0, 0, 85));
        if (active) {
            vl_gfx_fill_round_rect_vgrad(g, (float)bx, (float)(PIANO_Y + 1), (float)bw, (float)bh,
                                         1.5f, vl_rgb(172, 232, 28), vl_rgb(96, 152, 6));
        } else {
            vl_gfx_fill_round_rect_vgrad(g, (float)bx, (float)(PIANO_Y + 1), (float)bw, (float)bh,
                                         1.5f, vl_rgb(56, 58, 62), vl_rgb(20, 21, 24));
        }
        vl_gfx_fill_rect(g, bx + 1, PIANO_Y + bh - 5, (bw > 2 ? bw - 2 : 1), 2,
                         active ? vl_rgb(120, 185, 10) : vl_rgba(74, 76, 82, 160));
    }
}

static void draw_meter_bar(VlGfx *g, int x, int y, int w, int h, float level) {
    int lit = (int)lroundf(level * METER_SEGS);
    float pitch = (float)w / (float)METER_SEGS;
    int seg_w = (int)lroundf(pitch) - 2;
    if (seg_w < 2) seg_w = 2;
    for (int i = 0; i < METER_SEGS; i++) {
        bool on = i < lit;
        uint32_t c;
        if (i >= METER_SEGS - 2)
            c = on ? vl_rgb(255, 74, 52) : vl_rgb(56, 26, 24);
        else if (i >= METER_SEGS - 5)
            c = on ? vl_rgb(242, 198, 64) : vl_rgb(52, 46, 24);
        else
            c = on ? vl_rgb(102, 232, 142) : vl_rgb(24, 42, 32);
        vl_gfx_fill_rect(g, x + (int)lroundf(i * pitch), y, seg_w, h, c);
    }
}

static void draw_pill_toggle(VlGfx *g, HFONT font, int x, int y, int w, int h,
                             const char *label, bool on, bool hover) {
    uint32_t bg = on ? (hover ? vl_rgb(56, 76, 30) : vl_rgb(44, 60, 24))
                     : (hover ? vl_rgb(42, 46, 54) : vl_rgb(30, 33, 39));
    uint32_t bd = on ? vl_rgb(138, 206, 28) : (hover ? vl_rgb(84, 92, 106) : vl_rgb(54, 60, 70));
    uint32_t fg = on ? vl_rgb(206, 248, 92) : vl_rgb(160, 166, 178);
    vl_gfx_fill_round_rect(g, (float)x, (float)y, (float)w, (float)h, 4.0f, bg);
    vl_gfx_draw_round_rect(g, (float)x + 0.5f, (float)y + 0.5f, (float)w - 1.0f, (float)h - 1.0f, 4.0f, 1.0f, bd);
    vl_gfx_draw_text_box_centered(g, font, label, x, y, w, h, fg);
}

static void draw_utility_bar(Vl70Gui *ui) {
    VlGfx *g = &ui->gfx;

    char midi_label[160] = "MIDI IN: none";
    int sel = vl_engine_get_selected_midi_input(ui->eng);
    if (sel >= 0) {
        char names[32][128];
        int n = vl_engine_list_midi_inputs(names, 32);
        if (sel < n) {
            snprintf(midi_label, sizeof(midi_label), "%.24s", names[sel]);
        }
    }
    uint32_t mbg = ui->hover_midi_btn ? vl_rgb(40, 45, 53) : vl_rgb(32, 36, 42);
    uint32_t mbd = ui->hover_midi_btn ? vl_rgb(84, 92, 106) : vl_rgb(56, 62, 72);
    vl_gfx_fill_round_rect(g, (float)MIDI_BTN_X, (float)MIDI_BTN_Y, (float)MIDI_BTN_W, (float)MIDI_BTN_H, 3.0f, mbg);
    vl_gfx_draw_round_rect(g, (float)MIDI_BTN_X + 0.5f, (float)MIDI_BTN_Y + 0.5f,
                           (float)MIDI_BTN_W - 1.0f, (float)MIDI_BTN_H - 1.0f, 3.0f, 1.0f, mbd);
    bool midi_act = vl_engine_is_midi_activity(ui->eng);
    int tx = MIDI_BTN_X + 8;
    if (midi_act) {
        vl_gfx_fill_circle(g, (float)(tx + 3), (float)(MIDI_BTN_Y + MIDI_BTN_H / 2), 3.0f, vl_rgb(184, 248, 32));
        tx += 10;
    }
    vl_gfx_set_clip(g, MIDI_BTN_X + 4, MIDI_BTN_Y, MIDI_BTN_W - 28, MIDI_BTN_H);
    vl_gfx_draw_text(g, ui->f_ui11, midi_label, tx, MIDI_BTN_Y + 4, vl_rgb(220, 224, 230));
    vl_gfx_reset_clip(g);
    int div_x = MIDI_BTN_X + MIDI_BTN_W - 22;
    vl_gfx_fill_rect(g, div_x, MIDI_BTN_Y + 5, 1, MIDI_BTN_H - 10, vl_rgba(52, 58, 66, 150));
    float acx = (float)(div_x + 11);
    float acy = (float)(MIDI_BTN_Y + MIDI_BTN_H / 2);
    uint32_t chev = ui->hover_midi_btn ? vl_rgb(196, 238, 92) : vl_rgb(158, 164, 174);
    vl_gfx_draw_line_aa(g, acx - 3.6f, acy - 1.6f, acx, acy + 2.0f, 1.4f, chev);
    vl_gfx_draw_line_aa(g, acx, acy + 2.0f, acx + 3.6f, acy - 1.6f, 1.4f, chev);

    vl_gfx_fill_round_rect(g, (float)METER_X, (float)(METER_Y + 1), (float)METER_W, (float)(METER_H - 2), 2.0f, vl_rgb(14, 16, 19));
    vl_gfx_draw_round_rect(g, (float)METER_X + 0.5f, (float)(METER_Y + 1.5f), (float)METER_W - 1.0f, (float)(METER_H - 3.0f), 2.0f, 1.0f, vl_rgb(48, 52, 60));
    draw_meter_bar(g, METER_X + 4, METER_Y + 4, METER_W - 8, 5, ui->meter_l);
    draw_meter_bar(g, METER_X + 4, METER_Y + 11, METER_W - 8, 5, ui->meter_r);

    char vbuf[32];
    float vol = vl_engine_get_volume(ui->eng);
    snprintf(vbuf, sizeof(vbuf), "VOL %d%%", (int)lroundf(vol * 100.0f));
    vl_gfx_draw_text(g, ui->f_ui11b, vbuf, VOL_LBL_X, BAR_Y + 5, vl_rgb(220, 224, 232));

    bool meg_on = vl_engine_is_fx_enabled(ui->eng);
    bool bc_on = vl_engine_is_auto_breath(ui->eng);
    draw_pill_toggle(g, ui->f_ui11, MEG_BTN_X, MEG_BTN_Y, MEG_BTN_W, MEG_BTN_H,
                     meg_on ? "MEG ON" : "MEG OFF", meg_on, ui->hover_meg_btn);
    draw_pill_toggle(g, ui->f_ui11, BC_BTN_X, BC_BTN_Y, BC_BTN_W, BC_BTN_H,
                     "AUTO BC", bc_on, ui->hover_bc_btn);

    int right_left = BC_BTN_X + BC_BTN_W + 10;
    if (vl_engine_smf_is_active(ui->eng)) {
        bool paused = vl_engine_smf_is_paused(ui->eng);
        bool finished = vl_engine_smf_is_finished(ui->eng);
        const char *btn_lbl = finished ? "REPLAY" : (paused ? "PLAY" : "PAUSE");
        draw_pill_toggle(g, ui->f_ui11, SMF_BTN_X, SMF_BTN_Y, SMF_BTN_W, SMF_BTN_H,
                         btn_lbl, !paused && !finished, ui->hover_smf_btn);
        double pos = vl_engine_smf_get_position_sec(ui->eng);
        double dur = vl_engine_smf_get_duration_sec(ui->eng);
        const char *name = vl_engine_smf_get_name(ui->eng);
        char sbuf[192];
        snprintf(sbuf, sizeof(sbuf), "%s  %d:%02d / %d:%02d",
                 name ? name : "MIDI",
                 (int)(pos / 60.0), (int)fmod(pos, 60.0),
                 (int)(dur / 60.0), (int)fmod(dur, 60.0));
        vl_gfx_draw_text(g, ui->f_ui11, sbuf, SMF_BTN_X + SMF_BTN_W + 8, BAR_Y + 5, vl_rgb(184, 212, 118));
        right_left = SMF_BTN_X + SMF_BTN_W + 240;
    }

    const char *st = vl_engine_get_status(ui->eng);
    char status_buf[192];
    if (st && st[0]) {
        snprintf(status_buf, sizeof(status_buf), "%s", st);
    } else {
        float sr = (float)vl_engine_get_sample_rate(ui->eng) / 1000.0f;
        float pk = ui->meter_l > ui->meter_r ? ui->meter_l : ui->meter_r;
        snprintf(status_buf, sizeof(status_buf), "VL70-m running  |  %.1f kHz stereo  |  peak %3.0f%%",
                 sr, pk * 100.0f);
    }
    int sw = vl_gfx_text_width(g, ui->f_ui11, status_buf);
    int sx = WIN_W - DOCK_PAD_X - sw;
    if (sx < right_left) sx = right_left;
    vl_gfx_draw_text(g, ui->f_ui11, status_buf, sx, BAR_Y + 5, vl_rgb(168, 174, 186));
}

static void render_frame(Vl70Gui *ui) {
    if (!ui->bg_valid) build_static_bg(ui);
    memcpy(ui->gfx.pixels, ui->bg_cache, (size_t)WIN_W * (size_t)WIN_H * sizeof(uint32_t));

    float pl = clampf(vl_engine_get_peak_left(ui->eng), 0.0f, 1.0f);
    float pr = clampf(vl_engine_get_peak_right(ui->eng), 0.0f, 1.0f);
    float fl = ui->meter_l * 0.78f;
    float fr = ui->meter_r * 0.78f;
    if (fl < 0.005f) fl = 0.0f;
    if (fr < 0.005f) fr = 0.0f;
    ui->meter_l = pl > fl ? pl : fl;
    ui->meter_r = pr > fr ? pr : fr;

    if (lcd_is_dirty(ui)) rebuild_lcd_frame(ui);
    for (int y = 0; y < LCD_GLASS_H; y++) {
        memcpy(&ui->gfx.pixels[(LCD_GLASS_Y + y) * WIN_W + LCD_GLASS_X],
               &ui->lcd_composed[y * LCD_GLASS_W],
               (size_t)LCD_GLASS_W * sizeof(uint32_t));
    }

    draw_knob(ui);

    for (int i = 0; i < 15; i++) {
        if (g_buttons[i].is_led) draw_led_button(ui, i);
        else draw_tactile_button(ui, i);
    }

    draw_piano_strip(ui);
    draw_utility_bar(ui);
}

static int hit_test_button(int x, int y) {
    for (int i = 0; i < 15; i++) {
        const Vl70BtnRect *b = &g_buttons[i];
        if (x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h) return i;
    }
    return -1;
}
static bool in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void set_knob_norm(Vl70Gui *ui, double val) {
    ui->knob_norm = clampd(val, 0.0, 1.0);
    float gain = (float)(KNOB_MAX_GAIN * ui->knob_norm * ui->knob_norm);
    vl_engine_set_volume(ui->eng, gain);
}

static void piano_play(Vl70Gui *ui, int next, int mouse_y) {
    int old = ui->piano_note;
    ui->piano_note = next;
    if (next >= 0) {
        int ly = mouse_y - PIANO_Y;
        int vel = clampi(40 + (87 * ly) / PIANO_H, 1, 127);
        vl_engine_send_midi_note(ui->eng, next, vel, true);
    }
    if (old >= 0) {
        /* Send NoteOff after NoteOn so drags are legato */
        vl_engine_send_midi_note(ui->eng, old, 0, false);
    }
}

static void show_midi_popup(Vl70Gui *ui) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    int sel = vl_engine_get_selected_midi_input(ui->eng);
    AppendMenuA(menu, MF_STRING | (sel < 0 ? MF_CHECKED : 0), CMD_MIDI_BASE, "MIDI IN: none");

    char names[32][128];
    int n = vl_engine_list_midi_inputs(names, 32);
    for (int i = 0; i < n; i++) {
        UINT flags = MF_STRING | (sel == i ? MF_CHECKED : 0);
        AppendMenuA(menu, flags, (UINT_PTR)(CMD_MIDI_BASE + 1 + i), names[i]);
    }

    POINT pt = { MIDI_BTN_X, MIDI_BTN_Y + MIDI_BTN_H };
    ClientToScreen(ui->hwnd, &pt);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             pt.x, pt.y, 0, ui->hwnd, NULL);
    DestroyMenu(menu);
    if (cmd >= CMD_MIDI_BASE) {
        int idx = cmd - CMD_MIDI_BASE - 1; /* -1 for none */
        vl_engine_select_midi_input(ui->eng, idx);
        InvalidateRect(ui->hwnd, NULL, FALSE);
    }
}

static int map_vk_to_btn_idx(WPARAM vk, bool shift) {
    switch (vk) {
    case VK_SPACE:  return 0;  /* PLAY */
    case 'E':       return 1;  /* EDIT */
    case 'U':       return 2;  /* UTILITY */
    case 'F':       return 3;  /* EFFECT */
    case 'M':       return 4;  /* MODE */
    case 'B':       return 5;  /* BREATH */
    case 'I':       return 6;  /* MIDI/WX */
    case 'P':       return shift ? 8 : 7; /* PART + / - */
    case VK_RETURN: return 9;  /* ENTER */
    case VK_LEFT:   return 10; /* SELECT - */
    case VK_RIGHT:  return 11; /* SELECT + */
    case VK_ESCAPE: return 12; /* EXIT */
    case VK_DOWN:   return 13; /* VALUE - */
    case VK_UP:     return 14; /* VALUE + */
    default:        return -1;
    }
}

static void press_btn(Vl70Gui *ui, int idx, bool is_mouse) {
    if (idx < 0 || idx >= 15) return;
    Vl70Panel *p = vl_engine_get_vl70_panel(ui->eng);
    if (is_mouse) {
        ui->mouse_down[idx] = true;
        ui->pulse_active[idx] = true;
        ui->press_start_ms[idx] = GetTickCount();
    } else {
        ui->key_down[idx] = true;
    }
    if (p) vl_vl70_panel_press(p, g_buttons[idx].key);
}

static void release_btn(Vl70Gui *ui, int idx, bool is_mouse) {
    if (idx < 0 || idx >= 15) return;
    Vl70Panel *p = vl_engine_get_vl70_panel(ui->eng);
    if (is_mouse) {
        ui->mouse_down[idx] = false;
        DWORD elapsed = GetTickCount() - ui->press_start_ms[idx];
        if (elapsed >= MIN_HOLD_MS) {
            ui->pulse_active[idx] = false;
            if (!ui->key_down[idx] && p) vl_vl70_panel_release(p, g_buttons[idx].key);
        }
    } else {
        ui->key_down[idx] = false;
        if (!ui->mouse_down[idx] && !ui->pulse_active[idx] && p) {
            vl_vl70_panel_release(p, g_buttons[idx].key);
        }
    }
}

static void tick_pulses(Vl70Gui *ui) {
    DWORD now = GetTickCount();
    Vl70Panel *p = vl_engine_get_vl70_panel(ui->eng);
    for (int i = 0; i < 15; i++) {
        if (ui->pulse_active[i] && !ui->mouse_down[i]) {
            if ((now - ui->press_start_ms[i]) >= MIN_HOLD_MS) {
                ui->pulse_active[i] = false;
                if (!ui->key_down[i] && p) vl_vl70_panel_release(p, g_buttons[i].key);
            }
        }
    }
}

static LRESULT CALLBACK vl70_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Vl70Gui *ui = (Vl70Gui *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return 0;
    }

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

    case WM_TIMER: {
        if (ui && wp == TIMER_ID) {
            tick_pulses(ui);
            InvalidateRect(hwnd, NULL, FALSE);
            if (ui->screenshot_path && !ui->screenshot_done) {
                double elapsed = (double)(GetTickCount() - ui->start_tick) / 1000.0;
                double wait_s = ui->screenshot_sec > 0.0 ? ui->screenshot_sec : 2.0;
                if (elapsed >= wait_s) {
                    ui->screenshot_done = true;
                    render_frame(ui);
                    ui->screenshot_ok = vl_gfx_save_png(ui->screenshot_path, ui->gfx.pixels, ui->gfx.width, ui->gfx.height);
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
            }
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!ui) break;
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        ui->hover_btn = hit_test_button(x, y);
        ui->knob_hover = in_rect(x, y, KNOB_X, KNOB_Y, KNOB_W, KNOB_H);
        ui->hover_midi_btn = in_rect(x, y, MIDI_BTN_X, MIDI_BTN_Y, MIDI_BTN_W, MIDI_BTN_H);
        ui->hover_meg_btn = in_rect(x, y, MEG_BTN_X, MEG_BTN_Y, MEG_BTN_W, MEG_BTN_H);
        ui->hover_bc_btn = in_rect(x, y, BC_BTN_X, BC_BTN_Y, BC_BTN_W, BC_BTN_H);
        ui->hover_smf_btn = vl_engine_smf_is_active(ui->eng) &&
                            in_rect(x, y, SMF_BTN_X, SMF_BTN_Y, SMF_BTN_W, SMF_BTN_H);

        if (ui->knob_drag) {
            double delta = (double)(ui->knob_drag_start_y - y) / 120.0;
            set_knob_norm(ui, ui->knob_drag_start_norm + delta);
        } else if (ui->piano_drag) {
            int n = piano_note_at(x, y);
            if (n != ui->piano_note) piano_play(ui, n, y);
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        if (!ui) break;
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        SetFocus(hwnd);

        int bi = hit_test_button(x, y);
        if (bi >= 0) {
            ui->active_btn = bi;
            press_btn(ui, bi, true);
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (in_rect(x, y, KNOB_X, KNOB_Y, KNOB_W, KNOB_H)) {
            ui->knob_drag = true;
            ui->knob_drag_start_y = y;
            ui->knob_drag_start_norm = ui->knob_norm;
            SetCapture(hwnd);
            return 0;
        }
        if (in_rect(x, y, PIANO_X, PIANO_Y, PIANO_W, PIANO_H)) {
            int n = piano_note_at(x, y);
            if (n >= 0) {
                ui->piano_drag = true;
                piano_play(ui, n, y);
                SetCapture(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        if (in_rect(x, y, MIDI_BTN_X, MIDI_BTN_Y, MIDI_BTN_W, MIDI_BTN_H)) {
            show_midi_popup(ui);
            return 0;
        }
        if (in_rect(x, y, MEG_BTN_X, MEG_BTN_Y, MEG_BTN_W, MEG_BTN_H)) {
            vl_engine_set_fx_enabled(ui->eng, !vl_engine_is_fx_enabled(ui->eng));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (in_rect(x, y, BC_BTN_X, BC_BTN_Y, BC_BTN_W, BC_BTN_H)) {
            vl_engine_set_auto_breath(ui->eng, !vl_engine_is_auto_breath(ui->eng));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (vl_engine_smf_is_active(ui->eng) &&
            in_rect(x, y, SMF_BTN_X, SMF_BTN_Y, SMF_BTN_W, SMF_BTN_H)) {
            if (vl_engine_smf_is_finished(ui->eng)) {
                vl_engine_smf_restart(ui->eng);
            } else {
                vl_engine_smf_set_paused(ui->eng, !vl_engine_smf_is_paused(ui->eng));
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        if (!ui) break;
        int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (in_rect(x, y, KNOB_X, KNOB_Y, KNOB_W, KNOB_H)) {
            set_knob_norm(ui, 0.5);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (!ui) break;
        if (ui->active_btn >= 0) {
            release_btn(ui, ui->active_btn, true);
            ui->active_btn = -1;
        }
        if (ui->knob_drag) {
            ui->knob_drag = false;
        }
        if (ui->piano_drag) {
            ui->piano_drag = false;
            piano_play(ui, -1, 0);
        }
        ReleaseCapture();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (!ui) break;
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (in_rect(pt.x, pt.y, KNOB_X, KNOB_Y, KNOB_W, KNOB_H)) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            set_knob_norm(ui, ui->knob_norm + ((double)delta / 120.0) * 0.04);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }

    case WM_KEYDOWN: {
        if (!ui) break;
        if (lp & (1L << 30)) return 0; /* ignore auto-repeat */
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int idx = map_vk_to_btn_idx(wp, shift);
        if (idx >= 0) {
            press_btn(ui, idx, false);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }

    case WM_KEYUP: {
        if (!ui) break;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int idx = map_vk_to_btn_idx(wp, shift);
        if (idx >= 0) {
            release_btn(ui, idx, false);
            /* If Shift changed between down and up on 'P', release both PART buttons */
            if (wp == 'P') {
                release_btn(ui, 7, false);
                release_btn(ui, 8, false);
            }
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        break;
    }

    case WM_CLOSE: {
        KillTimer(hwnd, TIMER_ID);
        if (ui && !ui->stopped) {
            ui->stopped = true;
            vl_engine_stop_and_save(ui->eng);
        }
        DestroyWindow(hwnd);
        return 0;
    }

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

int vl_gui_run_vl70(VlEngine *eng, const char *screenshot_path, double screenshot_sec) {
    if (!eng) return 1;

    Vl70Gui ui;
    memset(&ui, 0, sizeof(ui));
    ui.eng = eng;
    ui.hover_btn = -1;
    ui.active_btn = -1;
    ui.piano_note = -1;
    ui.screenshot_path = screenshot_path;
    ui.screenshot_sec = screenshot_sec;
    ui.start_tick = GetTickCount();

    float init_vol = vl_engine_get_volume(eng);
    if (init_vol < 0.0f) init_vol = 1.0f;
    ui.knob_norm = clampd(sqrt((double)init_vol / KNOB_MAX_GAIN), 0.0, 1.0);

    HINSTANCE hinst = GetModuleHandleW(NULL);
    static const wchar_t *CLS_NAME = L"VLEmu_VL70m_Panel";

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = vl70_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)); /* IDC_ARROW */
    wc.hbrBackground = NULL;
    wc.lpszClassName = CLS_NAME;
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr = { 0, 0, WIN_W, WIN_H };
    AdjustWindowRect(&wr, style, FALSE);

    HWND hwnd = CreateWindowExW(
        0, CLS_NAME, L"Yamaha VL70-m", style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, hinst, &ui);
    if (!hwnd) return 1;
    ui.hwnd = hwnd;

    HDC wdc = GetDC(hwnd);
    bool gfx_ok = vl_gfx_init(&ui.gfx, wdc, WIN_W, WIN_H);
    ReleaseDC(hwnd, wdc);
    if (!gfx_ok) {
        DestroyWindow(hwnd);
        return 1;
    }

    ui.bg_cache     = (uint32_t *)malloc((size_t)WIN_W * (size_t)WIN_H * sizeof(uint32_t));
    ui.lcd_glass    = (uint32_t *)malloc((size_t)LCD_GLASS_W * (size_t)LCD_GLASS_H * sizeof(uint32_t));
    ui.lcd_seg      = (uint32_t *)malloc((size_t)LCD_GLASS_W * (size_t)LCD_GLASS_H * sizeof(uint32_t));
    ui.lcd_composed = (uint32_t *)malloc((size_t)LCD_GLASS_W * (size_t)LCD_GLASS_H * sizeof(uint32_t));
    if (!ui.bg_cache || !ui.lcd_glass || !ui.lcd_seg || !ui.lcd_composed) {
        free(ui.bg_cache); free(ui.lcd_glass); free(ui.lcd_seg); free(ui.lcd_composed);
        vl_gfx_destroy(&ui.gfx);
        DestroyWindow(hwnd);
        return 1;
    }

    ui.f_lbl10   = vl_gfx_create_font(L"Segoe UI", 10.0f, FW_BOLD);
    ui.f_btn95   = vl_gfx_create_font(L"Segoe UI",  9.5f, FW_BOLD);
    ui.f_name    = vl_gfx_create_font(L"Segoe UI", 20.0f, FW_BOLD);
    ui.f_sub82   = vl_gfx_create_font(L"Segoe UI",  8.2f, FW_NORMAL);
    ui.f_side75  = vl_gfx_create_font(L"Segoe UI",  7.5f, FW_BOLD);
    ui.f_bot80   = vl_gfx_create_font(L"Segoe UI",  8.0f, FW_NORMAL);
    ui.f_ui11    = vl_gfx_create_font(L"Segoe UI", 11.0f, FW_NORMAL);
    ui.f_ui11b   = vl_gfx_create_font(L"Segoe UI", 11.0f, FW_BOLD);
    ui.f_piano85 = vl_gfx_create_font(L"Segoe UI",  8.5f, FW_BOLD);
    ui.f_small75 = vl_gfx_create_font(L"Segoe UI",  7.5f, FW_BOLD);

    compute_lcd_transform(&ui);
    build_lcd_glass(&ui);
    build_static_bg(&ui);
    render_frame(&ui);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    SetTimer(hwnd, TIMER_ID, TIMER_MS, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (!ui.stopped) {
        ui.stopped = true;
        vl_engine_stop_and_save(eng);
    }

    DeleteObject(ui.f_lbl10);
    DeleteObject(ui.f_btn95);
    DeleteObject(ui.f_name);
    DeleteObject(ui.f_sub82);
    DeleteObject(ui.f_side75);
    DeleteObject(ui.f_bot80);
    DeleteObject(ui.f_ui11);
    DeleteObject(ui.f_ui11b);
    DeleteObject(ui.f_piano85);
    DeleteObject(ui.f_small75);

    free(ui.bg_cache);
    free(ui.lcd_glass);
    free(ui.lcd_seg);
    free(ui.lcd_composed);
    vl_gfx_destroy(&ui.gfx);
    return screenshot_path && !ui.screenshot_ok ? 1 : 0;
}
