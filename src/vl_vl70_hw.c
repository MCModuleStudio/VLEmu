#include "vl_vl70_hw.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void vl_vl70_lcd_init(Vl70MuLcd *lcd) {
    memset(lcd, 0, sizeof(*lcd));
    memset(lcd->ddram, ' ', sizeof(lcd->ddram));
    lcd->increment = true;
    lcd->display_on = true;
    lcd->data_latch = 0xFF;
    lcd->prev_p6 = 0xFF;
}

void vl_vl70_lcd_reset(Vl70MuLcd *lcd) {
    vl_vl70_lcd_init(lcd);
}

static void lcd_execute(Vl70MuLcd *lcd, int command) {
    command &= 0xFF;
    if (command & 0x80) {
        lcd->cgram_selected = false;
        lcd->address = command & 0x7F;
    } else if (command & 0x40) {
        lcd->cgram_selected = true;
        lcd->address = command & 0x3F;
    } else if (command == 0x01) {
        memset(lcd->ddram, ' ', sizeof(lcd->ddram));
        lcd->address = 0;
        lcd->cgram_selected = false;
    } else if (command == 0x02 || command == 0x03) {
        lcd->address = 0;
        lcd->cgram_selected = false;
    } else if ((command & 0xFC) == 0x04) {
        lcd->increment = (command & 2) != 0;
    } else if ((command & 0xF8) == 0x08) {
        lcd->display_on = (command & 4) != 0;
    } else if ((command & 0xF0) == 0x10) {
        int delta = (command & 4) ? 1 : -1;
        if (command & 8) {
            int mask = lcd->cgram_selected ? 0x3F : 0x7F;
            lcd->address = (lcd->address + delta) & mask;
        }
    }
}

static void lcd_write_data(Vl70MuLcd *lcd, int value) {
    if (lcd->cgram_selected) {
        lcd->cgram[lcd->address & 0x3F] = (uint8_t)(value & 0x1F);
        lcd->address = (lcd->address + (lcd->increment ? 1 : -1)) & 0x3F;
    } else {
        lcd->ddram[lcd->address & 0x7F] = (uint8_t)(value & 0xFF);
        lcd->address = (lcd->address + (lcd->increment ? 1 : -1)) & 0x7F;
    }
}

void vl_vl70_lcd_write_data_port(Vl70MuLcd *lcd, uint8_t value) {
    lcd->data_latch = value;
}

void vl_vl70_lcd_write_p6(Vl70MuLcd *lcd, uint8_t value) {
    uint8_t now = value;
    bool falling_e = (lcd->prev_p6 & 1) != 0 && (now & 1) == 0;
    if (falling_e && (now & 2) == 0) {
        lcd->strobes++;
        if (now & 4) lcd_write_data(lcd, lcd->data_latch);
        else         lcd_execute(lcd, lcd->data_latch);
    }
    lcd->prev_p6 = now;
}

int vl_vl70_lcd_char_at(const Vl70MuLcd *lcd, int cell) {
    int a = cell & 0x3F;
    int addr = a < 0x28 ? a : (0x40 + a - 0x28);
    return lcd->ddram[addr];
}

int vl_vl70_lcd_custom_row(const Vl70MuLcd *lcd, int glyph, int row) {
    return lcd->cgram[((glyph & 7) << 3) | (row & 7)] & 0x1F;
}

bool vl_vl70_lcd_display_on(const Vl70MuLcd *lcd) {
    return lcd->display_on;
}

uint64_t vl_vl70_lcd_strobe_count(const Vl70MuLcd *lcd) {
    return lcd->strobes;
}

void vl_vl70_lcd_get_line(const Vl70MuLcd *lcd, int row, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    int start = (row == 0) ? 0 : 0x40;
    size_t n = out_sz - 1 < 40 ? out_sz - 1 : 40;
    memcpy(out, lcd->ddram + start, n);
    out[n] = '\0';
}

