#include "vl_ringbuf.h"
#include "vl_h83002.h"
#include "vl_m68000.h"
#include "vl_tmp68301.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_passed = 0;
static int g_failed = 0;

static void check(const char *name, bool cond) {
    if (cond) {
        g_passed++;
    } else {
        g_failed++;
        fprintf(stderr, "FAIL: %s\n", name);
    }
}

static void check_eq(const char *name, uint32_t expected, uint32_t actual) {
    if (expected == actual) {
        g_passed++;
    } else {
        g_failed++;
        fprintf(stderr, "FAIL: %s (expected 0x%08X, got 0x%08X)\n", name, expected, actual);
    }
}

/* ---------- Test Bus for M68000 + TMP68301 ---------- */

typedef struct {
    uint8_t ram[0x10000];
    VlTmp68301 mcu;
    uint8_t tx_buf[16];
    int tx_count;
} TestBus68k;

static uint8_t tb_read8(void *ctx, uint32_t addr) {
    TestBus68k *tb = (TestBus68k *)ctx;
    if (vl_tmp68301_handles(addr)) return vl_tmp68301_read8(&tb->mcu, addr);
    return tb->ram[addr & 0xFFFFu];
}

static uint16_t tb_read16(void *ctx, uint32_t addr) {
    TestBus68k *tb = (TestBus68k *)ctx;
    if (vl_tmp68301_handles(addr)) return vl_tmp68301_read16(&tb->mcu, addr);
    uint32_t a = addr & 0xFFFFu;
    return (uint16_t)(((uint16_t)tb->ram[a] << 8) | tb->ram[(a + 1u) & 0xFFFFu]);
}

static uint32_t tb_read32(void *ctx, uint32_t addr) {
    return ((uint32_t)tb_read16(ctx, addr) << 16) | tb_read16(ctx, addr + 2u);
}

static void tb_write8(void *ctx, uint32_t addr, uint8_t val) {
    TestBus68k *tb = (TestBus68k *)ctx;
    if (vl_tmp68301_handles(addr)) { vl_tmp68301_write8(&tb->mcu, addr, val); return; }
    tb->ram[addr & 0xFFFFu] = val;
}

static void tb_write16(void *ctx, uint32_t addr, uint16_t val) {
    TestBus68k *tb = (TestBus68k *)ctx;
    if (vl_tmp68301_handles(addr)) { vl_tmp68301_write16(&tb->mcu, addr, val); return; }
    uint32_t a = addr & 0xFFFFu;
    tb->ram[a] = (uint8_t)(val >> 8);
    tb->ram[(a + 1u) & 0xFFFFu] = (uint8_t)(val & 0xFFu);
}

static void tb_write32(void *ctx, uint32_t addr, uint32_t val) {
    tb_write16(ctx, addr, (uint16_t)(val >> 16));
    tb_write16(ctx, addr + 2u, (uint16_t)(val & 0xFFFFu));
}

static int tb_irq_ack(void *ctx, int level) {
    TestBus68k *tb = (TestBus68k *)ctx;
    return vl_tmp68301_ack_irq(&tb->mcu, level);
}

static void tb_uart_tx(void *ctx, uint8_t b) {
    TestBus68k *tb = (TestBus68k *)ctx;
    if (tb->tx_count < 16) tb->tx_buf[tb->tx_count++] = b;
}

static uint16_t tb_pio_in(void *ctx) {
    (void)ctx;
    return 0xA520u;
}

static void tb_init(TestBus68k *tb, VlBus68k *bus, const char *name) {
    memset(tb, 0, sizeof(*tb));
    vl_tmp68301_init(&tb->mcu, name);
    bus->ctx = tb;
    bus->read8 = tb_read8;
    bus->read16 = tb_read16;
    bus->read32 = tb_read32;
    bus->write8 = tb_write8;
    bus->write16 = tb_write16;
    bus->write32 = tb_write32;
    bus->irq_ack = tb_irq_ack;
}

