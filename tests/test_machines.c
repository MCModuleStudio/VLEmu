#include "vl_machine_vl1.h"
#include "vl_machine_vl70.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>

#define TEST_SKIPPED 77

static void assert_true(int cond, const char *msg) {
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        exit(1);
    }
}

static int test_vl1_boot_and_audio(void) {
    Vl1Machine *m = (Vl1Machine *)calloc(1, sizeof(Vl1Machine));
    assert_true(m != NULL, "calloc Vl1Machine");
    if (!vl1_machine_init(m, NULL)) {
        printf("SKIP VL1 test (ROM not found)\n");
        free(m);
        return TEST_SKIPPED;
    }
    DWORD t0 = GetTickCount();
    vl1_machine_run_samples(m, VL1_SAMPLE_RATE * 18);
    DWORD dt = GetTickCount() - t0;

    printf("VL1 18s boot in %lu ms (%.2fx RT), Master PC=0x%06X, det=%u, s1a=%d s1b=%d s2a=%d fx=%d\n",
           (unsigned long)dt, 18000.0 / (dt ? dt : 1),
           vl_m68k_get_pc(&m->master_cpu),
           m->main_ram[0x000F0Du],
           m->audio.slave1_dsp_a.program_upload_count,
           m->audio.slave1_dsp_b.program_upload_count,
           m->audio.slave2_dsp_a.program_upload_count,
           m->audio.master_fx_dsp.program_upload_count);

    assert_true(m->main_ram[0x000F0Du] == 2, "VL1 detected 2 Element Sub-CPUs");
    assert_true(m->slave1_released && m->slave2_released, "Both Slave Sub-CPUs running");

    /* Trigger VOICE_2 (A02 Tenor Sax) + NoteOn C4 + Breath */
    vl1_panel_press_button(&m->panel_state, VL1_BTN_VOICE_2);
    vl1_machine_run_samples(m, 4800);
    vl1_panel_release_button(&m->panel_state, VL1_BTN_VOICE_2);
    vl1_machine_run_samples(m, VL1_SAMPLE_RATE * 5);

    uint8_t bc[3] = { 0xB0, 0x02, 110 };
    uint8_t on[3] = { 0x90, 0x3C, 115 };
    vl1_panel_set_breath(&m->panel_state, 110);
    vl1_machine_queue_midi(m, bc, 3);
    vl1_machine_queue_midi(m, on, 3);

    float pk = 0.0f;
    for (int i = 0; i < VL1_SAMPLE_RATE / 2; i++) {
        float l, r;
        vl1_machine_step_sample(m, &l, &r);
        assert_true(isfinite(l) && isfinite(r), "VL1 finite audio");
        float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        if (a > pk) pk = a;
    }
    printf("VL1 Tenor Sax C4 0.5s peak = %.5f\n", pk);
    assert_true(pk > 0.01f, "VL1 produced real audio");

    vl1_panel_take_peak_left(&m->panel_state);
    vl1_panel_set_breath(&m->panel_state, 0);
    uint8_t off[6] = { 0x80, 0x3C, 0, 0xB0, 0x02, 0 };
    vl1_machine_queue_midi(m, off, 6);
    vl1_machine_run_samples(m, VL1_SAMPLE_RATE * 4);
    vl1_panel_take_peak_left(&m->panel_state);
    vl1_machine_run_samples(m, VL1_SAMPLE_RATE / 10);
    float after = vl1_panel_take_peak_left(&m->panel_state);
    printf("VL1 meter peak after release = %.5f\n", after);
    assert_true(after < pk * 0.5f, "VL1 peak meter falls after the note ends");

    vl1_machine_free(m);
    free(m);
    printf("PASS test_vl1_boot_and_audio\n");
    return 0;
}