void vl_vl70_lcd_get_text(const Vl70MuLcd *lcd, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (out_sz >= 82) {
        memcpy(out, lcd->ddram, 40);
        out[40] = '\n';
        memcpy(out + 41, lcd->ddram + 0x40, 40);
        out[81] = '\0';
    } else {
        vl_vl70_lcd_get_line(lcd, 0, out, out_sz);
    }
}

bool vl_vl70_load_cgrom(const char *path, uint8_t out_cgrom[4096]) {
    if (!path || !out_cgrom) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    size_t got = fread(out_cgrom, 1, 4096, fp);
    fclose(fp);
    return got == 4096;
}

#define VL70_LED_DDR   0xFFFFD4u
#define VL70_LED_PORT  0xFFFFD6u
#define VL70_P6_DDR    0xFFFFC9u
#define VL70_P6        0xFFFFCBu
#define VL70_LCD_DATA  0xFFFFD3u
#define VL70_SCAN_DDR  0xFFFFD5u
#define VL70_SCAN_PORT 0xFFFFD7u

void vl_vl70_panel_init(Vl70Panel *p, Vl70MuLcd *lcd) {
    memset(p, 0, sizeof(*p));
    p->lcd = lcd;
    p->led_out = 0xFF;
    p->p6_out = 0xFF;
    p->scan_out = 0xFF;
}

bool vl_vl70_panel_led_on(const Vl70Panel *p, int key) {
    int mask = 0;
    switch (key) {
        case VL70_BTN_PLAY:    mask = 0x04; break;
        case VL70_BTN_EFFECT:  mask = 0x08; break;
        case VL70_BTN_EDIT:    mask = 0x10; break;
        case VL70_BTN_MODE:    mask = 0x20; break;
        case VL70_BTN_UTILITY: mask = 0x40; break;
        case VL70_BTN_BREATH:  mask = 0x80; break;
        default: return false;
    }
    return (p->led_ddr & (~p->led_out) & mask) != 0;
}

void vl_vl70_panel_write(Vl70Panel *p, uint32_t address, uint8_t value) {
    uint32_t a = address & 0xFFFFFFu;
    switch (a) {
        case VL70_LED_DDR:  p->led_ddr = value; break;
        case VL70_LED_PORT: p->led_out = value; break;
        case VL70_P6_DDR:   p->p6_ddr = value; break;
        case VL70_P6:
            p->p6_out = value;
            if (p->lcd) vl_vl70_lcd_write_p6(p->lcd, value);
            break;
        case VL70_LCD_DATA:
            if (p->lcd) vl_vl70_lcd_write_data_port(p->lcd, value);
            break;
        case VL70_SCAN_DDR:  p->scan_ddr = value; break;
        case VL70_SCAN_PORT: p->scan_out = value; break;
        default: break;
    }
}

uint8_t vl_vl70_panel_port_value(const Vl70Panel *p, uint32_t address, uint8_t hw_value) {
    static const int select_bits[3] = { 0, 1, 7 };
    uint32_t a = address & 0xFFFFFFu;
    if (a == VL70_LED_PORT) return (uint8_t)((p->led_out & p->led_ddr) | (hw_value & ~p->led_ddr));
    if (a == VL70_P6_DDR)   return p->p6_ddr;
    if (a == VL70_P6)       return (uint8_t)((p->p6_out & p->p6_ddr) | (hw_value & ~p->p6_ddr));
    if (a == VL70_SCAN_DDR) return p->scan_ddr;
    if (a != VL70_SCAN_PORT) return hw_value;

    int output = p->scan_out & 0x83;
    int inputs = 0x7C;
    int rows = 0;
    for (int row = 0; row < 3; row++) {
        if ((output & (1 << select_bits[row])) == 0) rows |= 1 << row;
    }
    for (int k = 0; k < VL70_BTN_COUNT; k++) {
        if ((p->keys_mask & (1u << k)) && (rows & (1 << (k / 5)))) {
            inputs &= ~(1 << (2 + (k % 5)));
        }
    }
    return (uint8_t)(output | inputs);
}

uint8_t vl_vl70_panel_read(const Vl70Panel *p, uint32_t address) {
    return vl_vl70_panel_port_value(p, address, 0xFF);
}

