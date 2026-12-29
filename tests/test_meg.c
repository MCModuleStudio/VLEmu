#include "vl_meg.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); } \
} while (0)

static void write_r9(VlMeg *m, uint8_t slot, uint8_t val) {
    vl_meg_write_reg(m, 0x00, slot);
    vl_meg_write_reg(m, 0x09, val);
}

static void write_const(VlMeg *m, uint8_t idx, int16_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x0c, (uint8_t)((uint16_t)val >> 8));
    vl_meg_write_reg(m, 0x0d, (uint8_t)((uint16_t)val & 0xffu));
}

static void write_offset(VlMeg *m, uint8_t idx, uint16_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x12, (uint8_t)(val >> 8));
    vl_meg_write_reg(m, 0x13, (uint8_t)(val & 0xffu));
}

static void write_r14(VlMeg *m, uint8_t idx, uint8_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x14, val);
}

static void write_r16(VlMeg *m, uint8_t idx, uint8_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x16, val);
}

static void write_r17(VlMeg *m, uint8_t idx, uint8_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x17, val);
}

static void write_r18(VlMeg *m, uint8_t idx, uint8_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x18, val);
}

static void test_bypass_and_dry(void) {
    VlMeg *m = vl_meg_create();
    CHECK(m != NULL, "vl_meg_create returns non-null");
    CHECK(vl_meg_is_enabled(m), "enabled by default");

    /* Before mixer init, passes dry through */
    float l = 0.0f, r = 0.0f;
    vl_meg_process(m, 0.25f, &l, &r);
    CHECK(fabsf(l - 0.25f) < 1e-6f && fabsf(r - 0.25f) < 1e-6f, "uninit mixer bypasses dry");

    /* Register readback */
    CHECK(vl_meg_read_reg(m, 0x02) == 0, "read reg 0x02 returns 0");
    CHECK(vl_meg_read_reg(m, 0x10) == 0, "read reg 0x10 returns 0");
    CHECK(vl_meg_read_reg(m, 0x11) == 0, "read reg 0x11 returns 0");

    /* Center-panned dry: r9[0x46]=0x08 (-3dB), r9[0x57]=0x08 (-3dB) -> *sqrt(2) == unity */
    write_r9(m, 0x46, 0x08);
    write_r9(m, 0x57, 0x08);
    vl_meg_process(m, 0.3f, &l, &r);
    CHECK(fabsf(l - 0.3f) < 1e-3f && fabsf(r - 0.3f) < 1e-3f, "dry unity gain matches");

    /* Explicit bypass */
    vl_meg_set_enabled(m, false);
    CHECK(!vl_meg_is_enabled(m), "vl_meg_is_enabled reflects false");
    vl_meg_process(m, -0.42f, &l, &r);
    CHECK(fabsf(l + 0.42f) < 1e-6f && fabsf(r + 0.42f) < 1e-6f, "explicit bypass passes dry");

    /* NaN/Inf sanitization when active */
    vl_meg_set_enabled(m, true);
    vl_meg_process(m, NAN, &l, &r);
    CHECK(isfinite(l) && isfinite(r), "NaN input sanitized");
    vl_meg_process(m, INFINITY, &l, &r);
    CHECK(isfinite(l) && isfinite(r), "Inf input sanitized");

    vl_meg_destroy(m);
}

