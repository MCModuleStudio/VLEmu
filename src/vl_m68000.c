#include "vl_m68000.h"

#include <string.h>

#define FLAG_C  0x0001u
#define FLAG_V  0x0002u
#define FLAG_Z  0x0004u
#define FLAG_N  0x0008u
#define FLAG_X  0x0010u
#define SR_S    0x2000u
#define SR_T    0x8000u
#define SR_MASK 0xA71Fu

#define SIZE_B 1
#define SIZE_W 2
#define SIZE_L 4

static inline uint8_t m_read8(VlM68000 *cpu, uint32_t addr) {
    return cpu->bus.read8(cpu->bus.ctx, addr & 0x00FFFFFFu);
}

static inline uint16_t m_read16(VlM68000 *cpu, uint32_t addr) {
    return cpu->bus.read16(cpu->bus.ctx, addr & 0x00FFFFFFu);
}

static inline uint32_t m_read32(VlM68000 *cpu, uint32_t addr) {
    return cpu->bus.read32(cpu->bus.ctx, addr & 0x00FFFFFFu);
}

static inline void m_write8(VlM68000 *cpu, uint32_t addr, uint8_t val) {
    cpu->bus.write8(cpu->bus.ctx, addr & 0x00FFFFFFu, val);
}

static inline void m_write16(VlM68000 *cpu, uint32_t addr, uint16_t val) {
    cpu->bus.write16(cpu->bus.ctx, addr & 0x00FFFFFFu, val);
}

static inline void m_write32(VlM68000 *cpu, uint32_t addr, uint32_t val) {
    cpu->bus.write32(cpu->bus.ctx, addr & 0x00FFFFFFu, val);
}

static inline uint16_t fetch16(VlM68000 *cpu) {
    uint16_t v = m_read16(cpu, cpu->pc);
    cpu->pc = (cpu->pc + 2u) & 0x00FFFFFFu;
    return v;
}

static inline uint32_t fetch32(VlM68000 *cpu) {
    uint32_t v = m_read32(cpu, cpu->pc);
    cpu->pc = (cpu->pc + 4u) & 0x00FFFFFFu;
    return v;
}

static inline void push16(VlM68000 *cpu, uint16_t val) {
    cpu->a[7] -= 2u;
    m_write16(cpu, cpu->a[7], val);
}

static inline void push32(VlM68000 *cpu, uint32_t val) {
    cpu->a[7] -= 4u;
    m_write32(cpu, cpu->a[7], val);
}

static inline uint16_t pop16(VlM68000 *cpu) {
    uint16_t v = m_read16(cpu, cpu->a[7]);
    cpu->a[7] += 2u;
    return v;
}

static inline uint32_t pop32(VlM68000 *cpu) {
    uint32_t v = m_read32(cpu, cpu->a[7]);
    cpu->a[7] += 4u;
    return v;
}

static void set_sr(VlM68000 *cpu, uint16_t new_sr) {
    uint16_t masked = (uint16_t)(new_sr & SR_MASK);
    bool old_s = (cpu->sr & SR_S) != 0;
    bool new_s = (masked & SR_S) != 0;
    if (old_s != new_s) {
        if (old_s) {
            cpu->ssp = cpu->a[7];
            cpu->a[7] = cpu->usp;
        } else {
            cpu->usp = cpu->a[7];
            cpu->a[7] = cpu->ssp;
        }
    }
    cpu->sr = masked;
}

void vl_m68k_init(VlM68000 *cpu, VlBus68k bus) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->bus = bus;
    vl_m68k_reset(cpu);
}

void vl_m68k_reset(VlM68000 *cpu) {
    cpu->cycle_overshoot = 0;
    memset(cpu->d, 0, sizeof(cpu->d));
    memset(cpu->a, 0, sizeof(cpu->a));
    cpu->usp = 0;
    cpu->sr = 0x2700u;
    cpu->ssp = m_read32(cpu, 0);
    cpu->a[7] = cpu->ssp;
    cpu->pc = m_read32(cpu, 4) & 0x00FFFFFFu;
    cpu->halted = false;
    cpu->stopped = false;
    cpu->irq_level = 0;
    cpu->nmi_pending = false;
}

void vl_m68k_set_halted(VlM68000 *cpu, bool halted) { cpu->halted = halted; }
bool vl_m68k_is_halted(const VlM68000 *cpu) { return cpu->halted; }

void vl_m68k_set_irq_level(VlM68000 *cpu, int level) {
    int clamped = level < 0 ? 0 : (level > 7 ? 7 : level);
    if (clamped == 7 && cpu->irq_level < 7) {
        cpu->nmi_pending = true;
    }
    cpu->irq_level = clamped;
}

uint32_t vl_m68k_get_pc(const VlM68000 *cpu) { return cpu->pc; }
uint16_t vl_m68k_get_sr(const VlM68000 *cpu) { return cpu->sr; }
uint32_t vl_m68k_get_d(const VlM68000 *cpu, int n) { return cpu->d[n & 7]; }
uint32_t vl_m68k_get_a(const VlM68000 *cpu, int n) { return cpu->a[n & 7]; }
uint64_t vl_m68k_get_cycles(const VlM68000 *cpu) { return cpu->total_cycles; }

void vl_m68k_run_cycles(VlM68000 *cpu, int cycles) {
    int remaining = cycles - cpu->cycle_overshoot;
    while (remaining > 0) {
        remaining -= vl_m68k_step(cpu);
    }
    cpu->cycle_overshoot = -remaining;
}

static int take_exception(VlM68000 *cpu, int vector) {
    uint16_t old_sr = cpu->sr;
    set_sr(cpu, (uint16_t)((cpu->sr | SR_S) & ~SR_T));
    push32(cpu, cpu->pc);
    push16(cpu, old_sr);
    cpu->pc = m_read32(cpu, (uint32_t)vector * 4u) & 0x00FFFFFFu;
    cpu->stopped = false;
    return 34;
}

static int service_interrupt(VlM68000 *cpu, int level) {
    uint16_t old_sr = cpu->sr;
    int vec = cpu->bus.irq_ack ? cpu->bus.irq_ack(cpu->bus.ctx, level) : -1;
    if (vec < 0) vec = 24 + level;
    set_sr(cpu, (uint16_t)(((cpu->sr | SR_S) & ~(SR_T | 0x0700u)) | ((uint16_t)(level & 7) << 8)));
    push32(cpu, cpu->pc);
    push16(cpu, old_sr);
    cpu->pc = m_read32(cpu, (uint32_t)(vec & 0xFF) * 4u) & 0x00FFFFFFu;
    cpu->stopped = false;
    return 44;
}

static inline uint32_t mask_size(uint32_t val, int size) {
    if (size == SIZE_B) return val & 0xFFu;
    if (size == SIZE_W) return val & 0xFFFFu;
    return val;
}

static inline int32_t sign_extend(uint32_t val, int size) {
    if (size == SIZE_B) return (int8_t)(val & 0xFFu);
    if (size == SIZE_W) return (int16_t)(val & 0xFFFFu);
    return (int32_t)val;
}

