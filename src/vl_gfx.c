#include "vl_gfx.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline float vl_clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int vl_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

bool vl_gfx_init(VlGfx *g, HDC ref_dc, int w, int h) {
    memset(g, 0, sizeof(*g));
    if (w <= 0 || h <= 0) return false;
    g->width = w;
    g->height = h;
    g->clip_x0 = 0;
    g->clip_y0 = 0;
    g->clip_x1 = w;
    g->clip_y1 = h;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; /* top-down DIB */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    g->hdc = CreateCompatibleDC(ref_dc);
    if (!g->hdc) return false;

    void *bits = NULL;
    g->bmp = CreateDIBSection(g->hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!g->bmp || !bits) {
        DeleteDC(g->hdc);
        g->hdc = NULL;
        return false;
    }
    g->pixels = (uint32_t *)bits;
    g->old_bmp = (HBITMAP)SelectObject(g->hdc, g->bmp);
    SetBkMode(g->hdc, TRANSPARENT);
    return true;
}

void vl_gfx_destroy(VlGfx *g) {
    if (!g) return;
    if (g->hdc && g->old_bmp) {
        SelectObject(g->hdc, g->old_bmp);
        g->old_bmp = NULL;
    }
    if (g->bmp) {
        DeleteObject(g->bmp);
        g->bmp = NULL;
    }
    if (g->hdc) {
        DeleteDC(g->hdc);
        g->hdc = NULL;
    }
    g->pixels = NULL;
    g->width = g->height = 0;
}

void vl_gfx_blit(const VlGfx *g, HDC dst_dc, int dst_x, int dst_y) {
    if (!g || !g->hdc || !dst_dc) return;
    BitBlt(dst_dc, dst_x, dst_y, g->width, g->height, g->hdc, 0, 0, SRCCOPY);
}

void vl_gfx_reset_clip(VlGfx *g) {
    g->clip_x0 = 0;
    g->clip_y0 = 0;
    g->clip_x1 = g->width;
    g->clip_y1 = g->height;
}

void vl_gfx_set_clip(VlGfx *g, int x, int y, int w, int h) {
    g->clip_x0 = vl_clampi(x, 0, g->width);
    g->clip_y0 = vl_clampi(y, 0, g->height);
    g->clip_x1 = vl_clampi(x + w, g->clip_x0, g->width);
    g->clip_y1 = vl_clampi(y + h, g->clip_y0, g->height);
}

static inline uint32_t blend_over(uint32_t dst, uint32_t src, int alpha) {
    if (alpha <= 0) return dst;
    if (alpha >= 255) return 0xFF000000u | (src & 0x00FFFFFFu);
    int inv = 255 - alpha;
    int dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
    int sr = (src >> 16) & 255, sg = (src >> 8) & 255, sb = src & 255;
    int r = (sr * alpha + dr * inv + 127) / 255;
    int gg = (sg * alpha + dg * inv + 127) / 255;
    int b = (sb * alpha + db * inv + 127) / 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)gg << 8) | (uint32_t)b;
}

void vl_gfx_clear(VlGfx *g, uint32_t color) {
    uint32_t c = 0xFF000000u | (color & 0x00FFFFFFu);
    int n = g->width * g->height;
    for (int i = 0; i < n; i++) g->pixels[i] = c;
}

void vl_gfx_blend_pixel(VlGfx *g, int x, int y, uint32_t color) {
    if (x < g->clip_x0 || x >= g->clip_x1 || y < g->clip_y0 || y >= g->clip_y1) return;
    int a = (color >> 24) & 255;
    if (a == 0) return;
    uint32_t *p = &g->pixels[y * g->width + x];
    *p = blend_over(*p, color, a);
}

void vl_gfx_fill_rect(VlGfx *g, int x, int y, int w, int h, uint32_t color) {
    int a = (color >> 24) & 255;
    if (a == 0 || w <= 0 || h <= 0) return;
    int x0 = vl_clampi(x, g->clip_x0, g->clip_x1);
    int y0 = vl_clampi(y, g->clip_y0, g->clip_y1);
    int x1 = vl_clampi(x + w, x0, g->clip_x1);
    int y1 = vl_clampi(y + h, y0, g->clip_y1);
    if (a == 255) {
        uint32_t c = 0xFF000000u | (color & 0x00FFFFFFu);
        for (int py = y0; py < y1; py++) {
            uint32_t *row = &g->pixels[py * g->width];
            for (int px = x0; px < x1; px++) row[px] = c;
        }
    } else {
        for (int py = y0; py < y1; py++) {
            uint32_t *row = &g->pixels[py * g->width];
            for (int px = x0; px < x1; px++) row[px] = blend_over(row[px], color, a);
        }
    }
}

