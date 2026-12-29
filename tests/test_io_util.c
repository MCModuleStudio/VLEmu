#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vl_assets.h"
#include "vl_smf.h"
#include "vl_vl70_hw.h"

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        g_failures++; \
    } \
} while (0)

static void lcd_send(Vl70MuLcd *lcd, uint8_t val, bool is_data) {
    uint8_t rs = is_data ? 4u : 0u;
    vl_vl70_lcd_write_data_port(lcd, val);
    vl_vl70_lcd_write_p6(lcd, (uint8_t)(rs | 1u)); /* E=1 */
    vl_vl70_lcd_write_p6(lcd, rs);                 /* E=0 (falling edge) */
}

static void test_vl70_lcd_and_panel(void) {
    Vl70MuLcd lcd;
    Vl70Panel panel;
    vl_vl70_lcd_init(&lcd);
    vl_vl70_panel_init(&panel, &lcd);

    CHECK(vl_vl70_lcd_display_on(&lcd), "LCD display defaults ON");
    lcd_send(&lcd, 0x80u, false); /* DDRAM addr 0 */
    const char *msg = "Hello VL70-m!";
    for (size_t i = 0; msg[i]; i++) lcd_send(&lcd, (uint8_t)msg[i], true);

    lcd_send(&lcd, 0xC0u, false); /* DDRAM addr 0x40 (line 1) */
    const char *msg2 = "Pure C11 OK";
    for (size_t i = 0; msg2[i]; i++) lcd_send(&lcd, (uint8_t)msg2[i], true);

    char line0[41], line1[41], text[128];
    vl_vl70_lcd_get_line(&lcd, 0, line0, sizeof(line0));
    vl_vl70_lcd_get_line(&lcd, 1, line1, sizeof(line1));
    vl_vl70_lcd_get_text(&lcd, text, sizeof(text));
    CHECK(strncmp(line0, "Hello VL70-m!", 13) == 0, "LCD line 0 text matches");
    CHECK(strncmp(line1, "Pure C11 OK", 11) == 0, "LCD line 1 text matches");
    CHECK(vl_vl70_lcd_char_at(&lcd, 0) == 'H', "char_at(0) == 'H'");
    CHECK(vl_vl70_lcd_char_at(&lcd, 0x28) == 'P', "char_at(0x28) maps to DDRAM 0x40");
    CHECK(strstr(text, "Hello VL70-m!") && strstr(text, "Pure C11 OK"), "get_text contains both lines");
    CHECK(vl_vl70_lcd_strobe_count(&lcd) == (uint64_t)(strlen(msg) + strlen(msg2) + 2),
          "strobe count matches");

    /* CGRAM custom glyph 2, row 3 */
    lcd_send(&lcd, (uint8_t)(0x40u | (2u << 3) | 3u), false);
    lcd_send(&lcd, 0x15u, true);
    CHECK(vl_vl70_lcd_custom_row(&lcd, 2, 3) == 0x15, "CGRAM custom row readback");

    /* Display off / on command */
    lcd_send(&lcd, 0x08u, false);
    CHECK(!vl_vl70_lcd_display_on(&lcd), "display OFF command");
    lcd_send(&lcd, 0x0Cu, false);
    CHECK(vl_vl70_lcd_display_on(&lcd), "display ON command");

    /* Clear screen */
    lcd_send(&lcd, 0x01u, false);
    CHECK(vl_vl70_lcd_char_at(&lcd, 0) == ' ', "clear fills spaces");

    /* Panel LED outputs (active-low) */
    vl_vl70_panel_write(&panel, 0xFFFFD4u, 0xFFu); /* LED DDR all out */
    vl_vl70_panel_write(&panel, 0xFFFFD6u, (uint8_t)~0x14u); /* PLAY(0x04) + EDIT(0x10) */
    CHECK(vl_vl70_panel_led_on(&panel, VL70_BTN_PLAY), "PLAY LED on");
    CHECK(vl_vl70_panel_led_on(&panel, VL70_BTN_EDIT), "EDIT LED on");
    CHECK(!vl_vl70_panel_led_on(&panel, VL70_BTN_EFFECT), "EFFECT LED off");
    CHECK(!vl_vl70_panel_led_on(&panel, VL70_BTN_ENTER), "ENTER has no LED");

    /* Panel matrix scanning: all 15 keys across 3 select rows (bits 0, 1, 7) */
    static const uint8_t row_select[3] = { 0x82u, 0x81u, 0x03u }; /* active-low bit 0, 1, 7 */
    for (int k = 0; k < VL70_BTN_COUNT; k++) {
        vl_vl70_panel_release_all(&panel);
        vl_vl70_panel_press(&panel, k);
        int row = k / 5;
        int col = k % 5;
        vl_vl70_panel_write(&panel, 0xFFFFD7u, row_select[row]);
        uint8_t port = vl_vl70_panel_read(&panel, 0xFFFFD7u);
        CHECK(((port >> (2 + col)) & 1u) == 0u, "pressed key pulls column low");
        CHECK(vl_vl70_panel_key_down(&panel, k), "key_down true");
    }
    vl_vl70_panel_release_all(&panel);
    printf("  VL70 LCD & Panel OK (15 keys + 6 LEDs + HD44780 cmds)\n");
}