void vl_vl70_panel_press(Vl70Panel *p, int key) {
    if (key >= 0 && key < VL70_BTN_COUNT) p->keys_mask |= (1u << key);
}

void vl_vl70_panel_release(Vl70Panel *p, int key) {
    if (key >= 0 && key < VL70_BTN_COUNT) p->keys_mask &= ~(1u << key);
}

void vl_vl70_panel_release_all(Vl70Panel *p) {
    p->keys_mask = 0;
}

bool vl_vl70_panel_key_down(const Vl70Panel *p, int key) {
    if (key < 0 || key >= VL70_BTN_COUNT) return false;
    return (p->keys_mask & (1u << key)) != 0;
}

typedef struct { double a, b, c, d, e, f; } Mat2D;

static Mat2D mat_identity(void) { Mat2D m = {1, 0, 0, 1, 0, 0}; return m; }

static Mat2D mat_mul(Mat2D p, Mat2D q) {
    Mat2D r;
    r.a = p.a * q.a + p.c * q.b;
    r.b = p.b * q.a + p.d * q.b;
    r.c = p.a * q.c + p.c * q.d;
    r.d = p.b * q.c + p.d * q.d;
    r.e = p.a * q.e + p.c * q.f + p.e;
    r.f = p.b * q.e + p.d * q.f + p.f;
    return r;
}

static Vl70SvgPoint mat_apply(Mat2D m, double x, double y) {
    Vl70SvgPoint pt;
    pt.x = (float)(m.a * x + m.c * y + m.e);
    pt.y = (float)(m.b * x + m.d * y + m.f);
    return pt;
}

static int svg_push_pt(Vl70MuLcdSvg *svg, Vl70SvgPoint pt) {
    if (svg->point_count >= svg->point_cap) {
        size_t nc = svg->point_cap ? svg->point_cap * 2 : 4096;
        Vl70SvgPoint *np = (Vl70SvgPoint *)realloc(svg->points, nc * sizeof(Vl70SvgPoint));
        if (!np) return -1;
        svg->points = np;
        svg->point_cap = nc;
    }
    svg->points[svg->point_count++] = pt;
    return 0;
}

static int svg_push_contour(Vl70MuLcdSvg *svg, uint32_t first_pt, uint32_t pt_count) {
    if (pt_count < 2) return 0;
    if (svg->contour_count >= svg->contour_cap) {
        size_t nc = svg->contour_cap ? svg->contour_cap * 2 : 1024;
        Vl70SvgContour *ns = (Vl70SvgContour *)realloc(svg->contours, nc * sizeof(Vl70SvgContour));
        if (!ns) return -1;
        svg->contours = ns;
        svg->contour_cap = nc;
    }
    Vl70SvgContour *c = &svg->contours[svg->contour_count++];
    c->first_point = first_pt;
    c->point_count = pt_count;
    return 0;
}

static int svg_push_seg(Vl70MuLcdSvg *svg, uint32_t first_c, uint32_t c_count,
                        int cell, int row, int bit, bool cutout) {
    if (c_count == 0) return 0;
    if (svg->segment_count >= svg->segment_cap) {
        size_t nc = svg->segment_cap ? svg->segment_cap * 2 : 2048;
        Vl70SvgSegment *ns = (Vl70SvgSegment *)realloc(svg->segments, nc * sizeof(Vl70SvgSegment));
        if (!ns) return -1;
        svg->segments = ns;
        svg->segment_cap = nc;
    }
    float min_x = FLT_MAX, min_y = FLT_MAX, max_x = -FLT_MAX, max_y = -FLT_MAX;
    for (uint32_t ci = 0; ci < c_count; ci++) {
        const Vl70SvgContour *ct = &svg->contours[first_c + ci];
        for (uint32_t pi = 0; pi < ct->point_count; pi++) {
            const Vl70SvgPoint *pt = &svg->points[ct->first_point + pi];
            if (pt->x < min_x) min_x = pt->x;
            if (pt->y < min_y) min_y = pt->y;
            if (pt->x > max_x) max_x = pt->x;
            if (pt->y > max_y) max_y = pt->y;
        }
    }
    Vl70SvgSegment *s = &svg->segments[svg->segment_count++];
    s->first_contour = first_c;
    s->contour_count = c_count;
    s->min_x = min_x;
    s->min_y = min_y;
    s->max_x = max_x;
    s->max_y = max_y;
    s->cell = (uint8_t)cell;
    s->row = (uint8_t)row;
    s->bit = (uint8_t)bit;
    s->cutout = cutout ? 1 : 0;
    return 0;
}