static inline uint32_t sign_bit(int size) {
    if (size == SIZE_B) return 0x80u;
    if (size == SIZE_W) return 0x8000u;
    return 0x80000000u;
}

static inline int decode_size(int bits) {
    switch (bits & 3) {
        case 0: return SIZE_B;
        case 1: return SIZE_W;
        case 2: return SIZE_L;
        default: return 0;
    }
}

static inline uint32_t step_bytes(int reg, int size) {
    return (size == SIZE_B && reg == 7) ? 2u : (uint32_t)size;
}

static inline uint32_t eval_brief_index(VlM68000 *cpu, uint32_t base_addr) {
    uint16_t ext = fetch16(cpu);
    int32_t disp = (int8_t)(ext & 0xFFu);
    int xn_reg = (ext >> 12) & 7;
    int32_t xn = (ext & 0x8000u) ? (int32_t)cpu->a[xn_reg] : (int32_t)cpu->d[xn_reg];
    if ((ext & 0x0800u) == 0) {
        xn = (int16_t)(xn & 0xFFFF);
    }
    return base_addr + (uint32_t)disp + (uint32_t)xn;
}

static uint32_t calc_ea_addr(VlM68000 *cpu, int mode, int reg, int size) {
    switch (mode) {
        case 2: return cpu->a[reg];
        case 3: {
            uint32_t addr = cpu->a[reg];
            cpu->a[reg] += step_bytes(reg, size);
            return addr;
        }
        case 4:
            cpu->a[reg] -= step_bytes(reg, size);
            return cpu->a[reg];
        case 5: {
            int32_t disp = (int16_t)fetch16(cpu);
            return cpu->a[reg] + (uint32_t)disp;
        }
        case 6: return eval_brief_index(cpu, cpu->a[reg]);
        case 7:
            switch (reg) {
                case 0: return (uint32_t)(int32_t)(int16_t)fetch16(cpu);
                case 1: return fetch32(cpu);
                case 2: {
                    uint32_t base = cpu->pc;
                    int32_t disp = (int16_t)fetch16(cpu);
                    return base + (uint32_t)disp;
                }
                case 3: {
                    uint32_t base = cpu->pc;
                    return eval_brief_index(cpu, base);
                }
                default: return 0;
            }
        default: return 0;
    }
}

static inline uint32_t read_mem(VlM68000 *cpu, uint32_t addr, int size) {
    if (size == SIZE_B) return m_read8(cpu, addr);
    if (size == SIZE_W) return m_read16(cpu, addr);
    return m_read32(cpu, addr);
}

static inline void write_mem(VlM68000 *cpu, uint32_t addr, int size, uint32_t val) {
    if (size == SIZE_B) m_write8(cpu, addr, (uint8_t)val);
    else if (size == SIZE_W) m_write16(cpu, addr, (uint16_t)val);
    else m_write32(cpu, addr, val);
}

static inline void write_d(VlM68000 *cpu, int reg, int size, uint32_t val) {
    if (size == SIZE_B) cpu->d[reg] = (cpu->d[reg] & 0xFFFFFF00u) | (val & 0xFFu);
    else if (size == SIZE_W) cpu->d[reg] = (cpu->d[reg] & 0xFFFF0000u) | (val & 0xFFFFu);
    else cpu->d[reg] = val;
}

static uint32_t read_ea(VlM68000 *cpu, int mode, int reg, int size) {
    if (mode == 0) return mask_size(cpu->d[reg], size);
    if (mode == 1) return mask_size(cpu->a[reg], size);
    if (mode == 7 && reg == 4) {
        if (size == SIZE_B) return fetch16(cpu) & 0xFFu;
        if (size == SIZE_W) return fetch16(cpu);
        return fetch32(cpu);
    }
    return read_mem(cpu, calc_ea_addr(cpu, mode, reg, size), size);
}

static void write_ea(VlM68000 *cpu, int mode, int reg, int size, uint32_t val) {
    if (mode == 0) write_d(cpu, reg, size, val);
    else if (mode == 1) cpu->a[reg] = (size == SIZE_W) ? (uint32_t)(int32_t)(int16_t)val : val;
    else write_mem(cpu, calc_ea_addr(cpu, mode, reg, size), size, val);
}

static inline void set_logic_flags(VlM68000 *cpu, uint32_t res, int size) {
    uint32_t m = mask_size(res, size);
    uint32_t sb = sign_bit(size);
    uint16_t f = (uint16_t)(cpu->sr & ~0x0Fu);
    if (m == 0) f |= FLAG_Z;
    if ((m & sb) != 0) f |= FLAG_N;
    cpu->sr = f;
}

static uint32_t do_add(VlM68000 *cpu, uint32_t src, uint32_t dst, int size, bool set_x) {
    uint32_t sm = mask_size(src, size);
    uint32_t dm = mask_size(dst, size);
    uint32_t sb = sign_bit(size);
    uint32_t res;
    bool carry, overflow;
    if (size == SIZE_L) {
        uint64_t sum = (uint64_t)sm + (uint64_t)dm;
        res = (uint32_t)sum;
        carry = (sum >> 32) != 0;
    } else {
        uint32_t sum = sm + dm;
        res = mask_size(sum, size);
        carry = (sum & (sb << 1)) != 0;
    }
    overflow = ((~(sm ^ dm) & (sm ^ res)) & sb) != 0;
    uint16_t f = (uint16_t)(cpu->sr & (set_x ? ~0x1Fu : ~0x0Fu));
    if (res == 0) f |= FLAG_Z;
    if ((res & sb) != 0) f |= FLAG_N;
    if (overflow) f |= FLAG_V;
    if (carry) {
        f |= FLAG_C;
        if (set_x) f |= FLAG_X;
    }
    cpu->sr = f;
    return res;
}

static uint32_t do_sub(VlM68000 *cpu, uint32_t src, uint32_t dst, int size, bool set_x) {
    uint32_t sm = mask_size(src, size);
    uint32_t dm = mask_size(dst, size);
    uint32_t sb = sign_bit(size);
    uint32_t res;
    bool borrow, overflow;
    if (size == SIZE_L) {
        int64_t diff = (int64_t)(uint64_t)dm - (int64_t)(uint64_t)sm;
        res = (uint32_t)(uint64_t)diff;
        borrow = diff < 0;
    } else {
        int32_t diff = (int32_t)dm - (int32_t)sm;
        res = mask_size((uint32_t)diff, size);
        borrow = diff < 0;
    }
    overflow = (((dm ^ sm) & (dm ^ res)) & sb) != 0;
    uint16_t f = (uint16_t)(cpu->sr & (set_x ? ~0x1Fu : ~0x0Fu));
    if (res == 0) f |= FLAG_Z;
    if ((res & sb) != 0) f |= FLAG_N;
    if (overflow) f |= FLAG_V;
    if (borrow) {
        f |= FLAG_C;
        if (set_x) f |= FLAG_X;
    }
    cpu->sr = f;
    return res;
}