static void tb_words(TestBus68k *tb, uint32_t addr, const uint16_t *w, int n) {
    for (int i = 0; i < n; i++) {
        tb_write16(tb, addr + (uint32_t)(i * 2), w[i]);
    }
}

static void test_ringbuf(void) {
    uint8_t backing[8] = {0};
    VlRingBuf rb;
    vl_ringbuf_init(&rb, backing, 8);
    check_eq("rb empty size", 0, vl_ringbuf_size(&rb));
    check_eq("rb empty poll", (uint32_t)-1, (uint32_t)vl_ringbuf_poll(&rb));
    check("rb offer 1", vl_ringbuf_offer(&rb, 0x11));
    check("rb offer 2", vl_ringbuf_offer(&rb, 0x22));
    check_eq("rb size 2", 2, vl_ringbuf_size(&rb));
    check_eq("rb poll 1", 0x11, (uint32_t)vl_ringbuf_poll(&rb));
    check_eq("rb poll 2", 0x22, (uint32_t)vl_ringbuf_poll(&rb));
    check_eq("rb empty again", 0, vl_ringbuf_size(&rb));
}

static void test_m68k_alu_movem_trap_pc(void) {
    TestBus68k tb; VlBus68k bus; tb_init(&tb, &bus, "alu");
    tb_write32(&tb, 0, 0x4000);
    tb_write32(&tb, 4, 0x1000);
    static const uint16_t prog[] = {
        0x70FF, 0x5280, 0x7205, 0xD380,
        0x740A, 0x9441, 0xC0FC, 0x0007,
        0xC4FC, 0x0006, 0x84FC, 0x0005,
        0x4842, 0x363C, 0xFFF6, 0x48C3,
        0x87FC, 0x0003, 0xE389, 0xE289,
        0x4E71
    };
    tb_words(&tb, 0x1000, prog, (int)(sizeof(prog) / 2));
    VlM68000 cpu; vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 16; i++) vl_m68k_step(&cpu);
    check_eq("ALU D0", 0, vl_m68k_get_d(&cpu, 0));
    check_eq("ALU D1", 6, vl_m68k_get_d(&cpu, 1));
    check_eq("ALU D2", 0x00040004u, vl_m68k_get_d(&cpu, 2));
    check_eq("ALU D3", 0xFFFFFFFDu, vl_m68k_get_d(&cpu, 3));

    /* MOVEM + LINK/UNLK + USP + TRAP #0 + RTE */
    tb_init(&tb, &bus, "trap");
    tb_write32(&tb, 0, 0x4000);
    tb_write32(&tb, 4, 0x1000);
    tb_write32(&tb, 32 * 4, 0x2000);
    static const uint16_t p2[] = {
        0x7011, 0x7222, 0x7433, 0x48E7, 0xE000,
        0x7000, 0x7200, 0x7400, 0x4CDF, 0x0007,
        0x4E56, 0xFFF8, 0x4E5E, 0x207C, 0x0000, 0x3000,
        0x4E60, 0x46FC, 0x0000, 0x4E40, 0x7677
    };
    static const uint16_t h2[] = { 0x7844, 0x4E73 };
    tb_words(&tb, 0x1000, p2, (int)(sizeof(p2) / 2));
    tb_words(&tb, 0x2000, h2, 2);
    vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 17; i++) vl_m68k_step(&cpu);
    check_eq("MOVEM D0", 0x11, vl_m68k_get_d(&cpu, 0));
    check_eq("MOVEM D1", 0x22, vl_m68k_get_d(&cpu, 1));
    check_eq("MOVEM D2", 0x33, vl_m68k_get_d(&cpu, 2));
    check_eq("TRAP D4", 0x44, vl_m68k_get_d(&cpu, 4));
    check_eq("RTE D3", 0x77, vl_m68k_get_d(&cpu, 3));
    check_eq("USP A7", 0x3000, vl_m68k_get_a(&cpu, 7));
    check("User mode S=0", (vl_m68k_get_sr(&cpu) & 0x2000u) == 0);

    /* DBRA + BSET + ABCD */
    tb_init(&tb, &bus, "bcd");
    tb_write32(&tb, 0, 0x4000);
    tb_write32(&tb, 4, 0x1000);
    static const uint16_t p3[] = {
        0x7000, 0x7204, 0xD041, 0x51C9, 0xFFFC,
        0x08C0, 0x0008, 0x7429, 0x7615, 0x44FC, 0x0004, 0xC702
    };
    tb_words(&tb, 0x1000, p3, (int)(sizeof(p3) / 2));
    vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 20; i++) vl_m68k_step(&cpu);
    check_eq("DBRA+BSET D0", 266, vl_m68k_get_d(&cpu, 0));
    check_eq("ABCD D3", 0x44, vl_m68k_get_d(&cpu, 3) & 0xFFu);

    /* Byte stack alignment + BTST #bit, #imm + JMP (d8, PC, Xn) */
    tb_init(&tb, &bus, "pcrel");
    tb_write32(&tb, 0, 0x4000);
    tb_write32(&tb, 4, 0x1000);
    static const uint16_t p4[] = {
        0x1F3C, 0x00AB, 0x101F, 0x083C, 0x0002, 0x0008,
        0x57C1, 0x7404, 0x4EFB, 0x2002, 0x7611, 0x7622, 0x7633
    };
    tb_words(&tb, 0x1000, p4, (int)(sizeof(p4) / 2));
    vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 7; i++) vl_m68k_step(&cpu);
    check_eq("Byte stack A7", 0x4000, vl_m68k_get_a(&cpu, 7));
    check_eq("Byte stack D0", 0xAB, vl_m68k_get_d(&cpu, 0) & 0xFFu);
    check_eq("BTST #imm SEQ D1", 0xFF, vl_m68k_get_d(&cpu, 1) & 0xFFu);
    check_eq("JMP (d8,PC,Xn) D3", 0x33, vl_m68k_get_d(&cpu, 3));
}