static int parse_label(const char *tag, int *cell, int *row, int *bit) {
    if (!tag || strlen(tag) != 7) return 0;
    if (tag[0] != '0' || tag[3] != '.' || tag[5] != '.') return 0;
    if (tag[1] < '0' || tag[1] > '3') return 0;
    if (!isxdigit((unsigned char)tag[2])) return 0;
    if (tag[4] < '0' || tag[4] > '7') return 0;
    if (tag[6] < '0' || tag[6] > '4') return 0;
    char hex[4] = { tag[0], tag[1], tag[2], '\0' };
    *cell = (int)strtol(hex, NULL, 16);
    *row = tag[4] - '0';
    *bit = tag[6] - '0';
    return 1;
}

static Mat2D parse_transform(const char *spec) {
    Mat2D m = mat_identity();
    if (!spec) return m;
    const char *lp = strchr(spec, '(');
    if (!lp) return m;
    double a[6] = {0};
    int n = 0;
    const char *p = lp + 1;
    while (*p && *p != ')' && n < 6) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
        if (*p == ')' || !*p) break;
        char *endp = NULL;
        double v = strtod(p, &endp);
        if (endp == p) break;
        a[n++] = v;
        p = endp;
    }
    if (strncmp(spec, "matrix", 6) == 0 && n == 6) {
        m.a = a[0]; m.b = a[1]; m.c = a[2]; m.d = a[3]; m.e = a[4]; m.f = a[5];
    } else if (strncmp(spec, "scale", 5) == 0 && n >= 1) {
        m.a = a[0];
        m.d = (n >= 2) ? a[1] : a[0];
    }
    return m;
}