static uint32_t do_addx(VlM68000 *cpu, uint32_t src, uint32_t dst, int size) {
    uint32_t x = (cpu->sr & FLAG_X) ? 1u : 0u;
    uint32_t sm = mask_size(src, size);
    uint32_t dm = mask_size(dst, size);
    uint32_t sb = sign_bit(size);
    uint32_t res;
    bool carry, overflow;
    if (size == SIZE_L) {
        uint64_t sum = (uint64_t)sm + (uint64_t)dm + x;
        res = (uint32_t)sum;
        carry = (sum >> 32) != 0;
    } else {
        uint32_t sum = sm + dm + x;
        res = mask_size(sum, size);
        carry = (sum & (sb << 1)) != 0;
    }
    overflow = ((~(sm ^ dm) & (sm ^ res)) & sb) != 0;
    uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_X | FLAG_N | FLAG_V | FLAG_C));
    if (res != 0) f &= (uint16_t)~FLAG_Z;
    if ((res & sb) != 0) f |= FLAG_N;
    if (overflow) f |= FLAG_V;
    if (carry) f |= (FLAG_C | FLAG_X);
    cpu->sr = f;
    return res;
}

static uint32_t do_subx(VlM68000 *cpu, uint32_t src, uint32_t dst, int size) {
    uint32_t x = (cpu->sr & FLAG_X) ? 1u : 0u;
    uint32_t sm = mask_size(src, size);
    uint32_t dm = mask_size(dst, size);
    uint32_t sb = sign_bit(size);
    uint32_t res;
    bool borrow, overflow;
    if (size == SIZE_L) {
        int64_t diff = (int64_t)(uint64_t)dm - (int64_t)(uint64_t)sm - (int64_t)x;
        res = (uint32_t)(uint64_t)diff;
        borrow = diff < 0;
    } else {
        int32_t diff = (int32_t)dm - (int32_t)sm - (int32_t)x;
        res = mask_size((uint32_t)diff, size);
        borrow = diff < 0;
    }
    overflow = (((dm ^ sm) & (dm ^ res)) & sb) != 0;
    uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_X | FLAG_N | FLAG_V | FLAG_C));
    if (res != 0) f &= (uint16_t)~FLAG_Z;
    if ((res & sb) != 0) f |= FLAG_N;
    if (overflow) f |= FLAG_V;
    if (borrow) f |= (FLAG_C | FLAG_X);
    cpu->sr = f;
    return res;
}

static uint32_t do_sbcd(VlM68000 *cpu, uint32_t src, uint32_t dst) {
    /* Binary subtraction first, then decimal correction (matches real 68000 & non-decimal digits). */
    int x = (cpu->sr & FLAG_X) ? 1 : 0;
    int binary = (int)(dst & 0xFFu) - (int)(src & 0xFFu) - x;
    int res = binary;
    int half = (int)(dst & 0x0Fu) - (int)(src & 0x0Fu) - x;
    if (half < 0) res -= 0x06;
    if (binary < 0) res -= 0x60;
    int out = res & 0xFF;
    uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_X | FLAG_C | FLAG_V | FLAG_N));
    if (out != 0) f &= (uint16_t)~FLAG_Z;
    if (out & 0x80) f |= FLAG_N;
    if ((binary & ~res & 0x80) != 0) f |= FLAG_V;
    if ((binary < 0) || (res < -0xFF)) f |= (FLAG_C | FLAG_X);
    cpu->sr = f;
    return (uint32_t)out;
}

static uint32_t do_abcd(VlM68000 *cpu, uint32_t src, uint32_t dst) {
    /* Binary addition first, then decimal correction (matches real 68000 & non-decimal digits). */
    int x = (cpu->sr & FLAG_X) ? 1 : 0;
    int binary = (int)(dst & 0xFFu) + (int)(src & 0xFFu) + x;
    int res = binary;
    int lo = (int)(dst & 0x0Fu) + (int)(src & 0x0Fu) + x;
    if (lo > 9) res += 0x06;
    if (res > 0x99) res += 0x60;
    int out = res & 0xFF;
    uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_X | FLAG_C | FLAG_V | FLAG_N));
    if (out != 0) f &= (uint16_t)~FLAG_Z;
    if (out & 0x80) f |= FLAG_N;
    if ((~binary & res & 0x80) != 0) f |= FLAG_V;
    if (res > 0xFF) f |= (FLAG_C | FLAG_X);
    cpu->sr = f;
    return (uint32_t)out;
}

static inline bool test_cc(const VlM68000 *cpu, int cc) {
    bool c = (cpu->sr & FLAG_C) != 0;
    bool v = (cpu->sr & FLAG_V) != 0;
    bool z = (cpu->sr & FLAG_Z) != 0;
    bool n = (cpu->sr & FLAG_N) != 0;
    switch (cc & 0xF) {
        case 0x0: return true;
        case 0x1: return false;
        case 0x2: return !c && !z;
        case 0x3: return c || z;
        case 0x4: return !c;
        case 0x5: return c;
        case 0x6: return !z;
        case 0x7: return z;
        case 0x8: return !v;
        case 0x9: return v;
        case 0xA: return !n;
        case 0xB: return n;
        case 0xC: return n == v;
        case 0xD: return n != v;
        case 0xE: return !z && (n == v);
        case 0xF: return z || (n != v);
        default: return false;
    }
}

static uint32_t apply_imm_alu(VlM68000 *cpu, int sub, uint32_t imm, uint32_t dst, int size) {
    switch (sub) {
        case 0: { uint32_t r = dst | imm; set_logic_flags(cpu, r, size); return r; }
        case 1: { uint32_t r = dst & imm; set_logic_flags(cpu, r, size); return r; }
        case 2: return do_sub(cpu, imm, dst, size, true);
        case 3: return do_add(cpu, imm, dst, size, true);
        case 5: { uint32_t r = dst ^ imm; set_logic_flags(cpu, r, size); return r; }
        case 6: (void)do_sub(cpu, imm, dst, size, false); return dst;
        default: return dst;
    }
}

static int exec_bit_op(VlM68000 *cpu, uint16_t op, int bit_num) {
    int type = (op >> 6) & 3;
    int mode = (op >> 3) & 7;
    int reg = op & 7;
    if (mode == 0) {
        uint32_t bit = 1u << (bit_num & 31);
        uint32_t val = cpu->d[reg];
        if ((val & bit) == 0) cpu->sr |= FLAG_Z; else cpu->sr &= (uint16_t)~FLAG_Z;
        if (type == 1) cpu->d[reg] = val ^ bit;
        else if (type == 2) cpu->d[reg] = val & ~bit;
        else if (type == 3) cpu->d[reg] = val | bit;
        return 8;
    } else if (type == 0 && mode == 7 && reg == 4) {
        uint8_t bit = (uint8_t)(1u << (bit_num & 7));
        uint8_t val = (uint8_t)(fetch16(cpu) & 0xFFu);
        if ((val & bit) == 0) cpu->sr |= FLAG_Z; else cpu->sr &= (uint16_t)~FLAG_Z;
        return 10;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, reg, SIZE_B);
        uint8_t bit = (uint8_t)(1u << (bit_num & 7));
        uint8_t val = m_read8(cpu, addr);
        if ((val & bit) == 0) cpu->sr |= FLAG_Z; else cpu->sr &= (uint16_t)~FLAG_Z;
        if (type == 1) m_write8(cpu, addr, (uint8_t)(val ^ bit));
        else if (type == 2) m_write8(cpu, addr, (uint8_t)(val & ~bit));
        else if (type == 3) m_write8(cpu, addr, (uint8_t)(val | bit));
        return 12;
    }
}