void vl_gfx_draw_rect(VlGfx *g, int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    vl_gfx_fill_rect(g, x, y, w, 1, color);
    if (h > 1) vl_gfx_fill_rect(g, x, y + h - 1, w, 1, color);
    if (h > 2) {
        vl_gfx_fill_rect(g, x, y + 1, 1, h - 2, color);
        if (w > 1) vl_gfx_fill_rect(g, x + w - 1, y + 1, 1, h - 2, color);
    }
}

void vl_gfx_fill_rect_vgrad(VlGfx *g, int x, int y, int w, int h, uint32_t top, uint32_t bot) {
    if (w <= 0 || h <= 0) return;
    int x0 = vl_clampi(x, g->clip_x0, g->clip_x1);
    int y0 = vl_clampi(y, g->clip_y0, g->clip_y1);
    int x1 = vl_clampi(x + w, x0, g->clip_x1);
    int y1 = vl_clampi(y + h, y0, g->clip_y1);
    float inv_h = h > 1 ? 1.0f / (float)(h - 1) : 0.0f;
    for (int py = y0; py < y1; py++) {
        uint32_t c = vl_lerp_color(top, bot, (float)(py - y) * inv_h);
        int a = (c >> 24) & 255;
        uint32_t *row = &g->pixels[py * g->width];
        if (a == 255) {
            for (int px = x0; px < x1; px++) row[px] = c;
        } else if (a > 0) {
            for (int px = x0; px < x1; px++) row[px] = blend_over(row[px], c, a);
        }
    }
}

void vl_gfx_fill_rect_hgrad(VlGfx *g, int x, int y, int w, int h, uint32_t left, uint32_t right) {
    if (w <= 0 || h <= 0) return;
    int x0 = vl_clampi(x, g->clip_x0, g->clip_x1);
    int y0 = vl_clampi(y, g->clip_y0, g->clip_y1);
    int x1 = vl_clampi(x + w, x0, g->clip_x1);
    int y1 = vl_clampi(y + h, y0, g->clip_y1);
    float inv_w = w > 1 ? 1.0f / (float)(w - 1) : 0.0f;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            uint32_t c = vl_lerp_color(left, right, (float)(px - x) * inv_w);
            row[px] = blend_over(row[px], c, (c >> 24) & 255);
        }
    }
}

static inline float sd_round_rect(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float dx = fabsf(px - cx) - (hw - r);
    float dy = fabsf(py - cy) - (hh - r);
    float mx = dx > 0.0f ? dx : 0.0f;
    float my = dy > 0.0f ? dy : 0.0f;
    float out_d = sqrtf(mx * mx + my * my);
    float in_d = dx > dy ? dx : dy;
    if (in_d > 0.0f) in_d = 0.0f;
    return out_d + in_d - r;
}

