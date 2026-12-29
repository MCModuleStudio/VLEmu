#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vl_dspv_core.h"
#include "vl_dspv70.h"
#include "vl_meg.h"

static void write_slot(VlDspVCore *c, int bank, int slot, uint64_t val) {
    uint32_t lanes[4] = {
        (uint32_t)(val & 0xffffu),
        (uint32_t)((val >> 16) & 0xffffu),
        (uint32_t)((val >> 32) & 0xffffu),
        (uint32_t)((val >> 48) & 0xffffu),
    };
    for (int lane = 0; lane < 4; lane++) {
        vl_dspv_core_write(c, 0x40, lanes[lane]);
        int cmd = (((bank << 2) | lane) << 13) | (1 << 8) | (slot & 255);
        vl_dspv_core_write(c, 0x06, (uint32_t)cmd);
    }
}

static void test_dspv_signed_scaling(void) {
    VlDspVCore c;
    for (int frac = 15; frac <= 31; frac++) {
        assert(vl_dspv_core_init(&c, frac, VL_DSPV_MEMORY_32K, VL_DSPV_READ_DELAY_24_BITS));
        int64_t limit = INT64_C(1) << (frac + 15);
        assert(c.acc_min == -limit);
        assert(c.acc_max == limit - 32768);
        write_slot(&c, 1, 2, UINT64_C(0x80000000));
        assert(c.target[2] == INT32_MIN);
        vl_dspv_core_free(&c);
    }
}