static int exec_group0(VlM68000 *cpu, uint16_t op) {
    if ((op & 0x0138u) == 0x0108u) {
        int dn = (op >> 9) & 7;
        int an = op & 7;
        int opmode = (op >> 6) & 7;
        uint32_t addr = cpu->a[an] + (uint32_t)(int32_t)(int16_t)fetch16(cpu);
        switch (opmode) {
            case 4:
                write_d(cpu, dn, SIZE_W, ((uint32_t)m_read8(cpu, addr) << 8) | m_read8(cpu, addr + 2u));
                return 16;
            case 5:
                cpu->d[dn] = ((uint32_t)m_read8(cpu, addr) << 24) | ((uint32_t)m_read8(cpu, addr + 2u) << 16)
                           | ((uint32_t)m_read8(cpu, addr + 4u) << 8) | m_read8(cpu, addr + 6u);
                return 24;
            case 6:
                m_write8(cpu, addr, (uint8_t)(cpu->d[dn] >> 8));
                m_write8(cpu, addr + 2u, (uint8_t)cpu->d[dn]);
                return 16;
            case 7:
                m_write8(cpu, addr, (uint8_t)(cpu->d[dn] >> 24));
                m_write8(cpu, addr + 2u, (uint8_t)(cpu->d[dn] >> 16));
                m_write8(cpu, addr + 4u, (uint8_t)(cpu->d[dn] >> 8));
                m_write8(cpu, addr + 6u, (uint8_t)cpu->d[dn]);
                return 24;
            default:
                return take_exception(cpu, 4);
        }
    }

    if ((op & 0x0100u) != 0) {
        return exec_bit_op(cpu, op, (int)cpu->d[(op >> 9) & 7]);
    }
    if ((op & 0x0F00u) == 0x0800u) {
        return exec_bit_op(cpu, op, (int)(fetch16(cpu) & 0xFFu));
    }

    int sub = (op >> 9) & 7;
    int size_bits = (op >> 6) & 3;
    int mode = (op >> 3) & 7;
    int reg = op & 7;

    if (mode == 7 && reg == 4) {
        if (size_bits == 0) {
            uint16_t imm = (uint16_t)(fetch16(cpu) & 0x1Fu);
            if (sub == 0) cpu->sr = (uint16_t)((cpu->sr & 0xFFE0u) | ((cpu->sr | imm) & 0x1Fu));
            else if (sub == 1) cpu->sr = (uint16_t)((cpu->sr & 0xFFE0u) | ((cpu->sr & imm) & 0x1Fu));
            else if (sub == 5) cpu->sr = (uint16_t)((cpu->sr & 0xFFE0u) | ((cpu->sr ^ imm) & 0x1Fu));
            else return take_exception(cpu, 4);
            return 20;
        } else if (size_bits == 1) {
            if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8);
            uint16_t imm = fetch16(cpu);
            if (sub == 0) set_sr(cpu, (uint16_t)(cpu->sr | imm));
            else if (sub == 1) set_sr(cpu, (uint16_t)(cpu->sr & imm));
            else if (sub == 5) set_sr(cpu, (uint16_t)(cpu->sr ^ imm));
            else return take_exception(cpu, 4);
            return 20;
        }
        return take_exception(cpu, 4);
    }

    int size = decode_size(size_bits);
    if (size == 0) return take_exception(cpu, 4);
    uint32_t imm = (size == SIZE_L) ? fetch32(cpu) : mask_size(fetch16(cpu), size);

    if (mode == 0) {
        uint32_t dst = mask_size(cpu->d[reg], size);
        uint32_t res = apply_imm_alu(cpu, sub, imm, dst, size);
        if (sub != 6) write_d(cpu, reg, size, res);
        return (size == SIZE_L) ? 16 : 8;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
        uint32_t dst = read_mem(cpu, addr, size);
        uint32_t res = apply_imm_alu(cpu, sub, imm, dst, size);
        if (sub != 6) write_mem(cpu, addr, size, res);
        return (size == SIZE_L) ? 20 : 12;
    }
}

static int exec_move(VlM68000 *cpu, uint16_t op, int size) {
    int src_mode = (op >> 3) & 7;
    int src_reg = op & 7;
    int dst_mode = (op >> 6) & 7;
    int dst_reg = (op >> 9) & 7;

    uint32_t val = read_ea(cpu, src_mode, src_reg, size);
    if (dst_mode == 1) {
        cpu->a[dst_reg] = (size == SIZE_W) ? (uint32_t)(int32_t)(int16_t)val : val;
        return (size == SIZE_L) ? 8 : 4;
    }
    write_ea(cpu, dst_mode, dst_reg, size, val);
    set_logic_flags(cpu, val, size);
    return (size == SIZE_L) ? 12 : 8;
}

static int exec_movem(VlM68000 *cpu, uint16_t op) {
    bool mem_to_reg = (op & 0x0400u) != 0;
    int size = (op & 0x0040u) ? SIZE_L : SIZE_W;
    int mode = (op >> 3) & 7;
    int reg = op & 7;
    uint16_t mask = fetch16(cpu);
    int count = 0;

    if (!mem_to_reg) {
        if (mode == 4) {
            uint32_t addr = cpu->a[reg];
            for (int bit = 0; bit < 16; bit++) {
                if (mask & (1u << bit)) {
                    addr -= (uint32_t)size;
                    uint32_t val = (bit < 8) ? cpu->a[7 - bit] : cpu->d[15 - bit];
                    write_mem(cpu, addr, size, val);
                    count++;
                }
            }
            cpu->a[reg] = addr;
        } else {
            uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
            for (int bit = 0; bit < 16; bit++) {
                if (mask & (1u << bit)) {
                    uint32_t val = (bit < 8) ? cpu->d[bit] : cpu->a[bit - 8];
                    write_mem(cpu, addr, size, val);
                    addr += (uint32_t)size;
                    count++;
                }
            }
        }
    } else {
        uint32_t addr = (mode == 3) ? cpu->a[reg] : calc_ea_addr(cpu, mode, reg, size);
        for (int bit = 0; bit < 16; bit++) {
            if (mask & (1u << bit)) {
                uint32_t val = read_mem(cpu, addr, size);
                if (size == SIZE_W) val = (uint32_t)(int32_t)(int16_t)val;
                if (bit < 8) cpu->d[bit] = val;
                else cpu->a[bit - 8] = val;
                addr += (uint32_t)size;
                count++;
            }
        }
        /* Postincrement keeps the incremented address even when the base register was loaded. */
        if (mode == 3) {
            cpu->a[reg] = addr;
        }
    }
    return 12 + count * (size == SIZE_L ? 8 : 4);
}

