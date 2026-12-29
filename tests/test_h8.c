#include "vl_h83002.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
        g_fail++; \
    } else { \
        g_pass++; \
    } \
} while (0)

static void emit16(uint8_t *rom, uint32_t *pc, uint16_t w) {
    rom[(*pc)++] = (uint8_t)(w >> 8);
    rom[(*pc)++] = (uint8_t)(w & 0xFFu);
}

static void emit32(uint8_t *rom, uint32_t *pc, uint32_t v) {
    rom[(*pc)++] = (uint8_t)(v >> 24);
    rom[(*pc)++] = (uint8_t)((v >> 16) & 0xFFu);
    rom[(*pc)++] = (uint8_t)((v >> 8) & 0xFFu);
    rom[(*pc)++] = (uint8_t)(v & 0xFFu);
}

static void set_vec(uint8_t *rom, int vec, uint32_t addr) {
    uint32_t off = (uint32_t)(vec * 4);
    rom[off + 0] = (uint8_t)(addr >> 24);
    rom[off + 1] = (uint8_t)(addr >> 16);
    rom[off + 2] = (uint8_t)(addr >> 8);
    rom[off + 3] = (uint8_t)(addr);
}

static void test_reset_and_rom_protect(void) {
    uint8_t rom[256];
    memset(rom, 0, sizeof(rom));
    set_vec(rom, 0, 0x000100u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    CHECK(cpu.pc == 0x000100u, "reset vector PC");
    CHECK(cpu.cc == 0x80u, "reset CCR == 0x80");
    CHECK(cpu.mem[0xFFFFB4u] == 0x84u && cpu.mem[0xFFFFBCu] == 0x84u, "SCI SSR reset");
    CHECK(cpu.mem[VL_H8_SYSCR] == 11u, "SYSCR reset");
    CHECK(cpu.mem[0xFFFF60u] == 0xE0u, "TSTR reset");
    CHECK(vl_h8_read(&cpu, 0xFFFF6Au, 2) == 0xFFFFu, "ITU0 GRA reset");
    CHECK(vl_h8_read(&cpu, 0xFFFF6Cu, 2) == 0xFFFFu, "ITU0 GRB reset");

    /* ROM write must be dropped */
    uint32_t before = vl_h8_read(&cpu, 0x10u, 2);
    vl_h8_write(&cpu, 0x10u, 2, 0xBEEFu);
    CHECK(vl_h8_read(&cpu, 0x10u, 2) == before, "ROM write dropped");
    vl_h8_free(&cpu);
}

static void test_word_long_alignment(void) {
    /* Word and long accesses ignore the lowest address bit */
    uint8_t rom[256];
    memset(rom, 0, sizeof(rom));
    set_vec(rom, 0, 0x000100u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");

    vl_h8_write(&cpu, 0x200001u, 2, 0x1234u);
    CHECK(cpu.mem[0x200000u] == 0x12u && cpu.mem[0x200001u] == 0x34u, "word write ignores bit 0");
    CHECK(vl_h8_read(&cpu, 0x200001u, 2) == 0x1234u, "word read ignores bit 0");

    vl_h8_write(&cpu, 0x200005u, 4, 0xCAFEBABEu);
    CHECK(vl_h8_read(&cpu, 0x200004u, 4) == 0xCAFEBABEu, "long write ignores bit 0");
    CHECK(vl_h8_read(&cpu, 0x200005u, 4) == 0xCAFEBABEu, "long read ignores bit 0");

    vl_h8_free(&cpu);
}

static void test_alu_and_mul_div(void) {
    uint8_t rom[1024];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);

    /* MOV.B #0x12, R0H */
    emit16(rom, &pc, 0xF012u);
    /* ADD.B #0x34, R0H => 0x46 */
    emit16(rom, &pc, 0x8034u);
    /* MOV.W #0x1234, R1 */
    emit16(rom, &pc, 0x7901u); emit16(rom, &pc, 0x1234u);
    /* ADD.W #0x0010, R1 => 0x1244 */
    emit16(rom, &pc, 0x7911u); emit16(rom, &pc, 0x0010u);
    /* MOV.L #0x10002000, ER2 */
    emit16(rom, &pc, 0x7A02u); emit32(rom, &pc, 0x10002000u);
    /* SUB.L #0x00000001, ER2 => 0x10001FFF */
    emit16(rom, &pc, 0x7A32u); emit32(rom, &pc, 0x00000001u);
    /* MULXU.W R1, ER3 (ER3 low word = 7 -> 7 * 0x1244 = 0x7FDC) */
    emit16(rom, &pc, 0x7903u); emit16(rom, &pc, 0x0007u);
    emit16(rom, &pc, 0x5213u);
    /* DIVXU.B R0H, R4 (R4 = 0x0065, R0H = 0x46 -> q=1, r=0x1F -> 0x1F01) */
    emit16(rom, &pc, 0x7904u); emit16(rom, &pc, 0x0065u);
    emit16(rom, &pc, 0x5104u);
    /* NOP */
    emit16(rom, &pc, 0x0000u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    for (int i = 0; i < 10; i++) vl_h8_step(&cpu);

    CHECK(!cpu.fault, "no fault in ALU test");
    CHECK(((cpu.er[0] >> 8) & 0xFFu) == 0x46u, "ADD.B result 0x46");
    CHECK((cpu.er[1] & 0xFFFFu) == 0x1244u, "ADD.W result 0x1244");
    CHECK(cpu.er[2] == 0x10001FFFu, "SUB.L result 0x10001FFF");
    CHECK(cpu.er[3] == 0x00007FDCu, "MULXU.W result 0x7FDC");
    CHECK((cpu.er[4] & 0xFFFFu) == 0x1F01u, "DIVXU.B result rem=0x1F q=0x01");
    vl_h8_free(&cpu);
}

static void test_branches_and_calls(void) {
    uint8_t rom[1024];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);

    /* MOV.L #0x201000, ER7 (SP) */
    emit16(rom, &pc, 0x7A07u); emit32(rom, &pc, 0x00201000u);
    /* MOV.B #5, R0L */
    emit16(rom, &pc, 0xF805u);
    /* CMP.B #5, R0L */
    emit16(rom, &pc, 0xA805u);
    /* BEQ +2 (skip next MOV.B #99, R0H) */
    emit16(rom, &pc, 0x4702u);
    emit16(rom, &pc, 0xF063u); /* skipped */
    /* BSR +4 (call subroutine at current_pc+2+4) */
    emit16(rom, &pc, 0x5504u);
    /* MOV.B #0x22, R1H (after return) */
    emit16(rom, &pc, 0xF122u);
    /* BRA -2 (halt loop) */
    emit16(rom, &pc, 0x40FEu);
    /* Sub: MOV.B #0x11, R1L; RTS */
    emit16(rom, &pc, 0xF911u);
    emit16(rom, &pc, 0x5470u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    for (int i = 0; i < 10; i++) vl_h8_step(&cpu);

    CHECK(!cpu.fault, "no fault in branch/call test");
    CHECK(((cpu.er[0] >> 8) & 0xFFu) == 0x00u, "BEQ skipped instruction");
    CHECK((cpu.er[1] & 0xFFu) == 0x11u, "BSR executed subroutine");
    CHECK(((cpu.er[1] >> 8) & 0xFFu) == 0x22u, "RTS returned to caller");
    CHECK(cpu.er[7] == 0x00201000u, "SP restored after RTS");
    vl_h8_free(&cpu);
}

static void test_shifts_and_bitops(void) {
    uint8_t rom[1024];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);

    /* MOV.B #0x81, R0H */
    emit16(rom, &pc, 0xF081u);
    /* SHLR.B R0H => 0x40, C=1 */
    emit16(rom, &pc, 0x1100u);
    /* ROTL.B R0H => 0x80, C=0 */
    emit16(rom, &pc, 0x1280u);
    /* BSET #3, R0L => 0x08 */
    emit16(rom, &pc, 0x7038u);
    /* BTST #3, R0L => Z=0 */
    emit16(rom, &pc, 0x7338u);
    /* BCLR #3, R0L => 0x00 */
    emit16(rom, &pc, 0x7238u);
    /* BTST #3, R0L => Z=1 */
    emit16(rom, &pc, 0x7338u);
    /* EXT.S / EXTS.W R0 (R0L=0xFE -> R0=0xFFFE) */
    emit16(rom, &pc, 0xF8FEu);
    emit16(rom, &pc, 0x17D0u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    for (int i = 0; i < 9; i++) vl_h8_step(&cpu);

    CHECK(!cpu.fault, "no fault in shifts/bitops test");
    CHECK((cpu.cc & 4u) == 0, "EXTS.W clears Z");
    CHECK((cpu.cc & 8u) != 0, "EXTS.W sets N");
    CHECK((cpu.er[0] & 0xFFFFu) == 0xFFFEu, "EXTS.W sign-extended 0xFE -> 0xFFFE");
    vl_h8_free(&cpu);
}

static void test_itu_timer_and_interrupt(void) {
    uint8_t rom[1024];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);
    set_vec(rom, VL_H8_IRQ_IMIA0, 0x000200u);

    /* Main: NOP loop */
    emit16(rom, &pc, 0x0000u);
    emit16(rom, &pc, 0x40FEu);

    /* ISR at 0x200: MOV.B #0x77, R2L; RTE */
    pc = 0x200u;
    emit16(rom, &pc, 0xFA77u);
    emit16(rom, &pc, 0x5670u);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    cpu.er[7] = 0x00201000u;
    cpu.cc = 0x00u; /* enable interrupts */

    /* Configure ITU0: clear on GRA match (CCLR0=1 -> 0x20), prescaler /1 (0x00), GRA=3, IMIEA=1, TSTR bit 0 = 1 */
    vl_h8_write(&cpu, 0xFFFF64u, 1, 0x20u); /* TCR0 */
    vl_h8_write(&cpu, 0xFFFF66u, 1, 0x01u); /* TIER0: IMIEA */
    vl_h8_write(&cpu, 0xFFFF6Au, 2, 0x0003u); /* GRA0 */
    vl_h8_write(&cpu, 0xFFFF68u, 2, 0x0000u); /* TCNT0 */
    vl_h8_write(&cpu, 0xFFFF60u, 1, 0xE1u); /* TSTR: start ch0 */

    for (int i = 0; i < 6; i++) vl_h8_step(&cpu);

    CHECK(cpu.irq_count[VL_H8_IRQ_IMIA0] >= 1, "ITU0 IMIA0 interrupt fired");
    CHECK((cpu.er[2] & 0xFFu) == 0x77u, "IMIA0 ISR ran");

    /* Verify TSR0 clear-on-read-then-write-0 semantics */
    uint32_t tsr = vl_h8_read(&cpu, 0xFFFF67u, 1);
    CHECK((tsr & 1u) != 0, "TSR0 IMFA bit set");
    vl_h8_write(&cpu, 0xFFFF67u, 1, 0xFEu);
    CHECK((cpu.mem[0xFFFF67u] & 1u) == 0, "TSR0 IMFA cleared after read+write0");

    vl_h8_free(&cpu);
}

static void test_sci_tx_rx(void) {
    uint8_t rom[512];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);
    emit16(rom, &pc, 0x0000u);
    emit16(rom, &pc, 0x40FEu);

    VlH83002 cpu;
    VlH8Bus bus = {0};
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");

    /* Configure SCI1: SMR=0 (8N1, CKS=0), BRR=0 (fast), SCR=0x30 (TE|RE) */
    vl_h8_write(&cpu, 0xFFFFB8u, 1, 0x00u);
    vl_h8_write(&cpu, 0xFFFFB9u, 1, 0x00u);
    vl_h8_write(&cpu, 0xFFFFBAu, 1, 0x30u);

    /* Push a byte into RX ring buffer and step until RDRF is set */
    CHECK(vl_h8_sci_write_byte(&cpu, 1, 0x90u), "sci_write_byte ok");
    for (int i = 0; i < 4; i++) vl_h8_step(&cpu);
    CHECK((cpu.mem[0xFFFFBCu] & 0x40u) != 0, "SCI1 RDRF set");
    CHECK(cpu.mem[0xFFFFBDu] == 0x90u, "SCI1 RDR received 0x90");

    /* Transmit a byte: read SSR (marks TDRE seen), write TDR, clear TDRE */
    (void)vl_h8_read(&cpu, 0xFFFFBCu, 1);
    vl_h8_write(&cpu, 0xFFFFBBu, 1, 0xA5u);
    vl_h8_write(&cpu, 0xFFFFBCu, 1, (uint32_t)(cpu.mem[0xFFFFBCu] & ~0x80u));
    vl_h8_step(&cpu);

    uint8_t out = 0;
    CHECK(vl_h8_sci_read(&cpu, 1, &out, 1) == 1 && out == 0xA5u, "SCI1 TX ring got 0xA5");

    /* Wait for frame duration to complete -> TEND should go back to 1 */
    for (int i = 0; i < 300; i++) vl_h8_step(&cpu);
    CHECK((cpu.mem[0xFFFFBCu] & 0x04u) != 0, "SCI1 TEND set after idle");

    vl_h8_free(&cpu);
}