static void test_dspv_core_basics(void) {
    VlDspVCore c;
    assert(vl_dspv_core_init_default(&c, VL_DSPV_MEMORY_32K, VL_DSPV_READ_DELAY_24_BITS));
    assert(vl_dspv_core_is_halted(&c));
    assert(!vl_dspv_core_is_running(&c));

    /* Write external memory word and verify block clear */
    vl_dspv_core_write(&c, 0x20, 0);
    vl_dspv_core_write(&c, 0x22, 0x1000);
    vl_dspv_core_write(&c, 0x24, 0x4000); /* +0.5 */
    assert(c.memory[0x1000] == (int32_t)(0x4000u << 16));

    vl_dspv_core_write(&c, 0x20, 0);
    vl_dspv_core_write(&c, 0x22, 0x1000);
    vl_dspv_core_write(&c, 0x28, 2); /* 2 * 16 = 32 words */
    vl_dspv_core_write(&c, 0x2a, 0x7ad6);
    assert(c.memory[0x1000] == 0);
    assert(c.memory[0x101f] == 0);

    /* Load a tiny program:
     * s0: read MI1 -> T[1] (tSource=2) via slot 128..255, output T[1] on slot 200
     * s200 op=0x11 (Xreg, Xt) T[1] * 1.0 -> acc
     */
    vl_dspv_core_write(&c, 0x00, 1); /* halt */
    /* s140: tSource=2 (MI1 first word), tDest=1 (T1) -> low = 0x2000, hi = (0x1 << 15) | 0x2000 */
    uint64_t s140_op = ((uint64_t)(((1u << 15) | 0x2000u))) << 32;
    write_slot(&c, 0, 140, s140_op);
    /* s200: op=0x11 (Xreg|Xt), tb=1 -> low32 = 0x00110001 */
    write_slot(&c, 0, 200, 0x00110001ULL);

    vl_dspv_core_write(&c, 0x00, 0); /* start */
    assert(vl_dspv_core_is_running(&c));
    assert(!vl_dspv_core_is_halted(&c));
    assert(vl_dspv_core_get_output_slot(&c) == 200);

    int32_t test_in = 0x20000000; /* +0.25 in Q1.31 */
    vl_dspv_core_set_serial_input(&c, 0, test_in, 0);
    int32_t out = vl_dspv_core_sample(&c);
    assert(out == test_in);
    assert(vl_dspv_core_get_t(&c, 1) == test_in);
    vl_dspv_core_set_serial_input(&c, 0, -test_in, 0);
    assert(vl_dspv_core_sample(&c) == -test_in);

    /* Compare sample() vs step() consistency on 16-sample noise + accumulator sequence */
    VlDspVCore a, b;
    assert(vl_dspv_core_init_default(&a, VL_DSPV_MEMORY_32K, VL_DSPV_READ_DELAY_8_BITS));
    assert(vl_dspv_core_init_default(&b, VL_DSPV_MEMORY_32K, VL_DSPV_READ_DELAY_8_BITS));

    /* s1: noise -> T[3] (tSource=5), s2: T[3] * p1(0x4000) -> acc -> R[1], s10: R[1] * p1(0x4000) -> T[1] */
    uint64_t op_noise = ((uint64_t)((3u << 15) | 0x5000u)) << 32;
    uint64_t op_mul   = 0x00910003ULL | (((uint64_t)(1u << 21)) << 32); /* new, Xreg, Xt, T3 * p1 -> R1 */
    uint64_t p_half   = 0x0000000040000000ULL;
    uint64_t op_out   = 0x00110003ULL; /* output slot */

    for (int which = 0; which < 2; which++) {
        VlDspVCore *x = (which == 0) ? &a : &b;
        write_slot(x, 0, 1, op_noise);
        write_slot(x, 0, 2, op_mul);
        write_slot(x, 1, 2, p_half);
        write_slot(x, 0, 10, op_out);
        vl_dspv_core_write(x, 0x00, 0);
    }
    for (int n = 0; n < 16; n++) {
        int32_t oa = vl_dspv_core_sample(&a);
        for (int s = 0; s < VL_DSPV_SLOTS; s++) vl_dspv_core_step(&b, s);
        int32_t ob = vl_dspv_core_get_output(&b);
        assert(oa == ob);
        assert(vl_dspv_core_get_r(&a, 1) == vl_dspv_core_get_r(&b, 1));
        assert(vl_dspv_core_get_t(&a, 3) == vl_dspv_core_get_t(&b, 3));
    }

    /* Check meter readback (low code 0x08 -> meter_value) */
    vl_dspv_core_reset(&c);
    /* s140: tSource=2 (MI1 first word) -> T[1]
     * s141: op=0x99 (NEW|Xreg|ONE|Xt), T1 -> acc
     * s142: low_code=0x08 captures previous into meter_value
     */
    write_slot(&c, 0, 140, s140_op);
    write_slot(&c, 0, 141, 0x00990001ULL);
    write_slot(&c, 0, 142, (((uint64_t)0x08u) << 32));
    vl_dspv_core_write(&c, 0x00, 0);
    vl_dspv_core_set_serial_input(&c, 0, 0x40000000, 0); /* +0.5 */
    vl_dspv_core_sample(&c);
    if (vl_dspv_core_get_meter_high(&c) != 0x4000) {
        fprintf(stderr, "meter_val=0x%08x high=0x%04x low=0x%04x t1=0x%08x\n",
                (unsigned)vl_dspv_core_get_meter_value(&c),
                (unsigned)vl_dspv_core_get_meter_high(&c),
                (unsigned)vl_dspv_core_get_meter_low(&c),
                (unsigned)vl_dspv_core_get_t(&c, 1));
    }
    assert(vl_dspv_core_get_meter_high(&c) == 0x4000);
    assert(vl_dspv_core_get_meter_low(&c) == 0);

    vl_dspv_core_free(&a);
    vl_dspv_core_free(&b);
    vl_dspv_core_free(&c);
    printf("  test_dspv_core_basics: PASS\n");
}