static int exec_group4(VlM68000 *cpu, uint16_t op) {
    int mode = (op >> 3) & 7;
    int reg = op & 7;

    if ((op & 0x01C0u) == 0x01C0u) {
        cpu->a[(op >> 9) & 7] = calc_ea_addr(cpu, mode, reg, SIZE_L);
        return 8;
    }
    if ((op & 0x01C0u) == 0x0180u) {
        int dn = (op >> 9) & 7;
        int16_t bound = (int16_t)read_ea(cpu, mode, reg, SIZE_W);
        int16_t val = (int16_t)(cpu->d[dn] & 0xFFFFu);
        if (val < 0) { cpu->sr |= FLAG_N; return take_exception(cpu, 6); }
        if (val > bound) { cpu->sr &= (uint16_t)~FLAG_N; return take_exception(cpu, 6); }
        return 10;
    }

    if ((op & 0xFF00u) == 0x4E00u) {
        if ((op & 0xFFF0u) == 0x4E40u) return take_exception(cpu, 32 + (op & 0xF));
        if ((op & 0xFFF8u) == 0x4E50u) {
            int an = op & 7;
            int32_t disp = (int16_t)fetch16(cpu);
            push32(cpu, cpu->a[an]);
            cpu->a[an] = cpu->a[7];
            cpu->a[7] += (uint32_t)disp;
            return 16;
        }
        if ((op & 0xFFF8u) == 0x4E58u) {
            int an = op & 7;
            cpu->a[7] = cpu->a[an];
            cpu->a[an] = pop32(cpu);
            return 12;
        }
        if ((op & 0xFFF0u) == 0x4E60u) {
            if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8);
            int an = op & 7;
            if ((op & 0x0008u) == 0) cpu->usp = cpu->a[an];
            else cpu->a[an] = cpu->usp;
            return 4;
        }
        switch (op) {
            case 0x4E70: if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8); return 132;
            case 0x4E71: return 4;
            case 0x4E72: {
                if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8);
                set_sr(cpu, fetch16(cpu));
                cpu->stopped = true;
                return 4;
            }
            case 0x4E73: {
                if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8);
                uint16_t new_sr = pop16(cpu);
                uint32_t new_pc = pop32(cpu);
                set_sr(cpu, new_sr);
                cpu->pc = new_pc & 0x00FFFFFFu;
                return 20;
            }
            case 0x4E75: cpu->pc = pop32(cpu) & 0x00FFFFFFu; return 16;
            case 0x4E76: if (cpu->sr & FLAG_V) return take_exception(cpu, 7); return 4;
            case 0x4E77: {
                uint16_t ccr = (uint16_t)(pop16(cpu) & 0x1Fu);
                cpu->pc = pop32(cpu) & 0x00FFFFFFu;
                cpu->sr = (uint16_t)((cpu->sr & 0xFFE0u) | ccr);
                return 20;
            }
            default: break;
        }
        if ((op & 0xFFC0u) == 0x4E80u) {
            uint32_t target = calc_ea_addr(cpu, mode, reg, SIZE_L);
            push32(cpu, cpu->pc);
            cpu->pc = target & 0x00FFFFFFu;
            return 16;
        }
        if ((op & 0xFFC0u) == 0x4EC0u) {
            cpu->pc = calc_ea_addr(cpu, mode, reg, SIZE_L) & 0x00FFFFFFu;
            return 8;
        }
    }

    if ((op & 0xFB80u) == 0x4880u && mode >= 2) return exec_movem(cpu, op);

    if ((op & 0xFFB8u) == 0x4880u) {
        int size = (op & 0x0040u) ? SIZE_L : SIZE_W;
        uint32_t val = (size == SIZE_W) ? (uint32_t)(int32_t)(int8_t)(cpu->d[reg] & 0xFFu)
                                        : (uint32_t)(int32_t)(int16_t)(cpu->d[reg] & 0xFFFFu);
        write_d(cpu, reg, size, val);
        set_logic_flags(cpu, val, size);
        return 4;
    }
    if ((op & 0xFFF8u) == 0x4840u) {
        uint32_t v = cpu->d[reg];
        uint32_t res = ((v & 0xFFFFu) << 16) | ((v >> 16) & 0xFFFFu);
        cpu->d[reg] = res;
        set_logic_flags(cpu, res, SIZE_L);
        return 4;
    }
    if ((op & 0xFFC0u) == 0x4840u) {
        push32(cpu, calc_ea_addr(cpu, mode, reg, SIZE_L));
        return 12;
    }
    if ((op & 0xFFC0u) == 0x4800u) {
        if (mode == 0) {
            uint32_t r = do_sbcd(cpu, cpu->d[reg] & 0xFFu, 0);
            write_d(cpu, reg, SIZE_B, r);
        } else {
            uint32_t addr = calc_ea_addr(cpu, mode, reg, SIZE_B);
            m_write8(cpu, addr, (uint8_t)do_sbcd(cpu, m_read8(cpu, addr), 0));
        }
        return 8;
    }
    if (op == 0x4AFCu) return take_exception(cpu, 4);

    if ((op & 0xFFC0u) == 0x4AC0u) {
        if (mode == 0) {
            uint32_t v = cpu->d[reg] & 0xFFu;
            set_logic_flags(cpu, v, SIZE_B);
            write_d(cpu, reg, SIZE_B, v | 0x80u);
            return 4;
        } else {
            uint32_t addr = calc_ea_addr(cpu, mode, reg, SIZE_B);
            uint8_t v = m_read8(cpu, addr);
            set_logic_flags(cpu, v, SIZE_B);
            m_write8(cpu, addr, (uint8_t)(v | 0x80u));
            return 14;
        }
    }
    if ((op & 0xFF00u) == 0x4A00u) {
        int size = decode_size((op >> 6) & 3);
        if (size == 0) return take_exception(cpu, 4);
        set_logic_flags(cpu, read_ea(cpu, mode, reg, size), size);
        return 4;
    }
    if ((op & 0xFFC0u) == 0x40C0u) { write_ea(cpu, mode, reg, SIZE_W, cpu->sr); return 6; }
    if ((op & 0xFFC0u) == 0x44C0u) {
        uint16_t val = (uint16_t)read_ea(cpu, mode, reg, SIZE_W);
        cpu->sr = (uint16_t)((cpu->sr & 0xFFE0u) | (val & 0x1Fu));
        return 12;
    }
    if ((op & 0xFFC0u) == 0x46C0u) {
        if ((cpu->sr & SR_S) == 0) return take_exception(cpu, 8);
        set_sr(cpu, (uint16_t)read_ea(cpu, mode, reg, SIZE_W));
        return 12;
    }

    int sub = (op >> 8) & 0xF;
    int size = decode_size((op >> 6) & 3);
    if (size == 0) return take_exception(cpu, 4);
    switch (sub) {
        case 0x0:
            if (mode == 0) write_d(cpu, reg, size, do_subx(cpu, cpu->d[reg], 0, size));
            else {
                uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
                write_mem(cpu, addr, size, do_subx(cpu, read_mem(cpu, addr, size), 0, size));
            }
            return 8;
        case 0x2:
            write_ea(cpu, mode, reg, size, 0);
            cpu->sr = (uint16_t)((cpu->sr & ~0x0Fu) | FLAG_Z);
            return 8;
        case 0x4:
            if (mode == 0) write_d(cpu, reg, size, do_sub(cpu, cpu->d[reg], 0, size, true));
            else {
                uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
                write_mem(cpu, addr, size, do_sub(cpu, read_mem(cpu, addr, size), 0, size, true));
            }
            return 8;
        case 0x6:
            if (mode == 0) {
                uint32_t r = ~cpu->d[reg];
                write_d(cpu, reg, size, r);
                set_logic_flags(cpu, r, size);
            } else {
                uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
                uint32_t r = ~read_mem(cpu, addr, size);
                write_mem(cpu, addr, size, r);
                set_logic_flags(cpu, r, size);
            }
            return 8;
        default:
            return take_exception(cpu, 4);
    }
}