static void vl1_tap(Vl1Machine *m, Vl1Button btn) {
    vl1_panel_press_button(&m->panel_state, btn);
    vl1_machine_run_samples(m, 4800);
    vl1_panel_release_button(&m->panel_state, btn);
    vl1_machine_run_samples(m, 24000);
}

static int test_vl1_demo_syndia(void) {
    Vl1Machine *m = (Vl1Machine *)calloc(1, sizeof(Vl1Machine));
    assert_true(m != NULL, "calloc Vl1Machine for demo");
    if (!vl1_machine_init(m, NULL)) {
        printf("SKIP VL1 demo test (ROM not found)\n");
        free(m);
        return TEST_SKIPPED;
    }
    vl1_machine_run_samples(m, VL1_SAMPLE_RATE * 18);
    vl1_tap(m, VL1_BTN_UTILITY);
    vl1_tap(m, VL1_BTN_F5);
    vl1_tap(m, VL1_BTN_ENTER_SOUND);
    vl1_tap(m, VL1_BTN_INC_YES);
    vl1_tap(m, VL1_BTN_F8); /* Run song 01:Syndia */

    char lcd[8 * 41 + 1];
    float l, r;
    for (int second = 0; second < 25; second++) {
        double energy = 0.0;
        for (int i = 0; i < VL1_SAMPLE_RATE; i++) {
            vl1_machine_step_sample(m, &l, &r);
            assert_true(isfinite(l) && isfinite(r), "VL1 demo finite audio");
            energy += (double)l * l + (double)r * r;
        }
        vl_t6963c_dump_text_lines(&m->lcd, lcd, sizeof(lcd));
        assert_true(strstr(lcd, "01:Syndia") != NULL, "VL1 demo screen stayed on 01:Syndia (no reboot)");
        if (second >= 2) {
            double rms = sqrt(energy / (2.0 * VL1_SAMPLE_RATE));
            assert_true(rms >= 0.001, "VL1 demo produced sustained audio");
        }
    }
    vl1_machine_free(m);
    free(m);
    printf("PASS test_vl1_demo_syndia (25s, 0 reboots)\n");
    return 0;
}

static int test_vl70_boot_and_audio(void) {
    Vl70Machine *m = (Vl70Machine *)calloc(1, sizeof(Vl70Machine));
    assert_true(m != NULL, "calloc Vl70Machine");
    if (!vl70_machine_init(m, NULL)) {
        printf("SKIP VL70-m test (VL70-m.bin not found)\n");
        free(m);
        return TEST_SKIPPED;
    }
    if (m->blank_ram) {
        assert_true(vl70_machine_factory_set(m), "VL70-m factory set succeeded");
    }
    vl70_machine_run_samples(m, VL70_SAMPLE_RATE * 5);
    uint8_t bc[3] = { 0xB0, 0x02, 110 };
    uint8_t on[3] = { 0x90, 0x3C, 115 };
    vl70_machine_queue_midi(m, bc, 3);
    vl70_machine_queue_midi(m, on, 3);
    float pk = 0.0f;
    for (int i = 0; i < VL70_SAMPLE_RATE / 2; i++) {
        float l, r;
        vl70_machine_step_sample(m, &l, &r);
        assert_true(isfinite(l) && isfinite(r), "VL70-m finite audio");
        float a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        if (a > pk) pk = a;
    }
    printf("VL70-m C4 0.5s peak = %.5f\n", pk);
    assert_true(pk > 0.01f, "VL70-m produced real audio");
    vl70_machine_free(m);
    free(m);
    printf("PASS test_vl70_boot_and_audio\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "";
    if (strcmp(name, "vl1-boot") == 0) return test_vl1_boot_and_audio();
    if (strcmp(name, "vl1-demo") == 0) return test_vl1_demo_syndia();
    if (strcmp(name, "vl70-boot") == 0) return test_vl70_boot_and_audio();
    fprintf(stderr, "usage: test_machines vl1-boot|vl1-demo|vl70-boot\n");
    return 1;
}
