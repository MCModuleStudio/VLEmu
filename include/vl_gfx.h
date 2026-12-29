#ifndef VL_GFX_H
#define VL_GFX_H

#include <stdint.h>
#include <stdbool.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VlGfx {
    int width;
    int height;
    uint32_t *pixels;  /* 0xAARRGGBB (little-endian BGRA in memory) */
    HBITMAP bmp;
    HBITMAP old_bmp;
    HDC hdc;
    int clip_x0, clip_y0, clip_x1, clip_y1;
} VlGfx;

/* Color helper (opaque 0xFFRRGGBB or alpha 0xAARRGGBB) */
static inline uint32_t vl_rgb(int r, int g, int b) {
    return 0xFF000000u | ((uint32_t)(r & 255) << 16) | ((uint32_t)(g & 255) << 8) | (uint32_t)(b & 255);
}
static inline uint32_t vl_rgba(int r, int g, int b, int a) {
    return ((uint32_t)(a & 255) << 24) | ((uint32_t)(r & 255) << 16) | ((uint32_t)(g & 255) << 8) | (uint32_t)(b & 255);
}
static inline uint32_t vl_lerp_color(uint32_t c0, uint32_t c1, float t) {
    if (t <= 0.0f) return c0;
    if (t >= 1.0f) return c1;
    int a0 = (c0 >> 24) & 255, r0 = (c0 >> 16) & 255, g0 = (c0 >> 8) & 255, b0 = c0 & 255;
    int a1 = (c1 >> 24) & 255, r1 = (c1 >> 16) & 255, g1 = (c1 >> 8) & 255, b1 = c1 & 255;
    int a = a0 + (int)((a1 - a0) * t + 0.5f);
    int r = r0 + (int)((r1 - r0) * t + 0.5f);
    int g = g0 + (int)((g1 - g0) * t + 0.5f);
    int b = b0 + (int)((b1 - b0) * t + 0.5f);
    return vl_rgba(r, g, b, a);
}

bool vl_gfx_init(VlGfx *g, HDC ref_dc, int w, int h);
void vl_gfx_destroy(VlGfx *g);
void vl_gfx_blit(const VlGfx *g, HDC dst_dc, int dst_x, int dst_y);

void vl_gfx_reset_clip(VlGfx *g);
void vl_gfx_set_clip(VlGfx *g, int x, int y, int w, int h);

void vl_gfx_clear(VlGfx *g, uint32_t color);
void vl_gfx_blend_pixel(VlGfx *g, int x, int y, uint32_t color);
void vl_gfx_fill_rect(VlGfx *g, int x, int y, int w, int h, uint32_t color);
void vl_gfx_draw_rect(VlGfx *g, int x, int y, int w, int h, uint32_t color);
void vl_gfx_fill_rect_vgrad(VlGfx *g, int x, int y, int w, int h, uint32_t top, uint32_t bot);
void vl_gfx_fill_rect_hgrad(VlGfx *g, int x, int y, int w, int h, uint32_t left, uint32_t right);

void vl_gfx_fill_round_rect(VlGfx *g, float x, float y, float w, float h, float r, uint32_t color);
void vl_gfx_fill_round_rect_vgrad(VlGfx *g, float x, float y, float w, float h, float r, uint32_t top, uint32_t bot);
void vl_gfx_draw_round_rect(VlGfx *g, float x, float y, float w, float h, float r, float thickness, uint32_t color);

void vl_gfx_fill_circle(VlGfx *g, float cx, float cy, float r, uint32_t color);
void vl_gfx_draw_circle(VlGfx *g, float cx, float cy, float r, float thickness, uint32_t color);
void vl_gfx_fill_circle_rgrad(VlGfx *g, float cx, float cy, float r, float fx, float fy,
                              uint32_t c_inner, uint32_t c_outer);
void vl_gfx_fill_ellipse_rgrad(VlGfx *g, float cx, float cy, float rx, float ry,
                               uint32_t c_inner, uint32_t c_outer);
void vl_gfx_glow_circle(VlGfx *g, float cx, float cy, float r, uint32_t color_rgb, int max_alpha);

void vl_gfx_draw_line_aa(VlGfx *g, float x0, float y0, float x1, float y1, float thickness, uint32_t color);
void vl_gfx_fill_polygon(VlGfx *g, const float *xy, int count, uint32_t color);
void vl_gfx_fill_polygon_vgrad(VlGfx *g, const float *xy, int count, uint32_t top, uint32_t bot);
void vl_gfx_draw_polygon_aa(VlGfx *g, const float *xy, int count, float thickness, uint32_t color);

HFONT vl_gfx_create_font(const wchar_t *family, float px_height, int weight);
void vl_gfx_draw_text(VlGfx *g, HFONT font, const char *text, int x, int y, uint32_t color);
void vl_gfx_draw_text_centered(VlGfx *g, HFONT font, const char *text, int cx, int y, uint32_t color);
void vl_gfx_draw_text_box_centered(VlGfx *g, HFONT font, const char *text, int x, int y, int w, int h, uint32_t color);
int vl_gfx_text_width(VlGfx *g, HFONT font, const char *text);

bool vl_gfx_save_png(const char *path, const uint32_t *pixels, int w, int h);

#ifdef __cplusplus
}
#endif

#endif