static void test_svg(void) {
    Vl70MuLcdSvg svg;
    char path[VL_ASSET_PATH_MAX];
    if (!vl_asset_find("vl70", "mulcd.svg", path, sizeof(path))) {
        printf("  SKIP: mulcd.svg not found\n");
        return;
    }
    bool ok = vl_vl70_svg_load(&svg, path);
    CHECK(ok, "mulcd.svg loaded and passed wiring validation");
    if (ok) {
        CHECK(fabs(svg.width - 202.1) < 0.05, "SVG width ~202.1");
        CHECK(fabs(svg.height - 61.1) < 0.05, "SVG height ~61.1");
        CHECK(svg.segment_count == 1837u + 142u, "SVG segment count == 1979");
        CHECK(svg.contour_count >= svg.segment_count, "SVG contour_count >= segment_count");
        CHECK(svg.point_count > svg.contour_count * 2u, "SVG point_count populated");
        int cutouts = 0;
        for (size_t i = 0; i < svg.segment_count; i++) {
            if (svg.segments[i].cutout) cutouts++;
        }
        CHECK(cutouts > 0, "SVG has cutout segments");
        printf("  SVG OK: %.1fx%.1f, %zu segments (%d cutouts), %zu contours, %zu points\n",
               svg.width, svg.height, svg.segment_count, cutouts,
               svg.contour_count, svg.point_count);
    }
    vl_vl70_svg_free(&svg);
}

static void test_cgrom(void) {
    uint8_t cgrom[4096];
    char path[VL_ASSET_PATH_MAX];
    if (!vl_asset_find("vl70", "hd44780u_b04.bin", path, sizeof(path))) {
        printf("  SKIP: hd44780u_b04.bin not found\n");
        return;
    }
    bool cg_ok = vl_vl70_load_cgrom(path, cgrom);
    CHECK(cg_ok, "hd44780u_b04.bin loaded (4096 B)");
    if (cg_ok) {
        int nonzero = 0;
        for (int r = 0; r < 8; r++) nonzero += vl_vl70_cgrom_row(cgrom, 'A', r);
        CHECK(nonzero > 0, "CGROM glyph 'A' is non-empty");
        printf("  CGROM OK: hd44780u_b04.bin loaded, 'A' row sum=%d\n", nonzero);
    }
}

typedef struct {
    int count;
    uint8_t first[16][8];
    int lens[16];
} SmfCapture;

static void smf_cb(void *ctx, const uint8_t *msg, int len) {
    SmfCapture *cap = (SmfCapture *)ctx;
    if (cap->count < 16 && len > 0) {
        int n = len < 8 ? len : 8;
        memcpy(cap->first[cap->count], msg, (size_t)n);
        cap->lens[cap->count] = len;
    }
    cap->count++;
}