static void test_tmp68301(void) {
    TestBus68k tb; VlBus68k bus; tb_init(&tb, &bus, "master");
    tb_write32(&tb, 0, 0x4000);
    tb_write32(&tb, 4, 0x1000);
    tb_write32(&tb, 65 * 4, 0x2100);
    tb_write32(&tb, 66 * 4, 0x2200);
    tb_write32(&tb, 68 * 4, 0x2300);
    tb_write32(&tb, 73 * 4, 0x2400);
    static const uint16_t main_p[] = { 0x46FC, 0x2000, 0x60FE };
    static const uint16_t i1[] = { 0x5280, 0x4E73 };
    static const uint16_t i2[] = { 0x5281, 0x4E73 };
    static const uint16_t i3[] = { 0x5282, 0x4E73 };
    static const uint16_t i4[] = { 0x1639, 0x00FF, 0xFD89, 0x4E73 };
    tb_words(&tb, 0x1000, main_p, 3);
    tb_words(&tb, 0x2100, i1, 2);
    tb_words(&tb, 0x2200, i2, 2);
    tb_words(&tb, 0x2300, i3, 2);
    tb_words(&tb, 0x2400, i4, 4);

    VlTmp68301 *m = &tb.mcu;
    vl_tmp68301_write8(m, 0xFFFC9B, 0x40);
    vl_tmp68301_write8(m, 0xFFFC83, 0x25);
    vl_tmp68301_write8(m, 0xFFFC85, 0x25);
    vl_tmp68301_write8(m, 0xFFFC87, 0x06);
    vl_tmp68301_write8(m, 0xFFFC8F, 0x05);
    vl_tmp68301_write16(m, 0xFFFC94, 0x00A0);
    vl_tmp68301_write8(m, 0xFFFD83, 0x05);
    vl_tmp68301_write16(m, 0xFFFE04, 10);
    vl_tmp68301_write16(m, 0xFFFE00, 0x10D5);
    vl_tmp68301_set_uart_tx_cb(m, 0, &tb, tb_uart_tx);
    vl_tmp68301_write8(m, 0xFFFD89, 0x90);
    check_eq("SIO0 TX", 0x90, tb.tx_count == 1 ? tb.tx_buf[0] : 0);

    VlM68000 cpu; vl_m68k_init(&cpu, bus);
    vl_m68k_step(&cpu);

    vl_tmp68301_pulse_ext_irq(m, 1);
    vl_m68k_set_irq_level(&cpu, vl_tmp68301_get_irq_level(m));
    vl_m68k_step(&cpu); vl_m68k_step(&cpu); vl_m68k_step(&cpu);
    check_eq("INT1 Vec65", 1, vl_m68k_get_d(&cpu, 0));

    vl_tmp68301_pulse_ext_irq(m, 2);
    vl_m68k_set_irq_level(&cpu, vl_tmp68301_get_irq_level(m));
    vl_m68k_step(&cpu); vl_m68k_step(&cpu); vl_m68k_step(&cpu);
    check_eq("INT2 Vec66", 1, vl_m68k_get_d(&cpu, 1));

    vl_tmp68301_step_cycles(m, 200);
    vl_m68k_set_irq_level(&cpu, vl_tmp68301_get_irq_level(m));
    vl_m68k_step(&cpu); vl_m68k_step(&cpu); vl_m68k_step(&cpu);
    check_eq("Timer0 Vec68", 1, vl_m68k_get_d(&cpu, 2));

    vl_tmp68301_receive_uart_byte(m, 0, 0xFE);
    vl_m68k_set_irq_level(&cpu, vl_tmp68301_get_irq_level(m));
    vl_m68k_step(&cpu); vl_m68k_step(&cpu); vl_m68k_step(&cpu);
    check_eq("SIO0 RX Vec73", 0xFE, vl_m68k_get_d(&cpu, 3) & 0xFFu);
    check_eq("SIO0 cleared", 0, (uint32_t)vl_tmp68301_get_irq_level(m));

    /* Slave setup + PIO */
    VlTmp68301 s; vl_tmp68301_init(&s, "slave1");
    vl_tmp68301_write8(&s, 0xFFFC9B, 0x80);
    vl_tmp68301_write8(&s, 0xFFFC8B, 0x06);
    vl_tmp68301_write8(&s, 0xFFFC8F, 0x05);
    vl_tmp68301_write16(&s, 0xFFFC94, 0x06B7);
    vl_tmp68301_write8(&s, 0xFFFDA3, 0x15);
    vl_tmp68301_write16(&s, 0xFFFE04, 5);
    vl_tmp68301_write16(&s, 0xFFFE00, 0x1895);
    vl_tmp68301_step_cycles(&s, 400);
    check_eq("Slave T0 IPL", 5, (uint32_t)vl_tmp68301_get_irq_level(&s));
    check_eq("Slave T0 Vec132", 132, (uint32_t)vl_tmp68301_ack_irq(&s, 5));
    vl_tmp68301_receive_uart_byte(&s, 2, 0xE0);
    check_eq("Slave SIO2 Vec145", 145, (uint32_t)vl_tmp68301_ack_irq(&s, 6));
    check_eq("Slave SIO2 data", 0xE0, vl_tmp68301_read8(&s, 0xFFFDA9));

    vl_tmp68301_write16(&s, 0xFFFD00, 0x0013);
    vl_tmp68301_set_pio_callbacks(&s, NULL, tb_pio_in, NULL);
    vl_tmp68301_write8(&s, 0xFFFD0B, 0x13);
    check_eq("PIO out", 0x0013, vl_tmp68301_get_pio_out(&s));
    check_eq("PIO mixed read16", 0xA533, vl_tmp68301_read16(&s, 0xFFFD0A));
}