static int exec_group5(VlM68000 *cpu, uint16_t op) {
    int mode = (op >> 3) & 7;
    int reg = op & 7;

    if ((op & 0x00C0u) == 0x00C0u) {
        int cc = (op >> 8) & 0xF;
        if (mode == 1) {
            uint32_t base = cpu->pc;
            int32_t disp = (int16_t)fetch16(cpu);
            if (!test_cc(cpu, cc)) {
                uint32_t cnt = (cpu->d[reg] - 1u) & 0xFFFFu;
                write_d(cpu, reg, SIZE_W, cnt);
                if (cnt != 0xFFFFu) {
                    cpu->pc = (base + (uint32_t)disp) & 0x00FFFFFFu;
                    return 10;
                }
                return 14;
            }
            return 12;
        } else {
            bool cond = test_cc(cpu, cc);
            write_ea(cpu, mode, reg, SIZE_B, cond ? 0xFFu : 0x00u);
            return cond ? 6 : 4;
        }
    }

    uint32_t data = (uint32_t)((op >> 9) & 7);
    if (data == 0) data = 8;
    bool is_sub = (op & 0x0100u) != 0;
    int size = decode_size((op >> 6) & 3);
    if (mode == 1) {
        cpu->a[reg] = is_sub ? (cpu->a[reg] - data) : (cpu->a[reg] + data);
        return 8;
    }
    if (mode == 0) {
        uint32_t res = is_sub ? do_sub(cpu, data, cpu->d[reg], size, true)
                              : do_add(cpu, data, cpu->d[reg], size, true);
        write_d(cpu, reg, size, res);
        return (size == SIZE_L) ? 8 : 4;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
        uint32_t dst = read_mem(cpu, addr, size);
        uint32_t res = is_sub ? do_sub(cpu, data, dst, size, true)
                              : do_add(cpu, data, dst, size, true);
        write_mem(cpu, addr, size, res);
        return (size == SIZE_L) ? 16 : 12;
    }
}

static int exec_branch(VlM68000 *cpu, uint16_t op) {
    int cc = (op >> 8) & 0xF;
    uint32_t base = cpu->pc;
    int32_t disp = (int8_t)(op & 0xFFu);
    if (disp == 0) disp = (int16_t)fetch16(cpu);
    if (cc == 0) { cpu->pc = (base + (uint32_t)disp) & 0x00FFFFFFu; return 10; }
    if (cc == 1) { push32(cpu, cpu->pc); cpu->pc = (base + (uint32_t)disp) & 0x00FFFFFFu; return 18; }
    if (test_cc(cpu, cc)) { cpu->pc = (base + (uint32_t)disp) & 0x00FFFFFFu; return 10; }
    return 8;
}

static int exec_group8(VlM68000 *cpu, uint16_t op) {
    int dn = (op >> 9) & 7;
    int opmode = (op >> 6) & 7;
    int mode = (op >> 3) & 7;
    int reg = op & 7;

    if ((op & 0x01F0u) == 0x0100u) {
        if ((op & 0x0008u) == 0) {
            write_d(cpu, dn, SIZE_B, do_sbcd(cpu, cpu->d[reg] & 0xFFu, cpu->d[dn] & 0xFFu));
            return 6;
        } else {
            cpu->a[reg] -= step_bytes(reg, SIZE_B);
            uint8_t src = m_read8(cpu, cpu->a[reg]);
            cpu->a[dn] -= step_bytes(dn, SIZE_B);
            uint8_t dst = m_read8(cpu, cpu->a[dn]);
            m_write8(cpu, cpu->a[dn], (uint8_t)do_sbcd(cpu, src, dst));
            return 18;
        }
    }
    if (opmode == 3) {
        uint32_t divisor = read_ea(cpu, mode, reg, SIZE_W) & 0xFFFFu;
        if (divisor == 0) return take_exception(cpu, 5);
        uint32_t dividend = cpu->d[dn];
        uint32_t quot = dividend / divisor;
        uint32_t rem = dividend % divisor;
        if (quot > 0xFFFFu) { cpu->sr = (uint16_t)((cpu->sr & ~FLAG_C) | FLAG_V); return 140; }
        cpu->d[dn] = ((rem & 0xFFFFu) << 16) | (quot & 0xFFFFu);
        set_logic_flags(cpu, quot, SIZE_W);
        return 140;
    }
    if (opmode == 7) {
        int32_t divisor = (int16_t)read_ea(cpu, mode, reg, SIZE_W);
        if (divisor == 0) return take_exception(cpu, 5);
        int32_t dividend = (int32_t)cpu->d[dn];
        if (dividend == INT32_MIN && divisor == -1) {
            cpu->sr = (uint16_t)((cpu->sr & ~FLAG_C) | FLAG_V);
            return 158;
        }
        int32_t quot = dividend / divisor;
        int32_t rem = dividend % divisor;
        if (quot < -32768 || quot > 32767) {
            cpu->sr = (uint16_t)((cpu->sr & ~FLAG_C) | FLAG_V);
            return 158;
        }
        cpu->d[dn] = (((uint32_t)rem & 0xFFFFu) << 16) | ((uint32_t)quot & 0xFFFFu);
        set_logic_flags(cpu, (uint32_t)quot, SIZE_W);
        return 158;
    }
    int size = decode_size(opmode & 3);
    if ((opmode & 4) == 0) {
        uint32_t res = cpu->d[dn] | read_ea(cpu, mode, reg, size);
        write_d(cpu, dn, size, res);
        set_logic_flags(cpu, res, size);
        return 8;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, reg, size);
        uint32_t res = read_mem(cpu, addr, size) | cpu->d[dn];
        write_mem(cpu, addr, size, res);
        set_logic_flags(cpu, res, size);
        return 12;
    }
}

