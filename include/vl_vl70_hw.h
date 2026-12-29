#ifndef VL_VL70_HW_H
#define VL_VL70_HW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    VL70_BTN_PLAY         = 0,
    VL70_BTN_EFFECT       = 1,
    VL70_BTN_MIDI_WX      = 2,
    VL70_BTN_ENTER        = 3,
    VL70_BTN_EXIT         = 4,
    VL70_BTN_EDIT         = 5,
    VL70_BTN_MODE         = 6,
    VL70_BTN_PART_MINUS   = 7,
    VL70_BTN_SELECT_MINUS = 8,
    VL70_BTN_PART_PLUS    = 9,
    VL70_BTN_UTILITY      = 10,
    VL70_BTN_BREATH       = 11,
    VL70_BTN_VALUE_MINUS  = 12,
    VL70_BTN_SELECT_PLUS  = 13,
    VL70_BTN_VALUE_PLUS   = 14,
    VL70_BTN_COUNT        = 15
};

typedef struct {
    uint8_t  ddram[128];
    uint8_t  cgram[64];
    int      address;
    bool     cgram_selected;
    bool     increment;
    bool     display_on;
    uint8_t  data_latch;
    uint8_t  prev_p6;
    uint64_t strobes;
} Vl70MuLcd;

typedef struct {
    float x;
    float y;
} Vl70SvgPoint;

typedef struct {
    uint32_t first_point;
    uint32_t point_count;
} Vl70SvgContour;

typedef struct {
    uint32_t first_contour;
    uint32_t contour_count;
    float    min_x;
    float    min_y;
    float    max_x;
    float    max_y;
    uint8_t  cell;
    uint8_t  row;
    uint8_t  bit;
    uint8_t  cutout; /* 1 = white cutout punched through segments to backlight */
} Vl70SvgSegment;

typedef struct {
    double          width;
    double          height;
    Vl70SvgSegment *segments;
    size_t          segment_count;
    size_t          segment_cap;
    Vl70SvgContour *contours;
    size_t          contour_count;
    size_t          contour_cap;
    Vl70SvgPoint   *points;
    size_t          point_count;
    size_t          point_cap;
} Vl70MuLcdSvg;

typedef struct {
    Vl70MuLcd *lcd;
    uint32_t   keys_mask; /* bits 0..14 */
    uint8_t    led_ddr;
    uint8_t    led_out;
    uint8_t    p6_ddr;
    uint8_t    p6_out;
    uint8_t    scan_ddr;
    uint8_t    scan_out;
} Vl70Panel;

void     vl_vl70_lcd_init(Vl70MuLcd *lcd);
void     vl_vl70_lcd_reset(Vl70MuLcd *lcd);
void     vl_vl70_lcd_write_data_port(Vl70MuLcd *lcd, uint8_t value);
void     vl_vl70_lcd_write_p6(Vl70MuLcd *lcd, uint8_t value);
int      vl_vl70_lcd_char_at(const Vl70MuLcd *lcd, int cell);
int      vl_vl70_lcd_custom_row(const Vl70MuLcd *lcd, int glyph, int row);
bool     vl_vl70_lcd_display_on(const Vl70MuLcd *lcd);
uint64_t vl_vl70_lcd_strobe_count(const Vl70MuLcd *lcd);
void     vl_vl70_lcd_get_line(const Vl70MuLcd *lcd, int row, char *out, size_t out_sz);
void     vl_vl70_lcd_get_text(const Vl70MuLcd *lcd, char *out, size_t out_sz);

bool     vl_vl70_svg_load(Vl70MuLcdSvg *svg, const char *path);
void     vl_vl70_svg_free(Vl70MuLcdSvg *svg);

/* ---- HD44780U B04 CGROM loader (4096 bytes) ---- */
bool     vl_vl70_load_cgrom(const char *path, uint8_t out_cgrom[4096]);
static inline int vl_vl70_cgrom_row(const uint8_t cgrom[4096], int code, int row) {
    if (!cgrom || code < 0 || code > 255 || row < 0 || row >= 8) return 0;
    return cgrom[code * 16 + row] & 0x1F;
}

void     vl_vl70_panel_init(Vl70Panel *p, Vl70MuLcd *lcd);
void     vl_vl70_panel_write(Vl70Panel *p, uint32_t address, uint8_t value);
uint8_t  vl_vl70_panel_read(const Vl70Panel *p, uint32_t address);
uint8_t  vl_vl70_panel_port_value(const Vl70Panel *p, uint32_t address, uint8_t hw_value);
void     vl_vl70_panel_press(Vl70Panel *p, int key);
void     vl_vl70_panel_release(Vl70Panel *p, int key);
void     vl_vl70_panel_release_all(Vl70Panel *p);
bool     vl_vl70_panel_key_down(const Vl70Panel *p, int key);
bool     vl_vl70_panel_led_on(const Vl70Panel *p, int key);

#ifdef __cplusplus
}
#endif

#endif