static void test_m68k_and_tmp68301_regressions(void) {
    /* 1. Timer MR=2 compares with MAX2, MR=1 compares with MAX1, P=6 divides by 64 */
    VlTmp68301 t;
    vl_tmp68301_init(&t, "tmr");
    vl_tmp68301_write8(&t, 0xFFFC91, 0x05);  /* ICR8 (timer 1) = IPL 5 */
    vl_tmp68301_write16(&t, 0xFFFC94, 0x0000);
    vl_tmp68301_write16(&t, 0xFFFE24, 10);   /* MAX1 */
    vl_tmp68301_write16(&t, 0xFFFE28, 100);  /* MAX2 */
    vl_tmp68301_write16(&t, 0xFFFE20, 0x10E5); /* /16, MR=2 (MAX2) */
    vl_tmp68301_step_cycles(&t, 16 * 99);
    check_eq("MR=2 ignores MAX1", 0, (uint32_t)vl_tmp68301_get_irq_level(&t));
    vl_tmp68301_step_cycles(&t, 16);
    check_eq("MR=2 matches MAX2", 5, (uint32_t)vl_tmp68301_get_irq_level(&t));

    vl_tmp68301_reset(&t);
    vl_tmp68301_write16(&t, 0xFFFE04, 10);
    vl_tmp68301_write16(&t, 0xFFFE00, 0x1895); /* P=6 -> /64 */
    vl_tmp68301_step_cycles(&t, 64 * 9);
    check_eq("P=6 counts at /64", 9, vl_tmp68301_read16(&t, 0xFFFE0C));

    /* 2. UART TX pacing (baud=0x40 -> 5120 cycles per char) */
    TestBus68k utb; VlBus68k ubus; tb_init(&utb, &ubus, "uart");
    vl_tmp68301_set_uart_tx_cb(&utb.mcu, 0, &utb, tb_uart_tx);
    vl_tmp68301_write8(&utb.mcu, 0xFFFD85, 0x40);
    vl_tmp68301_write8(&utb.mcu, 0xFFFD89, 0xAA);
    check_eq("TX not sent before baud time", 0, (uint32_t)utb.tx_count);
    check_eq("TXE=0 while shifting", 0, vl_tmp68301_read8(&utb.mcu, 0xFFFD87) & 0x04u);
    vl_tmp68301_step_cycles(&utb.mcu, 5119);
    check_eq("TX still shifting at 5119", 0, (uint32_t)utb.tx_count);
    vl_tmp68301_step_cycles(&utb.mcu, 1);
    check_eq("TX sent at 5120", 1, (uint32_t)utb.tx_count);
    check_eq("TX byte 0xAA", 0xAA, utb.tx_buf[0]);
    check_eq("TXE=1 after empty", 0x04, vl_tmp68301_read8(&utb.mcu, 0xFFFD87) & 0x04u);

    /* 3. ABCD non-decimal digits: 0x0F + 0x0F = 0x24 */
    TestBus68k tb; VlBus68k bus; tb_init(&tb, &bus, "bcd2");
    tb_write32(&tb, 0, 0x4000); tb_write32(&tb, 4, 0x1000);
    static const uint16_t bcd_p[] = { 0x023C, 0x0000, 0x103C, 0x000F, 0x123C, 0x000F, 0xC101 };
    tb_words(&tb, 0x1000, bcd_p, (int)(sizeof(bcd_p) / 2));
    VlM68000 cpu; vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 4; i++) vl_m68k_step(&cpu);
    check_eq("ABCD 0F+0F", 0x24, vl_m68k_get_d(&cpu, 0) & 0xFFu);

    /* 4. MOVEM.L (A0)+, D0/A0 keeps incremented A0 */
    tb_init(&tb, &bus, "movem");
    tb_write32(&tb, 0, 0x4000); tb_write32(&tb, 4, 0x1000);
    static const uint16_t mm_p[] = { 0x207C, 0x0000, 0x2000, 0x4CD8, 0x0101 };
    static const uint16_t mm_d[] = { 0x1111, 0x2222, 0x3333, 0x4444 };
    tb_words(&tb, 0x1000, mm_p, (int)(sizeof(mm_p) / 2));
    tb_words(&tb, 0x2000, mm_d, 4);
    vl_m68k_init(&cpu, bus);
    vl_m68k_step(&cpu); vl_m68k_step(&cpu);
    check_eq("MOVEM (A0)+ D0", 0x11112222u, vl_m68k_get_d(&cpu, 0));
    check_eq("MOVEM (A0)+ A0 keeps inc", 0x2008u, vl_m68k_get_a(&cpu, 0));

    /* 5. Extended predecrement same register: ADDX.B -(A0), -(A0) & SBCD -(A0), -(A0) */
    tb_init(&tb, &bus, "predec");
    tb_write32(&tb, 0, 0x4000); tb_write32(&tb, 4, 0x1000);
    static const uint16_t pd_p[] = { 0x207C, 0x0000, 0x2004, 0x023C, 0x0000, 0xD108, 0x8108 };
    static const uint16_t pd_d[] = { 0x3012, 0x0305 };
    tb_words(&tb, 0x1000, pd_p, (int)(sizeof(pd_p) / 2));
    tb_words(&tb, 0x2000, pd_d, 2);
    vl_m68k_init(&cpu, bus);
    for (int i = 0; i < 3; i++) vl_m68k_step(&cpu);
    check_eq("ADDX -(A0),-(A0)", 0x08, tb_read8(&tb, 0x2002));
    vl_m68k_step(&cpu);
    check_eq("SBCD -(A0),-(A0)", 0x18, tb_read8(&tb, 0x2000));

    /* 6. Level 7 NMI is edge-triggered (held level 7 is not retaken) */
    tb_init(&tb, &bus, "nmi");
    tb_write32(&tb, 0, 0x4000); tb_write32(&tb, 4, 0x1000);
    tb_write32(&tb, 31 * 4, 0x2100);
    static const uint16_t nmi_m[] = { 0x4E71, 0x4E71 };
    static const uint16_t nmi_h[] = { 0x4E71, 0x4E71 };
    tb_words(&tb, 0x1000, nmi_m, 2);
    tb_words(&tb, 0x2100, nmi_h, 2);
    vl_m68k_init(&cpu, bus);
    vl_m68k_set_irq_level(&cpu, 7);
    vl_m68k_step(&cpu);
    check_eq("Level 7 autovector", 0x2100, vl_m68k_get_pc(&cpu));
    vl_m68k_step(&cpu);
    check_eq("Held level 7 not retaken", 0x2102, vl_m68k_get_pc(&cpu));
}