static int exec_sub(VlM68000 *cpu, uint16_t op) {
    int rx = (op >> 9) & 7;
    int opmode = (op >> 6) & 7;
    int mode = (op >> 3) & 7;
    int ry = op & 7;
    if (opmode == 3 || opmode == 7) {
        int size = (opmode == 3) ? SIZE_W : SIZE_L;
        cpu->a[rx] -= (uint32_t)sign_extend(read_ea(cpu, mode, ry, size), size);
        return 8;
    }
    if ((opmode & 4) != 0 && (mode == 0 || mode == 1)) {
        int size = decode_size(opmode & 3);
        if (mode == 0) {
            write_d(cpu, rx, size, do_subx(cpu, cpu->d[ry], cpu->d[rx], size));
            return (size == SIZE_L) ? 8 : 4;
        } else {
            cpu->a[ry] -= step_bytes(ry, size);
            uint32_t src = read_mem(cpu, cpu->a[ry], size);
            cpu->a[rx] -= step_bytes(rx, size);
            uint32_t dst = read_mem(cpu, cpu->a[rx], size);
            write_mem(cpu, cpu->a[rx], size, do_subx(cpu, src, dst, size));
            return (size == SIZE_L) ? 30 : 18;
        }
    }
    int size = decode_size(opmode & 3);
    if ((opmode & 4) == 0) {
        write_d(cpu, rx, size, do_sub(cpu, read_ea(cpu, mode, ry, size), cpu->d[rx], size, true));
        return (size == SIZE_L) ? 8 : 4;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, ry, size);
        write_mem(cpu, addr, size, do_sub(cpu, cpu->d[rx], read_mem(cpu, addr, size), size, true));
        return (size == SIZE_L) ? 16 : 12;
    }
}

static int exec_cmp_eor(VlM68000 *cpu, uint16_t op) {
    int rx = (op >> 9) & 7;
    int opmode = (op >> 6) & 7;
    int mode = (op >> 3) & 7;
    int ry = op & 7;
    if (opmode == 3 || opmode == 7) {
        int size = (opmode == 3) ? SIZE_W : SIZE_L;
        (void)do_sub(cpu, (uint32_t)sign_extend(read_ea(cpu, mode, ry, size), size), cpu->a[rx], SIZE_L, false);
        return 8;
    }
    int size = decode_size(opmode & 3);
    if ((opmode & 4) == 0) {
        (void)do_sub(cpu, read_ea(cpu, mode, ry, size), cpu->d[rx], size, false);
        return 6;
    } else if (mode == 1) {
        uint32_t sa = cpu->a[ry]; cpu->a[ry] += step_bytes(ry, size);
        uint32_t da = cpu->a[rx]; cpu->a[rx] += step_bytes(rx, size);
        (void)do_sub(cpu, read_mem(cpu, sa, size), read_mem(cpu, da, size), size, false);
        return (size == SIZE_L) ? 20 : 12;
    } else if (mode == 0) {
        uint32_t res = cpu->d[ry] ^ cpu->d[rx];
        write_d(cpu, ry, size, res);
        set_logic_flags(cpu, res, size);
        return (size == SIZE_L) ? 8 : 4;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, ry, size);
        uint32_t res = read_mem(cpu, addr, size) ^ cpu->d[rx];
        write_mem(cpu, addr, size, res);
        set_logic_flags(cpu, res, size);
        return (size == SIZE_L) ? 16 : 12;
    }
}

static int exec_group_c(VlM68000 *cpu, uint16_t op) {
    int rx = (op >> 9) & 7;
    int opmode = (op >> 6) & 7;
    int mode = (op >> 3) & 7;
    int ry = op & 7;

    if ((op & 0x01F0u) == 0x0100u) {
        if ((op & 0x0008u) == 0) {
            write_d(cpu, rx, SIZE_B, do_abcd(cpu, cpu->d[ry] & 0xFFu, cpu->d[rx] & 0xFFu));
            return 6;
        } else {
            cpu->a[ry] -= step_bytes(ry, SIZE_B);
            uint8_t src = m_read8(cpu, cpu->a[ry]);
            cpu->a[rx] -= step_bytes(rx, SIZE_B);
            uint8_t dst = m_read8(cpu, cpu->a[rx]);
            m_write8(cpu, cpu->a[rx], (uint8_t)do_abcd(cpu, src, dst));
            return 18;
        }
    }
    if ((op & 0x0130u) == 0x0100u) {
        int em = (op >> 3) & 0x1F;
        if (em == 0x08) { uint32_t t = cpu->d[rx]; cpu->d[rx] = cpu->d[ry]; cpu->d[ry] = t; return 6; }
        if (em == 0x09) { uint32_t t = cpu->a[rx]; cpu->a[rx] = cpu->a[ry]; cpu->a[ry] = t; return 6; }
        if (em == 0x11) { uint32_t t = cpu->d[rx]; cpu->d[rx] = cpu->a[ry]; cpu->a[ry] = t; return 6; }
    }
    if (opmode == 3) {
        uint32_t res = (read_ea(cpu, mode, ry, SIZE_W) & 0xFFFFu) * (cpu->d[rx] & 0xFFFFu);
        cpu->d[rx] = res;
        set_logic_flags(cpu, res, SIZE_L);
        return 70;
    }
    if (opmode == 7) {
        int32_t res = (int32_t)(int16_t)read_ea(cpu, mode, ry, SIZE_W) * (int32_t)(int16_t)(cpu->d[rx] & 0xFFFFu);
        cpu->d[rx] = (uint32_t)res;
        set_logic_flags(cpu, (uint32_t)res, SIZE_L);
        return 70;
    }
    int size = decode_size(opmode & 3);
    if ((opmode & 4) == 0) {
        uint32_t res = cpu->d[rx] & read_ea(cpu, mode, ry, size);
        write_d(cpu, rx, size, res);
        set_logic_flags(cpu, res, size);
        return 8;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, ry, size);
        uint32_t res = read_mem(cpu, addr, size) & cpu->d[rx];
        write_mem(cpu, addr, size, res);
        set_logic_flags(cpu, res, size);
        return 12;
    }
}

static int exec_add(VlM68000 *cpu, uint16_t op) {
    int rx = (op >> 9) & 7;
    int opmode = (op >> 6) & 7;
    int mode = (op >> 3) & 7;
    int ry = op & 7;
    if (opmode == 3 || opmode == 7) {
        int size = (opmode == 3) ? SIZE_W : SIZE_L;
        cpu->a[rx] += (uint32_t)sign_extend(read_ea(cpu, mode, ry, size), size);
        return 8;
    }
    if ((opmode & 4) != 0 && (mode == 0 || mode == 1)) {
        int size = decode_size(opmode & 3);
        if (mode == 0) {
            write_d(cpu, rx, size, do_addx(cpu, cpu->d[ry], cpu->d[rx], size));
            return (size == SIZE_L) ? 8 : 4;
        } else {
            cpu->a[ry] -= step_bytes(ry, size);
            uint32_t src = read_mem(cpu, cpu->a[ry], size);
            cpu->a[rx] -= step_bytes(rx, size);
            uint32_t dst = read_mem(cpu, cpu->a[rx], size);
            write_mem(cpu, cpu->a[rx], size, do_addx(cpu, src, dst, size));
            return (size == SIZE_L) ? 30 : 18;
        }
    }
    int size = decode_size(opmode & 3);
    if ((opmode & 4) == 0) {
        write_d(cpu, rx, size, do_add(cpu, read_ea(cpu, mode, ry, size), cpu->d[rx], size, true));
        return (size == SIZE_L) ? 8 : 4;
    } else {
        uint32_t addr = calc_ea_addr(cpu, mode, ry, size);
        write_mem(cpu, addr, size, do_add(cpu, cpu->d[rx], read_mem(cpu, addr, size), size, true));
        return (size == SIZE_L) ? 16 : 12;
    }
}