static void test_dist_eq_cf8dc36(void) {
    VlMeg *m = vl_meg_create();

    /* Route DSPV -> Blk3 (r9[0x25]=0), wet=0 (r9[0x7d]=0), Blk3 -> DAC L/R (r9[0x4d/0x5d]=0x08) */
    write_r9(m, 0x25, 0x00);
    write_r9(m, 0x75, 0xff);
    write_r9(m, 0x7d, 0x00);
    write_r9(m, 0x4d, 0x08);
    write_r9(m, 0x5d, 0x08);
    write_r14(m, 3, 1);

    /* c[0x88 + ...] Distortion mode: c[+0d]=0x8000, c[+00]=0x0800 (1.0), c[+01]=0x1000 (2.0), c[+07]=0x1000 (2.0) */
    write_const(m, 0x88 + 0x00, 0x0800); /* outGain = 1.0 */
    write_const(m, 0x88 + 0x01, 0x1000); /* drive1  = 2.0 */
    write_const(m, 0x88 + 0x07, 0x1000); /* drive2  = 2.0 */
    write_const(m, 0x88 + 0x0d, (int16_t)0x8000);
    /* Low shelf with a1 = 0 and b0 = 1.5 in Q2.14 */
    write_const(m, 0x88 + 0x03, 0x0000);
    write_const(m, 0x88 + 0x05, 0x0000);
    write_const(m, 0x88 + 0x06, 0x6000); /* b0 = 1.5 */

    float max_abs = 0.0f;
    float l = 0.0f, r = 0.0f;
    bool all_finite = true;
    /* Feed 0.25 sine -> drive1*drive2*in = 1.0 -> clipStage(1.0) = 0.5 -> *1.5 = 0.75 (not clipped by +/-1) */
    for (int i = 0; i < 4000; i++) {
        float s = 0.25f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 44100.0f);
        vl_meg_process(m, s, &l, &r);
        if (!isfinite(l) || !isfinite(r)) all_finite = false;
        if (fabsf(l) > max_abs) max_abs = fabsf(l);
        if (fabsf(r) > max_abs) max_abs = fabsf(r);
    }
    CHECK(all_finite, "dist+lowshelf outputs finite");
    CHECK(max_abs > 0.5f && max_abs <= 1.01f, "dist+lowshelf produces expected clipped amplitude");

    /* Check DRAM clear strobe resets block 3 */
    vl_meg_write_reg(m, 0x02, 0x08);
    CHECK(vl_meg_read_reg(m, 0x02) == 0, "DRAM clear strobe completes");

    vl_meg_destroy(m);
}

static void test_chorus_and_phaser(void) {
    VlMeg *m = vl_meg_create();

    /* Route DSPV -> Chorus (r9[0x04]=0), gate (r9[0x66/0x6e]=0), wet (r9[0x78/0x79]=0), DAC (r9[0x48/0x59]=0x08) */
    write_r9(m, 0x04, 0x00);
    write_r9(m, 0x66, 0x00);
    write_r9(m, 0x6e, 0x00);
    write_r9(m, 0x78, 0x00);
    write_r9(m, 0x79, 0x00);
    write_r9(m, 0x48, 0x08);
    write_r9(m, 0x59, 0x08);

    write_const(m, 0x0e, 0x4000); /* non-zero const so chorus is active */
    write_const(m, 0x35, 0x3000); /* feedback */
    write_offset(m, 0x02, 300);
    write_offset(m, 0x15, 320);
    write_r16(m, 0, 24);
    write_r17(m, 0, 60);
    write_r17(m, 3, 60);
    write_r18(m, 1, 0x08);
    write_r18(m, 5, 0x0c); /* 180 deg stereo */
    vl_meg_write_reg(m, 0x15, 0x01); /* commit LFO 0 */

    bool all_finite = true;
    float stereo_diff = 0.0f;
    float energy = 0.0f;
    for (int i = 0; i < 4000; i++) {
        float s = 0.3f * sinf(2.0f * 3.14159265f * 330.0f * (float)i / 44100.0f);
        float l, r;
        vl_meg_process(m, s, &l, &r);
        if (!isfinite(l) || !isfinite(r)) all_finite = false;
        stereo_diff += fabsf(l - r);
        energy += l * l + r * r;
    }
    CHECK(all_finite, "chorus outputs finite");
    CHECK(energy > 1.0f, "chorus has significant output energy");
    CHECK(stereo_diff > 1.0f, "chorus produces stereo spread");

    /* Switch Block 0 to Phaser (prog = 5) */
    vl_meg_write_reg(m, 0x03, 5);
    write_const(m, 0x01, 0x3800); /* feedback */
    write_const(m, 0x1a, 0x4000); /* span */
    write_const(m, 0x1b, 0x2000); /* base */
    all_finite = true;
    energy = 0.0f;
    for (int i = 0; i < 2000; i++) {
        float s = 0.3f * sinf(2.0f * 3.14159265f * 440.0f * (float)i / 44100.0f);
        float l, r;
        vl_meg_process(m, s, &l, &r);
        if (!isfinite(l) || !isfinite(r)) all_finite = false;
        energy += l * l + r * r;
    }
    CHECK(all_finite, "phaser outputs finite");
    CHECK(energy > 1.0f, "phaser has significant output energy");

    vl_meg_destroy(m);
}