static void test_h83002(void) {
    VlH8Bus bus;
    memset(&bus, 0, sizeof(bus));
    static const uint8_t rom[256] = {
        /* Reset vector -> 0x000010 */
        0x00, 0x00, 0x00, 0x10,
        0,0,0,0, 0,0,0,0, 0,0,0,0,
        /* 0x10: MOV.B #0x12, R0L; ADD.B #0x34, R0L; MOV.W #0x1234, R1; MOV.W R1, @0x200001 (odd addr -> aligned 0x200000!) */
        0xF8, 0x12,
        0x88, 0x34,
        0x79, 0x01, 0x12, 0x34,
        0x6B, 0xA1, 0x00, 0x20, 0x00, 0x01,
        0x6B, 0x22, 0x00, 0x20, 0x00, 0x01,
        0x40, 0xFE /* BRA . */
    };
    VlH83002 cpu;
    check("H8 init", vl_h8_init(&cpu, rom, (uint32_t)sizeof(rom), bus));
    for (int i = 0; i < 6; i++) vl_h8_step(&cpu);
    check_eq("H8 R0L (0x12+0x34)", 0x46, cpu.er[0] & 0xFFu);
    check_eq("H8 R1", 0x1234, cpu.er[1] & 0xFFFFu);
    check_eq("H8 odd word align R2", 0x1234, cpu.er[2] & 0xFFFFu);
    check_eq("H8 mem[0x200000]", 0x12, cpu.mem[0x200000]);
    check_eq("H8 mem[0x200001]", 0x34, cpu.mem[0x200001]);

    vl_h8_free(&cpu);
}

int main(void) {
    test_ringbuf();
    test_m68k_alu_movem_trap_pc();
    test_tmp68301();
    test_m68k_and_tmp68301_regressions();
    test_h83002();
    printf("test_cpu: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