static uint32_t apply_shift_rotate(VlM68000 *cpu, int type, bool left, uint32_t val, int count, int size) {
    int bits = size * 8;
    uint32_t mask = (size == SIZE_L) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
    uint32_t msb = 1u << (bits - 1);
    uint32_t v = val & mask;

    if (count == 0) {
        uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C));
        if (v == 0) f |= FLAG_Z;
        if (v & msb) f |= FLAG_N;
        if (type == 2 && (cpu->sr & FLAG_X)) f |= FLAG_C;
        cpu->sr = f;
        return v;
    }

    bool c_out = false, v_out = false;
    uint32_t x_flag = (cpu->sr & FLAG_X) ? 1u : 0u;

    switch (type) {
        case 0:
            if (left) {
                uint32_t orig_sign = v & msb;
                for (int i = 0; i < count; i++) {
                    c_out = (v & msb) != 0;
                    v = (v << 1) & mask;
                    if ((v & msb) != orig_sign) v_out = true;
                }
            } else {
                uint32_t sign = v & msb;
                for (int i = 0; i < count; i++) {
                    c_out = (v & 1u) != 0;
                    v = ((v >> 1) | sign) & mask;
                }
            }
            break;
        case 1:
            if (left) {
                for (int i = 0; i < count; i++) { c_out = (v & msb) != 0; v = (v << 1) & mask; }
            } else {
                for (int i = 0; i < count; i++) { c_out = (v & 1u) != 0; v = (v >> 1) & mask; }
            }
            break;
        case 2:
            if (left) {
                for (int i = 0; i < count; i++) {
                    uint32_t nc = (v & msb) ? 1u : 0u;
                    v = ((v << 1) | x_flag) & mask;
                    x_flag = nc; c_out = nc != 0;
                }
            } else {
                for (int i = 0; i < count; i++) {
                    uint32_t nc = v & 1u;
                    v = ((v >> 1) | (x_flag ? msb : 0u)) & mask;
                    x_flag = nc; c_out = nc != 0;
                }
            }
            break;
        case 3:
            if (left) {
                for (int i = 0; i < count; i++) {
                    uint32_t b = (v & msb) ? 1u : 0u;
                    v = ((v << 1) | b) & mask;
                    c_out = b != 0;
                }
            } else {
                for (int i = 0; i < count; i++) {
                    uint32_t b = v & 1u;
                    v = ((v >> 1) | (b ? msb : 0u)) & mask;
                    c_out = b != 0;
                }
            }
            break;
        default: break;
    }

    uint16_t f = (uint16_t)(cpu->sr & ~(FLAG_N | FLAG_Z | FLAG_V | FLAG_C));
    if (type != 3) {
        f &= (uint16_t)~FLAG_X;
        if (c_out) f |= FLAG_X;
    }
    if (c_out) f |= FLAG_C;
    if (v_out) f |= FLAG_V;
    if (v == 0) f |= FLAG_Z;
    if (v & msb) f |= FLAG_N;
    cpu->sr = f;
    return v;
}

static int exec_shift(VlM68000 *cpu, uint16_t op) {
    int size_bits = (op >> 6) & 3;
    bool left = (op & 0x0100u) != 0;
    if (size_bits == 3) {
        int type = (op >> 9) & 3;
        uint32_t addr = calc_ea_addr(cpu, (op >> 3) & 7, op & 7, SIZE_W);
        uint32_t res = apply_shift_rotate(cpu, type, left, m_read16(cpu, addr), 1, SIZE_W);
        m_write16(cpu, addr, (uint16_t)res);
        return 12;
    }
    int size = decode_size(size_bits);
    int type = (op >> 3) & 3;
    int reg = op & 7;
    int count = (op & 0x0020u) ? (int)(cpu->d[(op >> 9) & 7] & 63u) : ((op >> 9) & 7);
    if ((op & 0x0020u) == 0 && count == 0) count = 8;
    uint32_t res = apply_shift_rotate(cpu, type, left, mask_size(cpu->d[reg], size), count, size);
    write_d(cpu, reg, size, res);
    return (size == SIZE_L ? 8 : 6) + 2 * count;
}

int vl_m68k_step(VlM68000 *cpu) {
    if (cpu->halted) {
        cpu->total_cycles += 4;
        return 4;
    }
    int ipm = (cpu->sr >> 8) & 7;
    /* Level 7 is edge triggered (nmi_pending); levels 1..6 are compared with the mask. */
    if (cpu->nmi_pending || (cpu->irq_level > ipm && cpu->irq_level < 7)) {
        int lvl = cpu->nmi_pending ? 7 : cpu->irq_level;
        cpu->nmi_pending = false;
        int cyc = service_interrupt(cpu, lvl);
        cpu->total_cycles += (uint64_t)cyc;
        return cyc;
    }
    if (cpu->stopped) {
        cpu->total_cycles += 4;
        return 4;
    }

    uint16_t op = fetch16(cpu);
    int cyc;
    switch ((op >> 12) & 0xF) {
        case 0x0: cyc = exec_group0(cpu, op); break;
        case 0x1: cyc = exec_move(cpu, op, SIZE_B); break;
        case 0x2: cyc = exec_move(cpu, op, SIZE_L); break;
        case 0x3: cyc = exec_move(cpu, op, SIZE_W); break;
        case 0x4: cyc = exec_group4(cpu, op); break;
        case 0x5: cyc = exec_group5(cpu, op); break;
        case 0x6: cyc = exec_branch(cpu, op); break;
        case 0x7: {
            if (op & 0x0100u) { cyc = take_exception(cpu, 4); break; }
            int dn = (op >> 9) & 7;
            uint32_t val = (uint32_t)(int32_t)(int8_t)(op & 0xFFu);
            cpu->d[dn] = val;
            set_logic_flags(cpu, val, SIZE_L);
            cyc = 4;
            break;
        }
        case 0x8: cyc = exec_group8(cpu, op); break;
        case 0x9: cyc = exec_sub(cpu, op); break;
        case 0xA: cyc = take_exception(cpu, 10); break;
        case 0xB: cyc = exec_cmp_eor(cpu, op); break;
        case 0xC: cyc = exec_group_c(cpu, op); break;
        case 0xD: cyc = exec_add(cpu, op); break;
        case 0xE: cyc = exec_shift(cpu, op); break;
        case 0xF: cyc = take_exception(cpu, 11); break;
        default:  cyc = take_exception(cpu, 4); break;
    }
    cpu->total_cycles += (uint64_t)cyc;
    return cyc;
}