static void test_variation_and_reverb(void) {
    VlMeg *m = vl_meg_create();

    /* Variation route */
    write_r9(m, 0x10, 0x00);
    write_r9(m, 0x11, 0x00);
    write_r9(m, 0x67, 0x00);
    write_r9(m, 0x6f, 0x00);
    write_r9(m, 0x7a, 0x00);
    write_r9(m, 0x7b, 0x00);
    write_r9(m, 0x4a, 0x08);
    write_r9(m, 0x5b, 0x08);

    /* Prog 2: Delay L,C,R */
    vl_meg_write_reg(m, 0x03, 2 << 3);
    write_const(m, 0x38 + 0x0d, 0x2000);
    write_const(m, 0x45, 0x2000);
    write_const(m, 0x5d, 0x4000);
    write_offset(m, 0x1d, 200);
    write_offset(m, 0x27, 350);
    write_offset(m, 0x1e, 500);
    write_offset(m, 0x1c, 500);

    bool all_finite = true;
    float tail = 0.0f;
    for (int i = 0; i < 2000; i++) {
        float s = (i < 10) ? 0.5f : 0.0f;
        float l, r;
        vl_meg_process(m, s, &l, &r);
        if (!isfinite(l) || !isfinite(r)) all_finite = false;
        if (i >= 180 && i < 600) tail += fabsf(l) + fabsf(r);
    }
    CHECK(all_finite, "variation Delay LCR finite");
    CHECK(tail > 0.5f, "variation Delay LCR produces echo tail");

    /* Prog 1 with r14[2]=1: AutoWah */
    write_r14(m, 2, 1);
    vl_meg_write_reg(m, 0x03, 1 << 3);
    write_const(m, 0x38, 1);
    write_const(m, 0x39, 20000);
    write_const(m, 0x4b, 20000);
    write_const(m, 0x53, 8192);
    all_finite = true;
    for (int i = 0; i < 1000; i++) {
        float s = 0.3f * sinf(2.0f * 3.14159265f * 500.0f * (float)i / 44100.0f);
        float l, r;
        vl_meg_process(m, s, &l, &r);
        if (!isfinite(l) || !isfinite(r)) all_finite = false;
    }
    CHECK(all_finite, "variation AutoWah finite");

    /* System Reverb Block 4 */
    vl_meg_reset(m);
    write_r9(m, 0x32, 0x00);
    write_r9(m, 0x7e, 0x00);
    write_r9(m, 0x7f, 0x00);
    write_r9(m, 0x4e, 0x08);
    write_r9(m, 0x5f, 0x08);
    write_r14(m, 4, 1);
    write_const(m, 0xd3, 0x4000); /* late L */
    write_const(m, 0xdd, 0x4000); /* late R */
    write_const(m, 0xd4, 0x3000); /* early L */
    write_const(m, 0xde, 0x3000); /* early R */
    write_const(m, 0xb4, 0x3000);
    write_const(m, 0xc4, 0x3000);
    for (int i = 0; i < 6; i++) {
        write_const(m, (uint8_t)(0xa0 + 2 * i), 0x2000); /* pole */
        write_const(m, (uint8_t)(0xa1 + 2 * i), 0x1800); /* b */
    }
    write_const(m, 0xe7, 0x2000);
    write_const(m, 0xe9, 0x2000);
    write_const(m, 0xf7, 0x2000);
    write_const(m, 0xf9, 0x2000);
    write_const(m, 0xfb, 0x2000);
    write_const(m, 0xfd, 0x2000);

    float mono[1024], lo[1024], ro[1024];
    for (int i = 0; i < 1024; i++) mono[i] = (i < 8) ? 0.6f : 0.0f;
    vl_meg_process_block(m, mono, lo, ro, 1024);

    all_finite = true;
    float rev_energy = 0.0f;
    for (int i = 0; i < 1024; i++) {
        if (!isfinite(lo[i]) || !isfinite(ro[i])) all_finite = false;
        rev_energy += fabsf(lo[i]) + fabsf(ro[i]);
    }
    CHECK(all_finite, "reverb block outputs finite");
    CHECK(rev_energy > 0.1f, "reverb block produces tail energy");

    /* Run further to verify late tank lines emit sound */
    for (int i = 0; i < 1024; i++) mono[i] = 0.0f;
    float late_energy = 0.0f;
    for (int b = 0; b < 6; b++) {
        vl_meg_process_block(m, mono, lo, ro, 1024);
        for (int i = 0; i < 1024; i++) {
            if (!isfinite(lo[i]) || !isfinite(ro[i])) all_finite = false;
            late_energy += fabsf(lo[i]) + fabsf(ro[i]);
        }
    }
    CHECK(all_finite, "reverb late tank finite");
    CHECK(late_energy > 0.1f, "reverb late tank emits tail");

    vl_meg_destroy(m);
}

int main(void) {
    test_bypass_and_dry();
    test_dist_eq_cf8dc36();
    test_chorus_and_phaser();
    test_variation_and_reverb();

    printf("test_meg: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