void vl_gfx_fill_round_rect_vgrad(VlGfx *g, float x, float y, float w, float h, float r, uint32_t top, uint32_t bot) {
    if (w <= 0.0f || h <= 0.0f) return;
    float max_r = 0.5f * (w < h ? w : h);
    if (r > max_r) r = max_r;
    if (r < 0.0f) r = 0.0f;

    int x0 = vl_clampi((int)floorf(x - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(y - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(x + w + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(y + h + 1.0f), y0, g->clip_y1);
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float hw = w * 0.5f, hh = h * 0.5f;
    float inv_h = h > 1.0f ? 1.0f / h : 0.0f;

    for (int py = y0; py < y1; py++) {
        float fy = py + 0.5f;
        uint32_t c = (top == bot) ? top : vl_lerp_color(top, bot, (fy - y) * inv_h);
        int base_a = (c >> 24) & 255;
        if (base_a == 0) continue;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float d = sd_round_rect(px + 0.5f, fy, cx, cy, hw, hh, r);
            if (d <= -0.5f) {
                row[px] = blend_over(row[px], c, base_a);
            } else if (d < 0.5f) {
                int cov = (int)((0.5f - d) * (float)base_a + 0.5f);
                row[px] = blend_over(row[px], c, cov);
            }
        }
    }
}

void vl_gfx_fill_round_rect(VlGfx *g, float x, float y, float w, float h, float r, uint32_t color) {
    vl_gfx_fill_round_rect_vgrad(g, x, y, w, h, r, color, color);
}

void vl_gfx_draw_round_rect(VlGfx *g, float x, float y, float w, float h, float r, float thickness, uint32_t color) {
    int base_a = (color >> 24) & 255;
    if (base_a == 0 || w <= 0.0f || h <= 0.0f || thickness <= 0.0f) return;
    float max_r = 0.5f * (w < h ? w : h);
    if (r > max_r) r = max_r;
    if (r < 0.0f) r = 0.0f;
    float half_t = thickness * 0.5f;

    int x0 = vl_clampi((int)floorf(x - half_t - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(y - half_t - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(x + w + half_t + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(y + h + half_t + 1.0f), y0, g->clip_y1);
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float hw = w * 0.5f, hh = h * 0.5f;

    for (int py = y0; py < y1; py++) {
        float fy = py + 0.5f;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float d = fabsf(sd_round_rect(px + 0.5f, fy, cx, cy, hw, hh, r)) - half_t;
            if (d < 0.5f) {
                float cov = vl_clampf(0.5f - d, 0.0f, 1.0f);
                row[px] = blend_over(row[px], color, (int)(cov * (float)base_a + 0.5f));
            }
        }
    }
}

void vl_gfx_fill_circle(VlGfx *g, float cx, float cy, float r, uint32_t color) {
    int base_a = (color >> 24) & 255;
    if (base_a == 0 || r <= 0.0f) return;
    int x0 = vl_clampi((int)floorf(cx - r - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(cy - r - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(cx + r + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(cy + r + 1.0f), y0, g->clip_y1);
    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float d = sqrtf(dx * dx + dy * dy) - r;
            if (d <= -0.5f) {
                row[px] = blend_over(row[px], color, base_a);
            } else if (d < 0.5f) {
                row[px] = blend_over(row[px], color, (int)((0.5f - d) * (float)base_a + 0.5f));
            }
        }
    }
}

void vl_gfx_draw_circle(VlGfx *g, float cx, float cy, float r, float thickness, uint32_t color) {
    int base_a = (color >> 24) & 255;
    if (base_a == 0 || r <= 0.0f || thickness <= 0.0f) return;
    float half_t = thickness * 0.5f;
    int x0 = vl_clampi((int)floorf(cx - r - half_t - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(cy - r - half_t - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(cx + r + half_t + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(cy + r + half_t + 1.0f), y0, g->clip_y1);
    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float d = fabsf(sqrtf(dx * dx + dy * dy) - r) - half_t;
            if (d < 0.5f) {
                float cov = vl_clampf(0.5f - d, 0.0f, 1.0f);
                row[px] = blend_over(row[px], color, (int)(cov * (float)base_a + 0.5f));
            }
        }
    }
}

void vl_gfx_fill_circle_rgrad(VlGfx *g, float cx, float cy, float r, float fx, float fy,
                              uint32_t c_inner, uint32_t c_outer) {
    if (r <= 0.0f) return;
    int x0 = vl_clampi((int)floorf(cx - r - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(cy - r - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(cx + r + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(cy + r + 1.0f), y0, g->clip_y1);
    float inv_r = 1.0f / (r * 1.25f);
    for (int py = y0; py < y1; py++) {
        float pyf = py + 0.5f;
        float dy = pyf - cy;
        float fdy = pyf - fy;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float pxf = px + 0.5f;
            float dx = pxf - cx;
            float d = sqrtf(dx * dx + dy * dy) - r;
            if (d >= 0.5f) continue;
            float cov = d <= -0.5f ? 1.0f : (0.5f - d);
            float fdx = pxf - fx;
            float t = vl_clampf(sqrtf(fdx * fdx + fdy * fdy) * inv_r, 0.0f, 1.0f);
            uint32_t c = vl_lerp_color(c_inner, c_outer, t);
            int a = (int)(((c >> 24) & 255) * cov + 0.5f);
            row[px] = blend_over(row[px], c, a);
        }
    }
}

void vl_gfx_fill_ellipse_rgrad(VlGfx *g, float cx, float cy, float rx, float ry,
                               uint32_t c_inner, uint32_t c_outer) {
    if (rx <= 0.0f || ry <= 0.0f) return;
    int x0 = vl_clampi((int)floorf(cx - rx - 1.0f), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(cy - ry - 1.0f), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(cx + rx + 1.0f), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(cy + ry + 1.0f), y0, g->clip_y1);
    for (int py = y0; py < y1; py++) {
        float ny = ((py + 0.5f) - cy) / ry;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float nx = ((px + 0.5f) - cx) / rx;
            float t = sqrtf(nx * nx + ny * ny);
            if (t >= 1.0f) continue;
            uint32_t c = vl_lerp_color(c_inner, c_outer, t);
            row[px] = blend_over(row[px], c, (c >> 24) & 255);
        }
    }
}

void vl_gfx_glow_circle(VlGfx *g, float cx, float cy, float r, uint32_t color_rgb, int max_alpha) {
    if (r <= 0.0f || max_alpha <= 0) return;
    int x0 = vl_clampi((int)floorf(cx - r), g->clip_x0, g->clip_x1);
    int y0 = vl_clampi((int)floorf(cy - r), g->clip_y0, g->clip_y1);
    int x1 = vl_clampi((int)ceilf(cx + r), x0, g->clip_x1);
    int y1 = vl_clampi((int)ceilf(cy + r), y0, g->clip_y1);
    float inv_r = 1.0f / r;
    for (int py = y0; py < y1; py++) {
        float dy = (py + 0.5f) - cy;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            float dx = (px + 0.5f) - cx;
            float t = sqrtf(dx * dx + dy * dy) * inv_r;
            if (t >= 1.0f) continue;
            float fall = 1.0f - t;
            int a = (int)(fall * fall * (float)max_alpha + 0.5f);
            row[px] = blend_over(row[px], color_rgb, a);
        }
    }
}

void vl_gfx_draw_line_aa(VlGfx *g, float x0, float y0, float x1, float y1, float thickness, uint32_t color) {
    int base_a = (color >> 24) & 255;
    if (base_a == 0 || thickness <= 0.0f) return;
    float half_t = thickness * 0.5f;
    float minx = (x0 < x1 ? x0 : x1) - half_t - 1.0f;
    float maxx = (x0 > x1 ? x0 : x1) + half_t + 1.0f;
    float miny = (y0 < y1 ? y0 : y1) - half_t - 1.0f;
    float maxy = (y0 > y1 ? y0 : y1) + half_t + 1.0f;
    int ix0 = vl_clampi((int)floorf(minx), g->clip_x0, g->clip_x1);
    int iy0 = vl_clampi((int)floorf(miny), g->clip_y0, g->clip_y1);
    int ix1 = vl_clampi((int)ceilf(maxx), ix0, g->clip_x1);
    int iy1 = vl_clampi((int)ceilf(maxy), iy0, g->clip_y1);

    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    for (int py = iy0; py < iy1; py++) {
        float fy = py + 0.5f;
        uint32_t *row = &g->pixels[py * g->width];
        for (int px = ix0; px < ix1; px++) {
            float fx = px + 0.5f;
            float t = len2 > 1e-6f ? vl_clampf(((fx - x0) * vx + (fy - y0) * vy) / len2, 0.0f, 1.0f) : 0.0f;
            float cx = x0 + t * vx, cy = y0 + t * vy;
            float d = sqrtf((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy)) - half_t;
            if (d < 0.5f) {
                float cov = vl_clampf(0.5f - d, 0.0f, 1.0f);
                row[px] = blend_over(row[px], color, (int)(cov * (float)base_a + 0.5f));
            }
        }
    }
}

void vl_gfx_fill_polygon_vgrad(VlGfx *g, const float *xy, int count, uint32_t top, uint32_t bot) {
    if (!xy || count < 3) return;
    float miny = xy[1], maxy = xy[1];
    for (int i = 1; i < count; i++) {
        if (xy[i * 2 + 1] < miny) miny = xy[i * 2 + 1];
        if (xy[i * 2 + 1] > maxy) maxy = xy[i * 2 + 1];
    }
    int y0 = vl_clampi((int)floorf(miny), g->clip_y0, g->clip_y1);
    int y1 = vl_clampi((int)ceilf(maxy), y0, g->clip_y1);
    float inv_h = (maxy - miny) > 1e-4f ? 1.0f / (maxy - miny) : 0.0f;

    float nodes[256];
    for (int py = y0; py < y1; py++) {
        float minx = 1e9f, maxx = -1e9f;
        for (int i = 0; i < count; i++) {
            if (xy[i * 2] < minx) minx = xy[i * 2];
            if (xy[i * 2] > maxx) maxx = xy[i * 2];
        }
        int x0 = vl_clampi((int)floorf(minx - 1.0f), g->clip_x0, g->clip_x1);
        int x1 = vl_clampi((int)ceilf(maxx + 1.0f), x0, g->clip_x1);
        if (x0 >= x1) continue;

        uint32_t c = (top == bot) ? top : vl_lerp_color(top, bot, ((py + 0.5f) - miny) * inv_h);
        int base_a = (c >> 24) & 255;
        if (base_a == 0) continue;

        int span_w = x1 - x0;
        uint8_t stack_cov[2048];
        uint8_t *cov = (span_w <= 2048) ? stack_cov : (uint8_t *)calloc((size_t)span_w, 1);
        if (!cov) return;
        if (span_w <= 2048) memset(cov, 0, (size_t)span_w);

        for (int sy = 0; sy < 4; sy++) {
            float fy = py + (sy + 0.5f) * 0.25f;
            int n = 0;
            int j = count - 1;
            for (int i = 0; i < count; i++) {
                float yi = xy[i * 2 + 1], yj = xy[j * 2 + 1];
                if ((yi < fy && yj >= fy) || (yj < fy && yi >= fy)) {
                    if (n < 256) {
                        nodes[n++] = xy[i * 2] + (fy - yi) / (yj - yi) * (xy[j * 2] - xy[i * 2]);
                    }
                }
                j = i;
            }
            for (int i = 0; i < n - 1; i++) {
                for (int k = i + 1; k < n; k++) {
                    if (nodes[k] < nodes[i]) {
                        float tmp = nodes[i];
                        nodes[i] = nodes[k];
                        nodes[k] = tmp;
                    }
                }
            }
            for (int i = 0; i + 1 < n; i += 2) {
                float lx = nodes[i], rx = nodes[i + 1];
                int ix0 = vl_clampi((int)floorf(lx), x0, x1);
                int ix1 = vl_clampi((int)ceilf(rx), ix0, x1);
                for (int px = ix0; px < ix1; px++) {
                    float ov = fminf(rx, (float)(px + 1)) - fmaxf(lx, (float)px);
                    if (ov > 0.0f) {
                        int add = (int)(ov * 63.75f + 0.5f);
                        int val = cov[px - x0] + add;
                        cov[px - x0] = val > 255 ? 255 : (uint8_t)val;
                    }
                }
            }
        }

        uint32_t *row = &g->pixels[py * g->width];
        for (int px = x0; px < x1; px++) {
            uint8_t cv = cov[px - x0];
            if (cv) {
                int a = (cv * base_a + 127) / 255;
                row[px] = blend_over(row[px], c, a);
            }
        }
        if (cov != stack_cov) free(cov);
    }
}

void vl_gfx_fill_polygon(VlGfx *g, const float *xy, int count, uint32_t color) {
    vl_gfx_fill_polygon_vgrad(g, xy, count, color, color);
}

void vl_gfx_draw_polygon_aa(VlGfx *g, const float *xy, int count, float thickness, uint32_t color) {
    if (!xy || count < 2) return;
    for (int i = 0; i < count; i++) {
        int j = (i + 1) % count;
        vl_gfx_draw_line_aa(g, xy[i * 2], xy[i * 2 + 1], xy[j * 2], xy[j * 2 + 1], thickness, color);
    }
}

HFONT vl_gfx_create_font(const wchar_t *family, float px_height, int weight) {
    return CreateFontW(
        -(int)(px_height + 0.5f), 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
        family ? family : L"Segoe UI");
}

/* Device and file names arrive in the ANSI code page, everything else is UTF-8. */
static int text_to_wide(const char *s, wchar_t *wbuf, int max_w) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, wbuf, max_w);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s, -1, wbuf, max_w);
    return n > 0 ? n - 1 : 0;
}

int vl_gfx_text_width(VlGfx *g, HFONT font, const char *text) {
    if (!g || !g->hdc || !text || !*text) return 0;
    wchar_t wbuf[512];
    int len = text_to_wide(text, wbuf, 512);
    HFONT old = font ? (HFONT)SelectObject(g->hdc, font) : NULL;
    SIZE sz = { 0, 0 };
    GetTextExtentPoint32W(g->hdc, wbuf, len, &sz);
    if (old) SelectObject(g->hdc, old);
    return sz.cx;
}

void vl_gfx_draw_text(VlGfx *g, HFONT font, const char *text, int x, int y, uint32_t color) {
    if (!g || !g->hdc || !text || !*text) return;
    wchar_t wbuf[512];
    int len = text_to_wide(text, wbuf, 512);
    int r = (color >> 16) & 255, gg = (color >> 8) & 255, b = color & 255;
    HFONT old = font ? (HFONT)SelectObject(g->hdc, font) : NULL;
    SetTextColor(g->hdc, RGB(r, gg, b));
    SetBkMode(g->hdc, TRANSPARENT);
    TextOutW(g->hdc, x, y, wbuf, len);
    GdiFlush();
    if (old) SelectObject(g->hdc, old);
}

void vl_gfx_draw_text_centered(VlGfx *g, HFONT font, const char *text, int cx, int y, uint32_t color) {
    int tw = vl_gfx_text_width(g, font, text);
    vl_gfx_draw_text(g, font, text, cx - tw / 2, y, color);
}

void vl_gfx_draw_text_box_centered(VlGfx *g, HFONT font, const char *text, int x, int y, int w, int h, uint32_t color) {
    if (!g || !g->hdc || !text || !*text) return;
    wchar_t wbuf[512];
    int len = text_to_wide(text, wbuf, 512);
    int r = (color >> 16) & 255, gg = (color >> 8) & 255, b = color & 255;
    HFONT old = font ? (HFONT)SelectObject(g->hdc, font) : NULL;
    SetTextColor(g->hdc, RGB(r, gg, b));
    SetBkMode(g->hdc, TRANSPARENT);
    RECT rc = { x, y, x + w, y + h };
    DrawTextW(g->hdc, wbuf, len, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    GdiFlush();
    if (old) SelectObject(g->hdc, old);
}

static uint32_t png_crc32(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool png_write_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t *chunk = (uint8_t *)malloc((size_t)len + 12);
    if (!chunk) return false;
    put_be32(chunk, len);
    memcpy(chunk + 4, type, 4);
    if (len > 0) memcpy(chunk + 8, data, len);
    put_be32(chunk + 8 + len, png_crc32(chunk + 4, (size_t)len + 4));
    bool ok = fwrite(chunk, 1, (size_t)len + 12, f) == (size_t)len + 12;
    free(chunk);
    return ok;
}

bool vl_gfx_save_png(const char *path, const uint32_t *pixels, int w, int h) {
    if (!path || !pixels || w <= 0 || h <= 0) return false;

    size_t row_bytes = 1 + (size_t)w * 3;
    size_t raw_len = row_bytes * (size_t)h;
    const size_t max_blk = 65535;
    size_t nblks = (raw_len + max_blk - 1) / max_blk;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    uint8_t *zbuf = (uint8_t *)malloc(2 + raw_len + nblks * 5 + 4);
    FILE *f = (raw && zbuf) ? fopen(path, "wb") : NULL;
    if (!f) {
        free(raw);
        free(zbuf);
        return false;
    }

    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    bool ok = fwrite(sig, 1, 8, f) == 8;

    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = 2; /* truecolor RGB */
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    ok = png_write_chunk(f, "IHDR", ihdr, 13) && ok;

    for (int y = 0; y < h; y++) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        dst[0] = 0; /* filter: None */
        const uint32_t *src = pixels + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            uint32_t px = src[x];
            dst[1 + x * 3 + 0] = (uint8_t)((px >> 16) & 255);
            dst[1 + x * 3 + 1] = (uint8_t)((px >> 8) & 255);
            dst[1 + x * 3 + 2] = (uint8_t)(px & 255);
        }
    }

    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < raw_len; i++) {
        s1 = (s1 + raw[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    uint32_t adler = (s2 << 16) | s1;

    size_t pos = 0;
    zbuf[pos++] = 0x78; zbuf[pos++] = 0x01; /* zlib header */
    for (size_t off = 0; off < raw_len; off += max_blk) {
        size_t blen = raw_len - off;
        if (blen > max_blk) blen = max_blk;
        bool last = (off + blen >= raw_len);
        zbuf[pos++] = last ? 0x01 : 0x00;
        zbuf[pos++] = (uint8_t)(blen & 255);
        zbuf[pos++] = (uint8_t)((blen >> 8) & 255);
        uint16_t nlen = (uint16_t)~blen;
        zbuf[pos++] = (uint8_t)(nlen & 255);
        zbuf[pos++] = (uint8_t)((nlen >> 8) & 255);
        memcpy(zbuf + pos, raw + off, blen);
        pos += blen;
    }
    put_be32(zbuf + pos, adler);
    pos += 4;

    ok = png_write_chunk(f, "IDAT", zbuf, (uint32_t)pos) && ok;
    ok = png_write_chunk(f, "IEND", NULL, 0) && ok;

    free(raw);
    free(zbuf);
    return fclose(f) == 0 && ok;
}
