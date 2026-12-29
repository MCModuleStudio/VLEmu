#ifndef VL_T6963C_H
#define VL_T6963C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_T6963C_WIDTH       240
#define VL_T6963C_HEIGHT      64
#define VL_T6963C_PIXEL_COUNT (VL_T6963C_WIDTH * VL_T6963C_HEIGHT)
#define VL_T6963C_VRAM_SIZE   8192

typedef struct {
    uint8_t vram[VL_T6963C_VRAM_SIZE];
    int text_home;
    int text_area;
    int graphic_home;
    int graphic_area;
    int offset_reg;
    int adp;
    int cursor_x;
    int cursor_y;
    int cursor_lines;
    int combine_mode; /* 0=OR, 1=EXOR, 3=AND, 4=Text Attr */
    bool external_cg;
    bool text_on;
    bool graphic_on;
    bool cursor_on;
    bool cursor_blink;
    bool auto_write;
    bool auto_read;
    int d1;
    int d2;
    int param_count;
    int read_latch;
    volatile int64_t frame_version;
} VlT6963C;

/* One row (0..7) of the built-in 5x7 ASCII font, bit 4 = leftmost dot. */
int  vl_t6963c_font_row(int ascii, int row);

void vl_t6963c_init(VlT6963C *lcd);
void vl_t6963c_reset(VlT6963C *lcd);
uint8_t vl_t6963c_read_status(const VlT6963C *lcd);
uint8_t vl_t6963c_read_data(VlT6963C *lcd);
void vl_t6963c_write_data(VlT6963C *lcd, uint8_t val);
void vl_t6963c_write_command(VlT6963C *lcd, uint8_t cmd);
int64_t vl_t6963c_get_frame_version(const VlT6963C *lcd);
void vl_t6963c_render_240x64(const VlT6963C *lcd, uint8_t out_pixels[VL_T6963C_PIXEL_COUNT]);
/* Writes 8 lines of 40 chars separated by '\n' into out_buf (needs >= 328 bytes). */
void vl_t6963c_dump_text_lines(const VlT6963C *lcd, char *out_buf, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