static void test_smf(void) {
    /* Build a minimal SMF Type 1 file with 2 tracks, PPQ=480:
     * Track 0: tick 0 tempo=500000 (120 BPM), tick 480 tempo=250000 (240 BPM),
     *          tick 480 SysEx F0 7E 7F 09 01 F7
     * Track 1: tick 0 ProgChange C0 05, tick 240 NoteOn 90 3C 64,
     *          tick 480 (running status) 3C 00 (NoteOff),
     *          tick 960 NoteOn 90 40 70 (at 0.5 + 0.25 = 0.75s!) */
    static const uint8_t midi[] = {
        /* Header: MThd, len=6, fmt=1, tracks=2, div=480 (0x01E0) */
        'M','T','h','d', 0,0,0,6, 0,1, 0,2, 0x01,0xE0,
        /* Track 0 */
        'M','T','r','k', 0,0,0,27,
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20, /* tick 0: 500000 us/q (120 BPM) */
        0x83, 0x60, 0xFF, 0x51, 0x03, 0x03, 0xD0, 0x90, /* +480 (VLQ 83 60): 250000 us/q (240 BPM) */
        0x00, 0xF0, 0x05, 0x7E, 0x7F, 0x09, 0x01, 0xF7, /* tick 480: SysEx */
        0x00, 0xFF, 0x2F, 0x00, /* end of track */
        /* Track 1 */
        'M','T','r','k', 0,0,0,21,
        0x00, 0xC0, 0x05,                         /* tick 0: Program Change */
        0x81, 0x70, 0x90, 0x3C, 0x64,             /* +240 (VLQ 81 70): Note On C4 */
        0x81, 0x70, 0x3C, 0x00,                   /* +240 (tick 480): running status Note Off C4 */
        0x83, 0x60, 0x90, 0x40, 0x70,             /* +480 (tick 960): Note On E4 */
        0x00, 0xFF, 0x2F, 0x00                    /* end of track */
    };

    VlSmfPlayer p;
    int r = vl_smf_load_memory(&p, midi, sizeof(midi));
    CHECK(r == 0, "SMF load_memory returned 0");
    CHECK(p.event_count == 5u, "SMF event_count == 5");
    CHECK(fabs(vl_smf_get_duration_sec(&p) - 0.75) < 1e-4, "SMF duration == 0.75s with tempo change");

    SmfCapture cap;
    memset(&cap, 0, sizeof(cap));
    vl_smf_advance(&p, 0.30, smf_cb, &cap);
    CHECK(cap.count == 2, "at 0.30s: 2 events fired (PC + NoteOn C4)");
    CHECK(cap.first[0][0] == 0xC0 && cap.first[0][1] == 0x05, "event 0 is ProgChange");
    CHECK(cap.first[1][0] == 0x90 && cap.first[1][1] == 0x3C, "event 1 is NoteOn C4");
    CHECK(!vl_smf_is_finished(&p), "not finished at 0.30s");

    vl_smf_advance(&p, 0.50, smf_cb, &cap); /* now 0.80s */
    CHECK(cap.count == 5, "at 0.80s: all 5 events fired");
    CHECK(cap.first[2][0] == 0xF0 && cap.lens[2] == 6, "event 2 is SysEx (6 bytes)");
    CHECK(cap.first[3][0] == 0x90 && cap.first[3][2] == 0x00, "event 3 is running-status NoteOff");
    CHECK(cap.first[4][0] == 0x90 && cap.first[4][1] == 0x40, "event 4 is NoteOn E4");
    CHECK(vl_smf_is_finished(&p), "finished at 0.80s");
    CHECK(fabs(vl_smf_get_position_sec(&p) - 0.80) < 1e-6, "position == 0.80s");

    vl_smf_reset(&p);
    CHECK(!vl_smf_is_finished(&p) && vl_smf_get_position_sec(&p) == 0.0, "reset restores start");
    vl_smf_free(&p);
    printf("  SMF OK: Type 1 multi-track, VLQ, running status, tempo change, SysEx\n");
}

static void test_smf_packets(void) {
    uint8_t midi[] = {
        'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,100,
        'M','T','r','k', 0,0,0,19,
        0, 0xF0, 2, 0x7D, 1,
        50, 0xF7, 2, 2, 0xF7,
        0, 0xF7, 2, 0xC0, 5,
        50, 0xFF, 0x2F, 0
    };
    VlSmfPlayer p = {0};
    SmfCapture cap = {0};
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) == 0, "load split SysEx");
    vl_smf_advance(&p, 0.0, smf_cb, &cap);
    CHECK(cap.count == 1 && cap.lens[0] == 3 && cap.first[0][0] == 0xF0,
          "first SysEx packet starts at tick zero");
    vl_smf_advance(&p, 0.25, smf_cb, &cap);
    CHECK(cap.count == 3 && cap.lens[1] == 2 && cap.first[1][0] == 2 &&
          cap.first[1][1] == 0xF7, "SysEx continuation at tick 50");
    CHECK(cap.lens[2] == 2 && cap.first[2][0] == 0xC0 && cap.first[2][1] == 5,
          "F7 escape sends only its payload");
    CHECK(!vl_smf_is_finished(&p), "wait for trailing silence");
    vl_smf_advance(&p, 0.25, smf_cb, &cap);
    CHECK(vl_smf_is_finished(&p), "finish at end-of-track tick");
    vl_smf_free(&p);

    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi) - 1) != 0, "reject truncated track");
    vl_smf_free(&p);
    midi[21] = 19 - 1;
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi) - 1) != 0, "reject incomplete meta event");
    CHECK(!p.events && !p.msg_blob, "discard partial events after parse failure");
    vl_smf_free(&p);
    midi[21] = 19;
    midi[11] = 0;
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) != 0, "reject zero tracks");
    vl_smf_free(&p);
    midi[11] = 1;
    midi[13] = 0;
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) != 0, "reject zero PPQ");
    vl_smf_free(&p);
    midi[12] = 0xE7;
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) != 0, "reject zero ticks per frame");
    vl_smf_free(&p);
    midi[13] = 4;
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) == 0 &&
          fabs(p.duration_sec - 1.0) < 1e-6, "25 fps at 4 ticks per frame");
    vl_smf_free(&p);
    memset(midi + 4, 0xFF, 4);
    CHECK(vl_smf_load_memory(&p, midi, sizeof(midi)) != 0, "reject oversized header");
    vl_smf_free(&p);
}

int main(void) {
    printf("=== test_io_util ===\n");
    test_vl70_lcd_and_panel();
    test_svg();
    test_cgrom();
    test_smf();
    test_smf_packets();
    if (g_failures == 0) {
        printf("PASS: all io_util tests passed!\n");
        return 0;
    }
    fprintf(stderr, "FAILED: %d check(s) failed\n", g_failures);
    return 1;
}