static void parse_path_into(Vl70MuLcdSvg *svg, const char *d, Mat2D m,
                            uint32_t *out_first_c, uint32_t *out_c_count) {
    *out_first_c = (uint32_t)svg->contour_count;
    *out_c_count = 0;
    if (!d) return;

    const char *p = d;
    char cmd = 0;
    double cx = 0, cy = 0, sx = 0, sy = 0;
    uint32_t ct_start = (uint32_t)svg->point_count;
    bool in_ct = false;

    while (*p) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;
        if (isalpha((unsigned char)*p)) {
            cmd = *p++;
            while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        }
        char lc = (char)tolower((unsigned char)cmd);
        bool rel = islower((unsigned char)cmd) != 0;
        if (lc == 'z') {
            if (in_ct) {
                uint32_t cnt = (uint32_t)svg->point_count - ct_start;
                if (cnt >= 2) {
                    svg_push_contour(svg, ct_start, cnt);
                    (*out_c_count)++;
                }
                in_ct = false;
            }
            cx = sx; cy = sy;
            cmd = 0;
            continue;
        }
        if (lc == 'm') {
            char *e1 = NULL, *e2 = NULL;
            double x = strtod(p, &e1); if (e1 == p) break;
            p = e1; while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            double y = strtod(p, &e2); if (e2 == p) break;
            p = e2;
            if (in_ct) {
                uint32_t cnt = (uint32_t)svg->point_count - ct_start;
                if (cnt >= 2) {
                    svg_push_contour(svg, ct_start, cnt);
                    (*out_c_count)++;
                }
            }
            cx = rel ? (cx + x) : x;
            cy = rel ? (cy + y) : y;
            sx = cx; sy = cy;
            ct_start = (uint32_t)svg->point_count;
            in_ct = true;
            svg_push_pt(svg, mat_apply(m, cx, cy));
            cmd = rel ? 'l' : 'L';
        } else if (lc == 'l') {
            char *e1 = NULL, *e2 = NULL;
            double x = strtod(p, &e1); if (e1 == p) break;
            p = e1; while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            double y = strtod(p, &e2); if (e2 == p) break;
            p = e2;
            cx = rel ? (cx + x) : x;
            cy = rel ? (cy + y) : y;
            svg_push_pt(svg, mat_apply(m, cx, cy));
        } else if (lc == 'h') {
            char *e1 = NULL;
            double x = strtod(p, &e1); if (e1 == p) break;
            p = e1;
            cx = rel ? (cx + x) : x;
            svg_push_pt(svg, mat_apply(m, cx, cy));
        } else if (lc == 'v') {
            char *e1 = NULL;
            double y = strtod(p, &e1); if (e1 == p) break;
            p = e1;
            cy = rel ? (cy + y) : y;
            svg_push_pt(svg, mat_apply(m, cx, cy));
        } else if (lc == 'c') {
            double vals[6];
            int ok = 1;
            for (int k = 0; k < 6; k++) {
                while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') p++;
                char *ep = NULL;
                vals[k] = strtod(p, &ep);
                if (ep == p) { ok = 0; break; }
                p = ep;
            }
            if (!ok) break;
            double x0 = cx, y0 = cy;
            double x1 = rel ? cx + vals[0] : vals[0], y1 = rel ? cy + vals[1] : vals[1];
            double x2 = rel ? cx + vals[2] : vals[2], y2 = rel ? cy + vals[3] : vals[3];
            double x3 = rel ? cx + vals[4] : vals[4], y3 = rel ? cy + vals[5] : vals[5];
            for (int s = 1; s <= 4; s++) {
                double t = (double)s / 4.0, u = 1.0 - t;
                double px = u*u*u*x0 + 3*u*u*t*x1 + 3*u*t*t*x2 + t*t*t*x3;
                double py = u*u*u*y0 + 3*u*u*t*y1 + 3*u*t*t*y2 + t*t*t*y3;
                svg_push_pt(svg, mat_apply(m, px, py));
            }
            cx = x3; cy = y3;
        } else if (lc == 'q') {
            double vals[4];
            int ok = 1;
            for (int k = 0; k < 4; k++) {
                while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') p++;
                char *ep = NULL;
                vals[k] = strtod(p, &ep);
                if (ep == p) { ok = 0; break; }
                p = ep;
            }
            if (!ok) break;
            double x0 = cx, y0 = cy;
            double x1 = rel ? cx + vals[0] : vals[0], y1 = rel ? cy + vals[1] : vals[1];
            double x2 = rel ? cx + vals[2] : vals[2], y2 = rel ? cy + vals[3] : vals[3];
            for (int s = 1; s <= 4; s++) {
                double t = (double)s / 4.0, u = 1.0 - t;
                double px = u*u*x0 + 2*u*t*x1 + t*t*x2;
                double py = u*u*y0 + 2*u*t*y1 + t*t*y2;
                svg_push_pt(svg, mat_apply(m, px, py));
            }
            cx = x2; cy = y2;
        } else {
            break;
        }
    }

    if (in_ct) {
        uint32_t cnt = (uint32_t)svg->point_count - ct_start;
        if (cnt >= 2) {
            svg_push_contour(svg, ct_start, cnt);
            (*out_c_count)++;
        }
    }
}

static char *extract_attr(const char *s, const char *end, const char *name) {
    size_t nlen = strlen(name);
    const char *p = s;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p + nlen + 1 >= end) break;
        const char *ns = p;
        while (p < end && *p != '=' && !isspace((unsigned char)*p)) p++;
        size_t len = (size_t)(p - ns);
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end || *p != '=') {
            if (p < end) p++;
            continue;
        }
        p++;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) break;
        char q = (*p == '"' || *p == '\'') ? *p++ : 0;
        const char *vs = p;
        if (q) {
            while (p < end && *p != q) p++;
        } else {
            while (p < end && !isspace((unsigned char)*p)) p++;
        }
        const char *ve = p;
        if (q && p < end) p++;
        if (len == nlen && memcmp(ns, name, nlen) == 0) {
            size_t vl = (size_t)(ve - vs);
            char *out = (char *)malloc(vl + 1);
            if (!out) return NULL;
            memcpy(out, vs, vl);
            out[vl] = '\0';
            return out;
        }
    }
    return NULL;
}

