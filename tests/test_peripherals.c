#include "vl_assets.h"
#include "vl_smf.h"
#include "vl_t6963c.h"
#include "vl_fdc.h"
#include "vl_vl1_panel_hw.h"
#include "vl_vl70_hw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;

static void check(int cond, const char *msg) {
    g_checks++;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static void check_eq(int exp, int act, const char *msg) {
    g_checks++;
    if (exp != act) {
        fprintf(stderr, "FAIL: %s (expected 0x%X, got 0x%X)\n", msg, exp, act);
        exit(1);
    }
}

static void test_t6963c(void) {
    VlT6963C lcd;
    vl_t6963c_init(&lcd);
    check((vl_t6963c_read_status(&lcd) & 0x03) == 0x03, "T6963C STA0+STA1 ready");

    vl_t6963c_write_command(&lcd, 0x80);
    vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_data(&lcd, 0x10); vl_t6963c_write_command(&lcd, 0x40);
    vl_t6963c_write_data(&lcd, 0x28); vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_command(&lcd, 0x41);
    vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_command(&lcd, 0x42);
    vl_t6963c_write_data(&lcd, 0x28); vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_command(&lcd, 0x43);
    vl_t6963c_write_data(&lcd, 0x03); vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_command(&lcd, 0x22);
    vl_t6963c_write_command(&lcd, 0x9C);
    vl_t6963c_write_command(&lcd, 0x81);

    vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_data(&lcd, 0x10); vl_t6963c_write_command(&lcd, 0x24);
    vl_t6963c_write_command(&lcd, 0xB0);
    const char *msg = "VL1 PLAY";
    for (size_t i = 0; msg[i]; i++) vl_t6963c_write_data(&lcd, (uint8_t)(msg[i] - 0x20));
    vl_t6963c_write_command(&lcd, 0xB2);

    char txt[400];
    vl_t6963c_dump_text_lines(&lcd, txt, sizeof(txt));
    check(strncmp(txt, "VL1 PLAY", 8) == 0, "T6963C dump_text_lines starts with VL1 PLAY");

    /* Custom CGRAM + EXOR cancel test */
    vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_data(&lcd, 0x1C); vl_t6963c_write_command(&lcd, 0x24);
    vl_t6963c_write_data(&lcd, 0x3F); vl_t6963c_write_command(&lcd, 0xC0);
    vl_t6963c_write_data(&lcd, 0x0A); vl_t6963c_write_data(&lcd, 0x10); vl_t6963c_write_command(&lcd, 0x24);
    vl_t6963c_write_data(&lcd, 0x80); vl_t6963c_write_command(&lcd, 0xC0);

    uint8_t px[VL_T6963C_PIXEL_COUNT];
    vl_t6963c_render_240x64(&lcd, px);
    for (int x = 60; x < 66; x++) check_eq(1, px[x], "T6963C custom CGRAM pixel lit");

    vl_t6963c_write_data(&lcd, 0x0A); vl_t6963c_write_data(&lcd, 0x00); vl_t6963c_write_command(&lcd, 0x24);
    vl_t6963c_write_data(&lcd, 0x3F); vl_t6963c_write_command(&lcd, 0xC4);
    vl_t6963c_render_240x64(&lcd, px);
    for (int x = 60; x < 66; x++) check_eq(0, px[x], "T6963C EXOR cancel pixel dark");
}

static void test_fdc(void) {
    VlFdc fdc;
    vl_fdc_init(&fdc);
    vl_fdc_write8(&fdc, 1, 0xD3);
    vl_fdc_write8(&fdc, 1, 0xFF);
    check_eq(0x80, vl_fdc_read8(&fdc, 1) & 0xD0, "FDC boot poll 1");
    vl_fdc_write8(&fdc, 1, 0xE2);
    check_eq(0x80, vl_fdc_read8(&fdc, 1) & 0xD0, "FDC boot poll 2");
    static const uint8_t spec[4] = { 0x2B, 0xD0, 0x11, 0x00 };
    for (int i = 0; i < 4; i++) {
        check_eq(0x80, vl_fdc_read8(&fdc, 1) & 0xC0, "FDC specify poll");
        vl_fdc_write8(&fdc, 3, spec[i]);
    }
    check_eq(0x80, vl_fdc_read8(&fdc, 1) & 0xD0, "FDC post-specify idle");
    vl_fdc_write8(&fdc, 1, 0xD2);
    vl_fdc_free(&fdc);
}

static int g_int1_count = 0;
static void on_int1(void *ctx) { (void)ctx; g_int1_count++; }

static void test_vl1_panel_hw(void) {
    VlT6963C lcd;
    VlFdc fdc;
    Vl1PanelState st;
    Vl1PanelHw hw;
    vl_t6963c_init(&lcd);
    vl_fdc_init(&fdc);
    vl1_panel_state_init(&st, &lcd, &fdc);
    vl1_panel_hw_init(&hw, &st, &lcd, &fdc);

    vl1_panel_hw_write_led_latch(&hw, 0x0001);
    vl1_panel_hw_write_led_latch(&hw, 0x0801);
    check(vl1_panel_is_play_led(&st) && !vl1_panel_is_edit_led(&st), "PLAY LED on");
    vl1_panel_hw_write_led_latch(&hw, 0x0080);
    vl1_panel_hw_write_led_latch(&hw, 0x0180);
    check_eq(0x8000, vl1_panel_get_voice_led_bits(&st), "VOICE 16 LED on");

    g_int1_count = 0;
    vl1_panel_press_button(&st, VL1_BTN_F1);
    vl1_panel_release_button(&st, VL1_BTN_F1);
    static const int exp[4] = { 0x80, 0x10, 0x81, 0x10 };
    for (int i = 0; i < 4; i++) {
        vl1_panel_hw_poll_sub_cpu_irq(&hw, on_int1, NULL);
        check_eq(exp[i], vl1_panel_hw_read_sub_cpu_byte(&hw), "Sub-CPU switch byte");
    }
    check_eq(4, g_int1_count, "INT1 count == 4");

    /* Data dial polarity: bit 14 == 0 for CW/INC, 1 for CCW/DEC */
    vl1_panel_turn_data_dial(&st, 1);
    uint16_t pin = vl1_panel_hw_get_parallel_input(&hw, 0x8000);
    check((pin & 0x2000) != 0 && (pin & 0x4000) == 0, "Dial CW pulse=1 dir=0");
    vl1_panel_hw_on_parallel_output(&hw, 0x0000);
    vl1_panel_hw_on_parallel_output(&hw, 0x8000);
    check((vl1_panel_hw_get_parallel_input(&hw, 0x8000) & 0x2000) == 0, "Dial latch cleared");

    vl1_panel_turn_data_dial(&st, -1);
    pin = vl1_panel_hw_get_parallel_input(&hw, 0x8000);
    check((pin & 0x2000) != 0 && (pin & 0x4000) != 0, "Dial CCW pulse=1 dir=1");

    /* Battery ADC mux 0x0F >= 0x94 */
    vl1_panel_hw_on_parallel_output(&hw, 0x800F);
    vl1_panel_hw_on_parallel_output(&hw, 0x801F);
    vl1_panel_hw_on_parallel_output(&hw, 0x800F);
    check(vl1_panel_hw_read_adc(&hw) >= 0x94, "Battery ADC >= 0x94");

    /* Inverted Breath ch 0 */
    vl1_panel_set_breath(&st, 0);
    vl1_panel_hw_on_parallel_output(&hw, 0x8000);
    vl1_panel_hw_on_parallel_output(&hw, 0x8010);
    vl1_panel_hw_on_parallel_output(&hw, 0x8000);
    check_eq(0xFF, vl1_panel_hw_read_adc(&hw), "Breath=0 -> 0xFF");

    vl1_panel_state_destroy(&st);
    vl_fdc_free(&fdc);
}

typedef struct { int count; int note_ons; int note_offs; } SmfLog;
static void smf_cb(void *ctx, const uint8_t *msg, int len) {
    SmfLog *log = (SmfLog *)ctx;
    log->count++;
    if (len >= 3 && (msg[0] & 0xF0) == 0x90 && msg[2] > 0) log->note_ons++;
    if (len >= 3 && ((msg[0] & 0xF0) == 0x80 || ((msg[0] & 0xF0) == 0x90 && msg[2] == 0))) log->note_offs++;
}

static void test_smf(void) {
    /* In-memory SMF Type 1, 2 tracks, division=480 TPQ */
    static const uint8_t midi[] = {
        'M','T','h','d', 0,0,0,6, 0,1, 0,2, 0x01,0xE0,
        /* Track 0: tempo 500000 us/q (120 BPM) + End of Track */
        'M','T','r','k', 0,0,0,11,
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,
        0x00, 0xFF, 0x2F, 0x00,
        /* Track 1: NoteOn C4 at t=0, NoteOff C4 at tick=480 (0.5s) + EOT */
        'M','T','r','k', 0,0,0,13,
        0x00, 0x90, 0x3C, 0x64,
        0x83, 0x60, 0x80, 0x3C, 0x00,
        0x00, 0xFF, 0x2F, 0x00
    };
    VlSmfPlayer p;
    check(vl_smf_load_memory(&p, midi, sizeof(midi)) == 0, "SMF load_memory");
    check(p.duration_sec > 0.49 && p.duration_sec < 0.51, "SMF duration ~0.5s");
    SmfLog log = {0, 0, 0};
    vl_smf_advance(&p, 0.25, smf_cb, &log);
    check_eq(1, log.note_ons, "SMF NoteOn fired at 0.25s");
    check_eq(0, log.note_offs, "SMF NoteOff not yet at 0.25s");
    vl_smf_advance(&p, 0.30, smf_cb, &log);
    check_eq(1, log.note_offs, "SMF NoteOff fired by 0.55s");
    check(vl_smf_is_finished(&p), "SMF finished");
    vl_smf_free(&p);
}

static void test_vl70_hw_and_svg(void) {
    Vl70MuLcd lcd;
    Vl70Panel p;
    vl_vl70_lcd_init(&lcd);
    vl_vl70_panel_init(&p, &lcd);
    /* Write 'A' via P6 falling E strobe with RS=1 (bit 2) */
    vl_vl70_panel_write(&p, 0xFFFFD3, 'A');
    vl_vl70_panel_write(&p, 0xFFFFC9, 0x07);
    vl_vl70_panel_write(&p, 0xFFFFCB, 0x05);
    vl_vl70_panel_write(&p, 0xFFFFCB, 0x04);
    char line[41];
    vl_vl70_lcd_get_line(&lcd, 0, line, sizeof(line));
    check(line[0] == 'A', "VL70 MuLcd wrote 'A'");

    /* Matrix press/read check */
    vl_vl70_panel_press(&p, VL70_BTN_PLAY);
    vl_vl70_panel_write(&p, 0xFFFFD7, (uint8_t)~0x01); /* row 0 selected */
    check((vl_vl70_panel_read(&p, 0xFFFFD7) & 0x04) == 0, "VL70 PLAY key active-low");
    vl_vl70_panel_release_all(&p);

    Vl70MuLcdSvg svg;
    char path[VL_ASSET_PATH_MAX];
    if (!vl_asset_find("vl70", "mulcd.svg", path, sizeof(path))) {
        printf("SKIP: mulcd.svg not found\n");
        return;
    }
    bool ok = vl_vl70_svg_load(&svg, path);
    check(ok, "mulcd.svg parsed OK");
    check(svg.segment_count == 1837 + 142, "mulcd.svg segment count == 1979");
    check(svg.width > 100.0 && svg.height > 20.0, "mulcd.svg valid dimensions");
    vl_vl70_svg_free(&svg);
}

int main(void) {
    test_t6963c();
    test_fdc();
    test_vl1_panel_hw();
    test_smf();
    test_vl70_hw_and_svg();
    printf("test_peripherals: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}