static void test_dspv70_wrapper(void) {
    VlDspV70 d;
    assert(vl_dspv70_init(&d));
    uint16_t s0 = vl_dspv70_read16(&d, 0x02);
    uint16_t s1 = vl_dspv70_read16(&d, 0x02);
    assert((s0 ^ s1) == 0xffffu);

    vl_dspv70_write16(&d, 0x00, 0);
    assert(vl_dspv70_is_running(&d));
    float buf[64];
    vl_dspv70_render(&d, buf, 0, 64);
    for (int i = 0; i < 64; i++) assert(buf[i] == 0.0f);

    vl_dspv70_write8(&d, 0x40, 0x12);
    vl_dspv70_write8(&d, 0x41, 0x34);
    assert(vl_dspv70_read16(&d, 0x40) == 0x1234u);
    vl_dspv70_free(&d);
    printf("  test_dspv70_wrapper: PASS\n");
}

static void meg_set_r9(VlMeg *m, uint8_t slot, uint8_t val) {
    vl_meg_write_reg(m, 0x00, slot);
    vl_meg_write_reg(m, 0x09, val);
}

static void meg_set_const(VlMeg *m, uint8_t idx, int16_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x0c, (uint8_t)((uint16_t)val >> 8));
    vl_meg_write_reg(m, 0x0d, (uint8_t)((uint16_t)val & 0xffu));
}

static void meg_set_off(VlMeg *m, uint8_t idx, uint16_t val) {
    vl_meg_write_reg(m, 0x00, idx);
    vl_meg_write_reg(m, 0x12, (uint8_t)(val >> 8));
    vl_meg_write_reg(m, 0x13, (uint8_t)(val & 0xffu));
}