typedef struct {
    Mat2D mat;
    char tag[16];
    bool skip;
    /* Deferred rect/path waiting for possible child <title> before closing */
    bool pending_shape;
    bool pending_is_rect;
    bool pending_cutout;
    uint32_t pending_ct0;
    uint32_t pending_ctc;
} SvgFrame;

static void flush_pending_shape(Vl70MuLcdSvg *svg, SvgFrame *fr) {
    if (!fr->pending_shape) return;
    fr->pending_shape = false;
    int cell = 0, row = 0, bit = 0;
    if (parse_label(fr->tag, &cell, &row, &bit)) {
        svg_push_seg(svg, fr->pending_ct0, fr->pending_ctc, cell, row, bit, fr->pending_cutout);
    }
}

bool vl_vl70_svg_load(Vl70MuLcdSvg *svg, const char *path) {
    if (!svg || !path) return false;
    memset(svg, 0, sizeof(*svg));

    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    if (sz <= 0) { fclose(fp); return false; }
    rewind(fp);
    char *xml = (char *)malloc((size_t)sz + 1);
    if (!xml) { fclose(fp); return false; }
    size_t got = fread(xml, 1, (size_t)sz, fp);
    fclose(fp);
    xml[got] = '\0';

    SvgFrame stack[32];
    memset(stack, 0, sizeof(stack));
    int sp = 0;
    int too_deep = 0;
    stack[0].mat = mat_identity();

    const char *p = xml;
    while ((p = strchr(p, '<')) != NULL) {
        p++;
        if (*p == '?' || *p == '!') {
            if (strncmp(p, "!--", 3) == 0) {
                const char *ce = strstr(p + 3, "-->");
                p = ce ? (ce + 3) : (xml + got);
            } else {
                const char *gt = strchr(p, '>');
                p = gt ? (gt + 1) : (xml + got);
            }
            continue;
        }
        bool closing = (*p == '/');
        if (closing) p++;

        const char *gt = strchr(p, '>');
        if (!gt) break;
        bool self_close = (!closing && gt > p && *(gt - 1) == '/');
        const char *tag_end = self_close ? (gt - 1) : gt;

        const char *ns = p;
        while (p < tag_end && !isspace((unsigned char)*p)) p++;
        char elem[24];
        size_t elen = (size_t)(p - ns);
        if (elen >= sizeof(elem)) elen = sizeof(elem) - 1;
        memcpy(elem, ns, elen);
        elem[elen] = '\0';
        const char *local = strchr(elem, ':');
        local = local ? (local + 1) : elem;

        if (closing) {
            if (too_deep > 0) {
                too_deep--;
            } else if (sp > 0) {
                flush_pending_shape(svg, &stack[sp]);
                sp--;
            }
            p = gt + 1;
            continue;
        }

        if (strcmp(local, "title") == 0) {
            if (!self_close && !stack[sp].skip) {
                const char *close_t = strstr(gt + 1, "</");
                if (close_t) {
                    const char *ts = gt + 1;
                    const char *te = close_t;
                    while (ts < te && isspace((unsigned char)*ts)) ts++;
                    while (te > ts && isspace((unsigned char)*(te - 1))) te--;
                    size_t tl = (size_t)(te - ts);
                    if (tl < sizeof(stack[sp].tag)) {
                        memcpy(stack[sp].tag, ts, tl);
                        stack[sp].tag[tl] = '\0';
                    }
                    const char *cgt = strchr(close_t, '>');
                    p = cgt ? (cgt + 1) : (xml + got);
                    continue;
                }
            }
            p = gt + 1;
            continue;
        }

        bool is_skip = stack[sp].skip ||
                       strcmp(local, "defs") == 0 ||
                       strcmp(local, "metadata") == 0 ||
                       strcmp(local, "namedview") == 0 ||
                       strcmp(local, "flowRoot") == 0;

        Mat2D cur_mat = stack[sp].mat;
        char *tr = extract_attr(p, tag_end, "transform");
        if (tr) {
            cur_mat = mat_mul(cur_mat, parse_transform(tr));
            free(tr);
        }

        if (strcmp(local, "svg") == 0) {
            char *ws = extract_attr(p, tag_end, "width");
            char *hs = extract_attr(p, tag_end, "height");
            if (ws) { svg->width = strtod(ws, NULL); free(ws); }
            if (hs) { svg->height = strtod(hs, NULL); free(hs); }
        }

        bool is_rect = (!is_skip && strcmp(local, "rect") == 0);
        bool is_path = (!is_skip && strcmp(local, "path") == 0);
        bool pending_shape = false;
        bool pending_cutout = false;
        uint32_t pending_ct0 = 0, pending_ctc = 0;

        if (is_rect || is_path) {
            char *style = extract_attr(p, tag_end, "style");
            pending_cutout = (style && strstr(style, "fill:#ffffff") != NULL);
            free(style);

            if (is_rect) {
                char *xs = extract_attr(p, tag_end, "x");
                char *ys = extract_attr(p, tag_end, "y");
                char *ws = extract_attr(p, tag_end, "width");
                char *hs = extract_attr(p, tag_end, "height");
                double x = xs ? strtod(xs, NULL) : 0.0;
                double y = ys ? strtod(ys, NULL) : 0.0;
                double w = ws ? strtod(ws, NULL) : 0.0;
                double h = hs ? strtod(hs, NULL) : 0.0;
                free(xs); free(ys); free(ws); free(hs);
                uint32_t pt0 = (uint32_t)svg->point_count;
                pending_ct0 = (uint32_t)svg->contour_count;
                pending_ctc = 1;
                svg_push_pt(svg, mat_apply(cur_mat, x, y));
                svg_push_pt(svg, mat_apply(cur_mat, x + w, y));
                svg_push_pt(svg, mat_apply(cur_mat, x + w, y + h));
                svg_push_pt(svg, mat_apply(cur_mat, x, y + h));
                svg_push_contour(svg, pt0, 4);
                pending_shape = true;
            } else {
                char *d = extract_attr(p, tag_end, "d");
                if (d) {
                    parse_path_into(svg, d, cur_mat, &pending_ct0, &pending_ctc);
                    free(d);
                    pending_shape = (pending_ctc > 0);
                }
            }
        }

        if (self_close) {
            if (pending_shape) {
                SvgFrame tmp;
                memset(&tmp, 0, sizeof(tmp));
                memcpy(tmp.tag, stack[sp].tag, sizeof(tmp.tag));
                tmp.pending_shape = true;
                tmp.pending_cutout = pending_cutout;
                tmp.pending_ct0 = pending_ct0;
                tmp.pending_ctc = pending_ctc;
                flush_pending_shape(svg, &tmp);
            }
        } else if (sp < 31) {
            sp++;
            memset(&stack[sp], 0, sizeof(stack[sp]));
            stack[sp].mat = cur_mat;
            memcpy(stack[sp].tag, stack[sp - 1].tag, sizeof(stack[sp].tag));
            stack[sp].skip = is_skip;
            stack[sp].pending_shape = pending_shape;
            stack[sp].pending_is_rect = is_rect;
            stack[sp].pending_cutout = pending_cutout;
            stack[sp].pending_ct0 = pending_ct0;
            stack[sp].pending_ctc = pending_ctc;
        } else {
            too_deep++;
        }

        p = gt + 1;
    }

    free(xml);
    return svg->segment_count > 0;
}

void vl_vl70_svg_free(Vl70MuLcdSvg *svg) {
    if (!svg) return;
    free(svg->segments);
    free(svg->contours);
    free(svg->points);
    memset(svg, 0, sizeof(*svg));
}