static uint32_t mock_read_ext(void *ctx, uint32_t addr, int width, uint32_t val) {
    (void)ctx;
    if (width == 2 && addr == 0x400000u) return 0xABCDu;
    return val;
}

static bool mock_read_override(void *ctx, uint32_t addr, int width, uint32_t *out) {
    (void)ctx; (void)width;
    if (addr == 0xFFFFE8u) { *out = 0x80u; return true; }
    return false;
}

static void mock_write_ext(void *ctx, uint32_t addr, int width, uint32_t val) {
    uint32_t *last = (uint32_t *)ctx;
    if (width == 2 && addr == 0x400002u) *last = val;
}

static void test_bus_callbacks_and_ccr_delay(void) {
    uint8_t rom[1024];
    memset(rom, 0, sizeof(rom));
    uint32_t pc = 0x100u;
    set_vec(rom, 0, pc);
    set_vec(rom, VL_H8_IRQ_IRQ0, 0x000200u);

    /* ANDC #0x7F, CCR (clears I bit, MUST delay IRQ by 1 instruction) */
    emit16(rom, &pc, 0x067Fu);
    /* MOV.B #0x55, R3L (must execute BEFORE IRQ is taken) */
    emit16(rom, &pc, 0xFB55u);
    emit16(rom, &pc, 0x40FEu);

    pc = 0x200u;
    emit16(rom, &pc, 0xFC99u); /* MOV.B #0x99, R4L */
    emit16(rom, &pc, 0x5670u); /* RTE */

    uint32_t last_dsp_write = 0;
    VlH8Bus bus = {0};
    bus.ctx = &last_dsp_write;
    bus.read_external = mock_read_ext;
    bus.write_external = mock_write_ext;
    bus.read_override = mock_read_override;

    VlH83002 cpu;
    CHECK(vl_h8_init(&cpu, rom, sizeof(rom), bus), "init ok");
    cpu.er[7] = 0x00201000u;

    CHECK(vl_h8_read(&cpu, 0x400000u, 2) == 0xABCDu, "read_external hook");
    CHECK(vl_h8_read(&cpu, 0xFFFFE8u, 1) == 0x80u, "read_override hook");
    vl_h8_write(&cpu, 0x400002u, 2, 0x1357u);
    CHECK(last_dsp_write == 0x1357u, "write_external hook");

    /* Queue IRQ0 while I=1 */
    vl_h8_queue_irq(&cpu, VL_H8_IRQ_IRQ0);
    vl_h8_step(&cpu); /* ANDC #0x7F, CCR */
    CHECK(cpu.irq_count[VL_H8_IRQ_IRQ0] == 0, "IRQ not taken before ANDC");
    vl_h8_step(&cpu); /* MOV.B #0x55, R3L (ccr_written delays IRQ) */
    CHECK((cpu.er[3] & 0xFFu) == 0x55u, "instruction after ANDC executed before IRQ");
    CHECK(cpu.irq_count[VL_H8_IRQ_IRQ0] == 0, "IRQ delayed by 1 instruction after ANDC");
    vl_h8_step(&cpu); /* NOW IRQ0 fires and executes MOV.B #0x99, R4L */
    CHECK(cpu.irq_count[VL_H8_IRQ_IRQ0] == 1, "IRQ0 fired on following step");
    CHECK((cpu.er[4] & 0xFFu) == 0x99u, "IRQ0 handler executed");

    vl_h8_free(&cpu);
}

int main(void) {
    test_reset_and_rom_protect();
    test_word_long_alignment();
    test_alu_and_mul_div();
    test_branches_and_calls();
    test_shifts_and_bitops();
    test_itu_timer_and_interrupt();
    test_sci_tx_rx();
    test_bus_callbacks_and_ccr_delay();

    printf("test_h8: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