static void test_meg_blocks(void) {
    VlMeg *m = vl_meg_create();
    assert(m != NULL);
    assert(vl_meg_is_enabled(m));

    /* Bypass before mixer initialized */
    float l = 0, r = 0;
    vl_meg_process(m, 0.25f, &l, &r);
    assert(fabsf(l - 0.25f) < 1e-6f && fabsf(r - 0.25f) < 1e-6f);

    /* Center dry routing: r9[0x46] = r9[0x57] = 0x08 -> 0.7071 * sqrt(2) = 1.0 */
    meg_set_r9(m, 0x46, 0x08);
    meg_set_r9(m, 0x57, 0x08);
    vl_meg_process(m, 0.5f, &l, &r);
    assert(fabsf(l - 0.5f) < 1e-3f && fabsf(r - 0.5f) < 1e-3f);

    /* Disable (bypass) check */
    vl_meg_set_enabled(m, false);
    vl_meg_process(m, 0.3f, &l, &r);
    assert(fabsf(l - 0.3f) < 1e-6f && fabsf(r - 0.3f) < 1e-6f);
    vl_meg_set_enabled(m, true);

    /* Distortion block 3 soft clipper test */
    vl_meg_reset(m);
    meg_set_r9(m, 0x46, 0xff);
    meg_set_r9(m, 0x57, 0xff);
    meg_set_r9(m, 0x25, 0x00); /* DSPV -> Blk3 */
    meg_set_r9(m, 0x75, 0xff); /* dry off */
    meg_set_r9(m, 0x7d, 0x00); /* wet on */
    meg_set_r9(m, 0x4d, 0x08); /* Blk3 -> L */
    meg_set_r9(m, 0x5d, 0x08); /* Blk3 -> R */
    meg_set_const(m, 0x88 + 0x00, 0x0800); /* outGain = 1.0 */
    meg_set_const(m, 0x88 + 0x01, 0x1000); /* drive1 = 2.0 */
    meg_set_const(m, 0x88 + 0x07, 0x1000); /* drive2 = 2.0 */
    meg_set_const(m, 0x88 + 0x0d, (int16_t)0x8000); /* enable soft clipper */
    vl_meg_write_reg(m, 0x00, 3);
    vl_meg_write_reg(m, 0x14, 1);

    float max_dist = 0.0f;
    for (int i = 0; i < 200; i++) {
        vl_meg_process(m, 0.8f, &l, &r);
        if (fabsf(l) > max_dist) max_dist = fabsf(l);
        assert(isfinite(l) && isfinite(r));
        assert(fabsf(l) < 1.0f && fabsf(r) < 1.0f);
    }
    assert(max_dist > 0.3f && max_dist < 0.7f); /* clipped near 0.5 */

    /* Reverb block 4 impulse decay test */
    vl_meg_reset(m);
    vl_meg_destroy(m);
    m = vl_meg_create();
    meg_set_r9(m, 0x32, 0x00); /* dry -> rev */
    meg_set_r9(m, 0x7e, 0x00);
    meg_set_r9(m, 0x7f, 0x00);
    meg_set_r9(m, 0x4e, 0x00);
    meg_set_r9(m, 0x5f, 0x00);
    vl_meg_write_reg(m, 0x00, 4);
    vl_meg_write_reg(m, 0x14, 1);
    meg_set_const(m, 0xd3, 0x4000); /* late L */
    meg_set_const(m, 0xdd, 0x4000); /* late R */
    meg_set_const(m, 0xd4, 0x4000); /* early L */
    meg_set_const(m, 0xde, 0x4000); /* early R */
    for (int i = 0; i < 6; i++) {
        meg_set_const(m, 0xa0 + 2 * i, 0x2000); /* pole */
        meg_set_const(m, 0xa1 + 2 * i, 0x1800); /* b */
        static const uint8_t lg[6] = { 0xe7, 0xe9, 0xf7, 0xf9, 0xfb, 0xfd };
        meg_set_const(m, lg[i], 0x1000); /* gain */
    }
    meg_set_off(m, 0x6b, 0x0000);
    meg_set_off(m, 0x58, 0x0080);

    float tail_energy = 0.0f;
    for (int i = 0; i < 12000; i++) {
        vl_meg_process(m, (i < 16) ? 0.5f : 0.0f, &l, &r);
        assert(isfinite(l) && isfinite(r));
        if (i >= 4000 && i < 10000) tail_energy += l * l + r * r;
    }
    assert(tail_energy > 0.01f);

    /* Chorus block 0 test */
    vl_meg_reset(m);
    vl_meg_destroy(m);
    m = vl_meg_create();
    meg_set_r9(m, 0x04, 0x00);
    meg_set_r9(m, 0x66, 0x00);
    meg_set_r9(m, 0x6e, 0x00);
    meg_set_r9(m, 0x78, 0x00);
    meg_set_r9(m, 0x79, 0x00);
    meg_set_r9(m, 0x48, 0x08);
    meg_set_r9(m, 0x59, 0x08);
    vl_meg_write_reg(m, 0x00, 0);
    vl_meg_write_reg(m, 0x16, 40);
    vl_meg_write_reg(m, 0x17, 60);
    vl_meg_write_reg(m, 0x00, 1);
    vl_meg_write_reg(m, 0x17, 60);
    vl_meg_write_reg(m, 0x00, 5);
    vl_meg_write_reg(m, 0x18, 0x04);
    meg_set_const(m, 0x35, 0x2000);
    meg_set_off(m, 0x02, 200);
    meg_set_off(m, 0x15, 220);

    float cho_energy = 0.0f;
    for (int i = 0; i < 1000; i++) {
        vl_meg_process(m, sinf(6.2831853f * 440.0f * i / 44100.0f) * 0.4f, &l, &r);
        assert(isfinite(l) && isfinite(r));
        if (i >= 400) cho_energy += l * l + r * r;
    }
    assert(cho_energy > 1.0f);

    vl_meg_destroy(m);
    printf("  test_meg_blocks: PASS\n");
}

int main(void) {
    printf("=== test_dsp_meg ===\n");
    test_dspv_signed_scaling();
    test_dspv_core_basics();
    test_dspv70_wrapper();
    test_meg_blocks();
    printf("ALL DSP/MEG TESTS PASSED\n");
    return 0;
}
