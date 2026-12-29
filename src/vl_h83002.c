#include "vl_h83002.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t H8_ITU[5] = {
    0xFFFF64u, 0xFFFF6Eu, 0xFFFF78u, 0xFFFF82u, 0xFFFF92u
};

typedef struct {
    int      index;
    int32_t  ipr_reg;
    int      ipr_bit;
    bool     non_maskable;
    bool     is_trap;
} H8IrqInfo;

static const H8IrqInfo H8_SOURCES[] = {
    { VL_H8_IRQ_NMI,    -1,         -1, true,  false },
    { VL_H8_IRQ_IRQ0,   0xFFFFF8,    7, false, false },
    { VL_H8_IRQ_IRQ1,   0xFFFFF8,    6, false, false },
    { VL_H8_IRQ_IRQ2,   0xFFFFF8,    5, false, false },
    { VL_H8_IRQ_IRQ3,   0xFFFFF8,    5, false, false },
    { VL_H8_IRQ_IRQ4,   0xFFFFF8,    4, false, false },
    { VL_H8_IRQ_IRQ5,   0xFFFFF8,    4, false, false },
    { VL_H8_IRQ_WOVI,   0xFFFFF8,    3, false, false },
    { VL_H8_IRQ_CMI,    0xFFFFF8,    3, false, false },
    { VL_H8_IRQ_IMIA0,  0xFFFFF8,    2, false, false },
    { VL_H8_IRQ_IMIB0,  0xFFFFF8,    2, false, false },
    { VL_H8_IRQ_OVI0,   0xFFFFF8,    2, false, false },
    { VL_H8_IRQ_IMIA1,  0xFFFFF8,    1, false, false },
    { VL_H8_IRQ_IMIB1,  0xFFFFF8,    1, false, false },
    { VL_H8_IRQ_OVI1,   0xFFFFF8,    1, false, false },
    { VL_H8_IRQ_IMIA2,  0xFFFFF8,    0, false, false },
    { VL_H8_IRQ_IMIB2,  0xFFFFF8,    0, false, false },
    { VL_H8_IRQ_OVI2,   0xFFFFF8,    0, false, false },
    { VL_H8_IRQ_IMIA3,  0xFFFFF9,    7, false, false },
    { VL_H8_IRQ_IMIB3,  0xFFFFF9,    7, false, false },
    { VL_H8_IRQ_OVI3,   0xFFFFF9,    7, false, false },
    { VL_H8_IRQ_IMIA4,  0xFFFFF9,    6, false, false },
    { VL_H8_IRQ_IMIB4,  0xFFFFF9,    6, false, false },
    { VL_H8_IRQ_OVI4,   0xFFFFF9,    6, false, false },
    { VL_H8_IRQ_DEND0A, 0xFFFFF9,    5, false, false },
    { VL_H8_IRQ_DEND0B, 0xFFFFF9,    5, false, false },
    { VL_H8_IRQ_DEND1A, 0xFFFFF9,    5, false, false },
    { VL_H8_IRQ_DEND1B, 0xFFFFF9,    5, false, false },
    { VL_H8_IRQ_ERI0,   0xFFFFF9,    3, false, false },
    { VL_H8_IRQ_RXI0,   0xFFFFF9,    3, false, false },
    { VL_H8_IRQ_TXI0,   0xFFFFF9,    3, false, false },
    { VL_H8_IRQ_TEI0,   0xFFFFF9,    3, false, false },
    { VL_H8_IRQ_ERI1,   0xFFFFF9,    2, false, false },
    { VL_H8_IRQ_RXI1,   0xFFFFF9,    2, false, false },
    { VL_H8_IRQ_TXI1,   0xFFFFF9,    2, false, false },
    { VL_H8_IRQ_TEI1,   0xFFFFF9,    2, false, false },
    { VL_H8_IRQ_ADI,    0xFFFFF9,    1, false, false },
    { VL_H8_IRQ_TRAPA0, -1,         -1, false, true  },
    { VL_H8_IRQ_TRAPA1, -1,         -1, false, true  },
    { VL_H8_IRQ_TRAPA2, -1,         -1, false, true  },
    { VL_H8_IRQ_TRAPA3, -1,         -1, false, true  }
};

#define H8_NUM_SOURCES (sizeof(H8_SOURCES) / sizeof(H8_SOURCES[0]))

static void sci_ring_init(VlH8SciRing *r) {
    atomic_init(&r->head, 0u);
    atomic_init(&r->tail, 0u);
}

static bool sci_ring_offer(VlH8SciRing *r, uint8_t b) {
    uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    uint32_t next = (head + 1u) & (VL_H8_SCI_BUFFER - 1u);
    if (next == tail) return false;
    r->buf[head] = b;
    atomic_store_explicit(&r->head, next, memory_order_release);
    return true;
}

static int sci_ring_poll(VlH8SciRing *r, uint8_t *out) {
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    if (tail == head) return 0;
    *out = r->buf[tail];
    atomic_store_explicit(&r->tail, (tail + 1u) & (VL_H8_SCI_BUFFER - 1u), memory_order_release);
    return 1;
}

static int sci_ring_read(VlH8SciRing *r, uint8_t *dst, size_t len) {
    size_t n = 0;
    while (n < len) {
        if (!sci_ring_poll(r, &dst[n])) break;
        n++;
    }
    return (int)n;
}

static inline bool irq_line_get(const VlH83002 *cpu, int idx) {
    if (idx < 0 || idx >= 128) return false;
    return (cpu->irq_line[idx >> 6] & (1ULL << (idx & 63))) != 0;
}

static inline void irq_line_set(VlH83002 *cpu, int idx) {
    if (idx < 0 || idx >= 128) return;
    cpu->irq_line[idx >> 6] |= (1ULL << (idx & 63));
}

static inline void irq_line_clear(VlH83002 *cpu, int idx) {
    if (idx < 0 || idx >= 128) return;
    cpu->irq_line[idx >> 6] &= ~(1ULL << (idx & 63));
}

static inline bool irq_line_empty(const VlH83002 *cpu) {
    return (cpu->irq_line[0] | cpu->irq_line[1]) == 0;
}

static inline uint32_t h8_mask(int n) {
    return (n == 4) ? 0xFFFFFFFFu : ((1u << (n * 8)) - 1u);
}

static inline int h8_shift(int i, int n) {
    return (n == 1) ? ((i < 8) ? 8 : 0) : ((n == 2 && i >= 8) ? 16 : 0);
}

static inline uint32_t h8_get(const VlH83002 *cpu, int i, int n) {
    return (cpu->er[i & 7] >> h8_shift(i, n)) & h8_mask(n);
}

static inline void h8_set(VlH83002 *cpu, int i, int n, uint32_t v) {
    int s = h8_shift(i, n);
    uint32_t m = h8_mask(n) << s;
    cpu->er[i & 7] = (cpu->er[i & 7] & ~m) | ((v << s) & m);
}

static inline uint32_t h8_nz(VlH83002 *cpu, uint32_t v, int n) {
    v &= h8_mask(n);
    uint32_t sign = 1u << (8 * n - 1);
    cpu->cc = (cpu->cc & ~14u) | ((v == 0) ? 4u : ((v & sign) != 0 ? 8u : 0u));
    return v;
}

static uint32_t h8_arithmetic(VlH83002 *cpu, uint32_t a, uint32_t b, int n, bool sub, bool keep_carry) {
    uint32_t m = h8_mask(n);
    a &= m;
    b &= m;
    uint32_t r = sub ? (a - b) : (a + b);
    uint32_t sign = 1u << (8 * n - 1);
    h8_nz(cpu, r, n);
    if (((a ^ r) & (sub ? (a ^ b) : ~(a ^ b)) & sign) != 0)
        cpu->cc |= 2u;
    if (!keep_carry) {
        cpu->cc &= ~33u;
        if (sub ? (a < b) : ((m - a) < b))
            cpu->cc |= 1u;
        if (((a ^ b ^ r) & (sign >> 3)) != 0)
            cpu->cc |= 32u;
    }
    return r;
}

static void h8_bad(VlH83002 *cpu) {
    cpu->fault = true;
    cpu->fault_pc = cpu->ip;
    fprintf(stderr, "H8/3002: unsupported instruction at %06x\n", cpu->ip);
}

static void h8_alu(VlH83002 *cpu, int op, int d, int n, uint32_t b) {
    uint32_t a = h8_get(cpu, d, n);
    uint32_t r;
    switch (op) {
    case 0: r = h8_nz(cpu, b, n); break;
    case 1: r = h8_arithmetic(cpu, a, b, n, false, false); break;
    case 2:
    case 3: r = h8_arithmetic(cpu, a, b, n, true, false); break;
    case 4: r = h8_nz(cpu, a | b, n); break;
    case 5: r = h8_nz(cpu, a ^ b, n); break;
    case 6: r = h8_nz(cpu, a & b, n); break;
    default: h8_bad(cpu); return;
    }
    if (op != 2)
        h8_set(cpu, d, n, r);
}

static bool h8_branch(const VlH83002 *cpu, int k) {
    bool c = (cpu->cc & 1u) != 0;
    bool v = (cpu->cc & 2u) != 0;
    bool z = (cpu->cc & 4u) != 0;
    bool s = (cpu->cc & 8u) != 0;
    bool cond;
    switch ((k >> 1) & 7) {
    case 0: cond = true; break;
    case 1: cond = !c && !z; break;
    case 2: cond = !c; break;
    case 3: cond = !z; break;
    case 4: cond = !v; break;
    case 5: cond = !s; break;
    case 6: cond = (s == v); break;
    default: cond = !z && (s == v); break;
    }
    return (((k & 1) != 0) != cond);
}

static uint32_t h8_write_on_chip_byte(VlH83002 *cpu, uint32_t addr, uint32_t b) {
    if (addr >= 0xFFFF66u && addr <= 0xFFFF95u) {
        for (int t = 0; t < 5; t++) {
            if (addr == H8_ITU[t] + 2u)
                return b | 0xF8u;
            if (addr == H8_ITU[t] + 3u) {
                uint32_t next = ((uint32_t)cpu->mem[addr] & (b | ~cpu->seen[t])) | 0xF8u;
                cpu->seen[t] = 0;
                return next;
            }
        }
    } else if (addr == 0xFFFFB2u || addr == 0xFFFFBAu) {
        int port = (addr == 0xFFFFBAu) ? 1 : 0;
        if ((b & 0x20u) == 0) {
            /* Clearing SCR.TE resets TDRE and TEND to 1 and stops active transmission. */
            cpu->mem[addr + 2u] |= 0x84u;
            cpu->sci_tx_busy[port] = false;
            cpu->sci_tx_timer[port] = 0;
            cpu->sci_ssr_seen[port] &= ~0x80u;
        }
    } else if (addr == 0xFFFFB4u || addr == 0xFFFFBCu) {
        int port = (addr == 0xFFFFBCu) ? 1 : 0;
        uint32_t cur = cpu->mem[addr];
        uint32_t clearable = cpu->sci_ssr_seen[port] & (~b) & 0xF8u;
        if ((cpu->mem[addr - 2u] & 0x20u) == 0)
            clearable &= ~0x80u;
        cpu->sci_ssr_seen[port] &= ~clearable;
        return (cur & ~clearable & ~1u) | (b & 1u);
    } else if (addr == VL_H8_ISR) {
        uint32_t next = (uint32_t)cpu->mem[addr] & (b | ~cpu->isr_seen);
        cpu->isr_seen = 0;
        return next;
    }
    return b;
}

uint32_t vl_h8_read_base(VlH83002 *cpu, uint32_t a, int n) {
    if (n > 1)
        a &= ~1u; /* word and long accesses ignore the lowest address bit */
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        uint32_t addr = (a + (uint32_t)i) & VL_H8_MASK;
        uint32_t b = cpu->mem[addr];
        if (addr >= 0xFFFF67u && addr <= 0xFFFFF6u) {
            if (addr == VL_H8_ISR)
                cpu->isr_seen |= b & 0x3Fu;
            else if (addr == 0xFFFFB4u)
                cpu->sci_ssr_seen[0] |= b & 0xF8u;
            else if (addr == 0xFFFFBCu)
                cpu->sci_ssr_seen[1] |= b & 0xF8u;
            else {
                for (int t = 0; t < 5; t++) {
                    if (addr == H8_ITU[t] + 3u)
                        cpu->seen[t] |= b & 7u;
                }
            }
        }
        v = (v << 8) | b;
    }
    if (cpu->bus.read_external)
        v = cpu->bus.read_external(cpu->bus.ctx, a & VL_H8_MASK, n, v);
    if (cpu->bus.trace)
        cpu->bus.trace(cpu->bus.ctx, cpu->ip, a & VL_H8_MASK, n, v, false);
    return v;
}

void vl_h8_write_base(VlH83002 *cpu, uint32_t a, int n, uint32_t v) {
    a &= (n > 1) ? (VL_H8_MASK & ~1u) : VL_H8_MASK;
    if (cpu->bus.write_external)
        cpu->bus.write_external(cpu->bus.ctx, a, n, v);
    if (cpu->bus.trace)
        cpu->bus.trace(cpu->bus.ctx, cpu->ip, a, n, v & h8_mask(n), true);
    if (a < cpu->rom_size) {
        return; /* Drop ROM write */
    }
    for (int i = n - 1; i >= 0; i--) {
        uint32_t addr = (a + (uint32_t)i) & VL_H8_MASK;
        uint32_t b = v & 0xFFu;
        if (addr >= 0xFFFF66u && addr <= VL_H8_ISR)
            b = h8_write_on_chip_byte(cpu, addr, b);
        cpu->mem[addr] = (uint8_t)b;
        v >>= 8;
    }
}

uint32_t vl_h8_read(VlH83002 *cpu, uint32_t addr, int width) {
    if (cpu->bus.read_override) {
        uint32_t out = 0;
        if (cpu->bus.read_override(cpu->bus.ctx, addr, width, &out))
            return out;
    }
    return vl_h8_read_base(cpu, addr, width);
}

void vl_h8_write(VlH83002 *cpu, uint32_t addr, int width, uint32_t val) {
    if (cpu->bus.write_pre)
        cpu->bus.write_pre(cpu->bus.ctx, addr, width, val);
    vl_h8_write_base(cpu, addr, width, val);
}

static inline uint32_t h8_fetch(VlH83002 *cpu, int n) {
    uint32_t v = vl_h8_read(cpu, cpu->pc, n);
    cpu->pc = (cpu->pc + (uint32_t)n) & VL_H8_MASK;
    return v;
}

static void h8_call(VlH83002 *cpu, uint32_t target) {
    cpu->er[7] -= 4u;
    vl_h8_write(cpu, cpu->er[7], 4, cpu->pc);
    cpu->pc = target & VL_H8_MASK;
}

static void h8_move(VlH83002 *cpu, int op, int x, int n) {
    int base = (x >> 4) & 7;
    int d = x & 15;
    uint32_t a = cpu->er[base];
    bool store = (x & 128) != 0;
    switch (op & ~1) {
    case 0x68:
        break;
    case 0x78:
        if (h8_fetch(cpu, 1) != 0x6Bu) { h8_bad(cpu); return; }
        x = (int)h8_fetch(cpu, 1);
        d = x & 15;
        store = x >= 128;
        a += h8_fetch(cpu, 4);
        break;
    case 0x6A:
        switch (x & 0x70) {
        case 0:  a = (uint32_t)(int32_t)(int16_t)h8_fetch(cpu, 2); break;
        case 32: a = h8_fetch(cpu, 4); break;
        default: h8_bad(cpu); return;
        }
        break;
    case 0x6C:
        if (store) {
            cpu->er[base] -= (uint32_t)n;
            a = cpu->er[base];
        } else {
            cpu->er[base] += (uint32_t)n;
        }
        break;
    case 0x6E:
        a += (uint32_t)(int32_t)(int16_t)h8_fetch(cpu, 2);
        break;
    default:
        h8_bad(cpu);
        return;
    }
    if (store)
        vl_h8_write(cpu, a, n, h8_nz(cpu, h8_get(cpu, d, n), n));
    else
        h8_set(cpu, d, n, h8_nz(cpu, vl_h8_read(cpu, a, n), n));
}

static uint64_t h8_sci_frame_steps(const VlH83002 *cpu, int port) {
    uint32_t a = 0xFFFFB0u + 8u * (uint32_t)port;
    uint32_t smr = cpu->mem[a];
    uint32_t brr = cpu->mem[a + 1u];
    uint32_t cks = smr & 3u;
    uint32_t bits = 1u + ((smr & 0x40u) ? 7u : 8u) + ((smr & 0x20u) ? 1u : 0u) + ((smr & 0x08u) ? 2u : 1u);
    uint64_t s = (uint64_t)bits * 16ULL * (1ULL << (2u * cks)) * (uint64_t)(brr + 1u);
    return s > 0 ? s : 1ULL;
}

void vl_h8_sci_receive(VlH83002 *cpu, int port, uint8_t value) {
    if (port < 0 || port > 1) return;
    uint32_t a = 0xFFFFB0u + 8u * (uint32_t)port;
    if ((cpu->mem[a + 2u] & 16u) == 0)
        return;
    if ((cpu->mem[a + 4u] & 64u) != 0) {
        cpu->mem[a + 4u] |= 0x20u; /* ORER overrun error */
        return;
    }
    cpu->mem[a + 5u] = value;
    cpu->mem[a + 4u] |= 64u;
}

static void h8_sci_transmit(VlH83002 *cpu, int port, uint8_t value) {
    uint32_t a = 0xFFFFB0u + 8u * (uint32_t)port;
    if ((cpu->mem[a + 2u] & 32u) == 0)
        return;
    sci_ring_offer(&cpu->sci_tx_buf[port], value);
    cpu->mem[a + 4u] |= 0x80u;
    cpu->mem[a + 4u] &= (uint8_t)~0x04u;
    cpu->sci_tx_busy[port] = true;
    cpu->sci_tx_timer[port] = cpu->steps + h8_sci_frame_steps(cpu, port);
}

bool vl_h8_sci_write_byte(VlH83002 *cpu, int port, uint8_t b) {
    if (port < 0 || port > 1) return false;
    return sci_ring_offer(&cpu->sci_rx_buf[port], b);
}

void vl_h8_sci_write(VlH83002 *cpu, int port, const uint8_t *data, size_t len) {
    if (port < 0 || port > 1 || !data) return;
    for (size_t i = 0; i < len; i++) {
        sci_ring_offer(&cpu->sci_rx_buf[port], data[i]);
    }
}

int vl_h8_sci_read(VlH83002 *cpu, int port, uint8_t *data, size_t len) {
    if (port < 0 || port > 1 || !data) return 0;
    return sci_ring_read(&cpu->sci_tx_buf[port], data, len);
}

static inline uint32_t h8_timer_word(const VlH83002 *cpu, uint32_t a) {
    return ((uint32_t)cpu->mem[a] << 8) | (uint32_t)cpu->mem[a + 1u];
}

static void h8_handle_sci(VlH83002 *cpu) {
    uint8_t abyte = 0;
    uint64_t clock = cpu->steps;
    for (int i = 0; i < 2; i++) {
        uint32_t a = 0xFFFFB0u + 8u * (uint32_t)i;
        uint32_t scr = cpu->mem[a + 2u];
        uint32_t ssr = cpu->mem[a + 4u];
        if ((scr & 0x10u) != 0 && (ssr & 0x40u) == 0 && (ssr & 0x38u) == 0
                && clock >= cpu->sci_rx_timer[i]
                && sci_ring_poll(&cpu->sci_rx_buf[i], &abyte) > 0) {
            vl_h8_sci_receive(cpu, i, abyte);
            cpu->sci_rx_timer[i] = clock + h8_sci_frame_steps(cpu, i);
        }
        if ((scr & 0x20u) != 0) {
            if (cpu->sci_tx_busy[i] && clock >= cpu->sci_tx_timer[i]) {
                if ((ssr & 0x80u) == 0) {
                    h8_sci_transmit(cpu, i, cpu->mem[a + 3u]);
                } else {
                    cpu->sci_tx_busy[i] = false;
                    cpu->mem[a + 4u] |= 0x04u; /* TEND = 1 when shift register finishes idle */
                }
            } else if (!cpu->sci_tx_busy[i] && (ssr & 0x80u) == 0) {
                h8_sci_transmit(cpu, i, cpu->mem[a + 3u]);
            }
        }
    }
}

static void h8_tick(VlH83002 *cpu) {
    uint32_t enabled = cpu->mem[0xFFFF60u];
    for (int i = 0; i < 5; i++) {
        uint32_t a = H8_ITU[i];
        uint32_t control = cpu->mem[a];
        if ((enabled & (1u << i)) != 0 && (control & 4u) == 0) {
            cpu->divider[i] += 2;
            int32_t scale = 1 << (control & 3u);
            while (cpu->divider[i] >= scale) {
                cpu->divider[i] -= scale;
                int32_t count = (int32_t)h8_timer_word(cpu, a + 4u);
                bool match_a = ((uint32_t)count == h8_timer_word(cpu, a + 6u));
                bool match_b = ((uint32_t)count == h8_timer_word(cpu, a + 8u));
                if (match_a) cpu->mem[a + 3u] |= 1u;
                if (match_b) cpu->mem[a + 3u] |= 2u;
                if ((match_a && (control & 0x60u) == 32u) || (match_b && (control & 0x60u) == 64u))
                    count = -1;
                if (count == 65535)
                    cpu->mem[a + 3u] |= 4u;
                count++;
                cpu->mem[a + 4u] = (uint8_t)((uint32_t)count >> 8);
                cpu->mem[a + 5u] = (uint8_t)count;
            }
        }
    }
    h8_handle_sci(cpu);
}

static bool h8_any_request(const VlH83002 *cpu) {
    uint32_t on = (uint32_t)(cpu->mem[VL_H8_IER] & cpu->mem[VL_H8_ISR] & 0x3Fu);
    for (int i = 0; i < 5; i++) {
        uint32_t t = H8_ITU[i];
        on |= (uint32_t)(cpu->mem[t + 2u] & cpu->mem[t + 3u] & 7u);
    }
    for (uint32_t sci = 0xFFFFB0u; sci <= 0xFFFFB8u; sci += 8u) {
        uint32_t scr = cpu->mem[sci + 2u];
        uint32_t ssr = cpu->mem[sci + 4u];
        on |= (scr & ssr & 0xC4u) | ((ssr & 0x38u) != 0 ? (scr & 0x40u) : 0u);
    }
    return on != 0 || !irq_line_empty(cpu);
}

static bool h8_requested(const VlH83002 *cpu, int index) {
    if (index >= 12 && index < 18)
        return ((cpu->mem[VL_H8_IER] & cpu->mem[VL_H8_ISR] & (1u << (index - 12))) != 0)
                || irq_line_get(cpu, index);
    if (index >= 24 && index < 44) {
        uint32_t t = H8_ITU[(index - 24) / 4];
        return (cpu->mem[t + 2u] & cpu->mem[t + 3u] & (1u << (index & 3))) != 0;
    }
    if (index >= 52 && index < 60) {
        uint32_t sci = 0xFFFFB0u + 8u * (uint32_t)((index - 52) / 4);
        uint32_t scr = cpu->mem[sci + 2u];
        uint32_t ssr = cpu->mem[sci + 4u];
        switch (index & 3) {
        case 0: return (scr & 0x40u) != 0 && (ssr & 0x38u) != 0;
        case 1: return (scr & ssr & 0x40u) != 0;
        case 2: return (scr & ssr & 0x80u) != 0;
        default: return (scr & ssr & 4u) != 0;
        }
    }
    return irq_line_get(cpu, index);
}

static const H8IrqInfo *h8_accepted_interrupt(const VlH83002 *cpu) {
    if (!h8_any_request(cpu))
        return NULL;
    bool i  = (cpu->cc & 0x80u) != 0;
    bool ui = (cpu->cc & 0x40u) != 0;
    bool ue = (cpu->mem[VL_H8_SYSCR] & 8u) != 0;
    const H8IrqInfo *low = NULL;
    for (size_t k = 0; k < H8_NUM_SOURCES; k++) {
        const H8IrqInfo *src = &H8_SOURCES[k];
        if (src->is_trap || !h8_requested(cpu, src->index))
            continue;
        if (src->non_maskable)
            return src;
        bool high = (src->ipr_reg != -1) && ((cpu->mem[src->ipr_reg] & (1u << src->ipr_bit)) != 0);
        if (i && (ue || ui || !high))
            continue;
        if (high)
            return src;
        if (!low)
            low = src;
    }
    return low;
}

void vl_h8_queue_irq(VlH83002 *cpu, int irq_index) {
    irq_line_set(cpu, irq_index);
}

static void h8_start_interrupt(VlH83002 *cpu, const H8IrqInfo *src) {
    int index = src->index;
    irq_line_clear(cpu, index);
    cpu->interrupts++;
    if (index >= 0 && index < 128)
        cpu->irq_count[index]++;
    if (index == 53 || index == 57)
        cpu->sci_rx[(index - 53) >> 2]++;
    else if (index == 54 || index == 58)
        cpu->sci_tx[(index - 54) >> 2]++;
    cpu->er[7] -= 4u;
    vl_h8_write(cpu, cpu->er[7], 4, (cpu->cc << 24) | cpu->pc);
    cpu->cc |= ((cpu->mem[VL_H8_SYSCR] & 8u) == 0) ? 0xC0u : 0x80u;
    cpu->pc = vl_h8_read(cpu, (uint32_t)(index * 4), 4) & VL_H8_MASK;
}

bool vl_h8_init(VlH83002 *cpu, const uint8_t *rom, uint32_t rom_size, VlH8Bus bus) {
    memset(cpu, 0, sizeof(*cpu));
    cpu->mem = (uint8_t *)calloc(1, VL_H8_MEM_SIZE);
    if (!cpu->mem) return false;
    cpu->owns_mem = true;
    cpu->bus = bus;
    cpu->cc = 0x80u;
    if (rom && rom_size > 0) {
        if (rom_size > VL_H8_MEM_SIZE) rom_size = VL_H8_MEM_SIZE;
        memcpy(cpu->mem, rom, rom_size);
        cpu->rom_size = rom_size;
    }
    sci_ring_init(&cpu->sci_rx_buf[0]);
    sci_ring_init(&cpu->sci_rx_buf[1]);
    sci_ring_init(&cpu->sci_tx_buf[0]);
    sci_ring_init(&cpu->sci_tx_buf[1]);
    vl_h8_reset(cpu);
    return true;
}

void vl_h8_free(VlH83002 *cpu) {
    if (!cpu) return;
    if (cpu->owns_mem && cpu->mem) {
        free(cpu->mem);
    }
    cpu->mem = NULL;
    cpu->owns_mem = false;
}

void vl_h8_reset(VlH83002 *cpu) {
    memset(cpu->seen, 0, sizeof(cpu->seen));
    memset(cpu->divider, 0, sizeof(cpu->divider));
    memset(cpu->sci_ssr_seen, 0, sizeof(cpu->sci_ssr_seen));
    memset(cpu->sci_tx_busy, 0, sizeof(cpu->sci_tx_busy));
    memset(cpu->sci_tx_timer, 0, sizeof(cpu->sci_tx_timer));
    memset(cpu->sci_rx_timer, 0, sizeof(cpu->sci_rx_timer));
    cpu->isr_seen = 0;
    cpu->ccr_written = false;
    cpu->fault = false;
    cpu->fault_pc = 0;
    cpu->irq_line[0] = 0;
    cpu->irq_line[1] = 0;
    cpu->cc = 0x80u;
    cpu->mem[0xFFFFB4u] = cpu->mem[0xFFFFBCu] = 0x84u;
    cpu->mem[0xFFFFF2u] = 11u;
    cpu->mem[0xFFFFF4u] = cpu->mem[0xFFFFF5u] = cpu->mem[0xFFFFF6u] =
        cpu->mem[0xFFFFF8u] = cpu->mem[0xFFFFF9u] = 0u;
    cpu->mem[0xFFFF66u] = cpu->mem[0xFFFF67u] = 0xF8u;
    cpu->mem[0xFFFF60u] = 0xE0u;
    for (int i = 0; i < 5; i++) {
        uint32_t a = H8_ITU[i];
        cpu->mem[a] = 128u;
        cpu->mem[a + 1u] = 136u;
        cpu->mem[a + 2u] = cpu->mem[a + 3u] = 248u;
        vl_h8_write(cpu, a + 6u, 4, 0xFFFFFFFFu);
    }
    cpu->pc = vl_h8_read(cpu, 0, 4) & VL_H8_MASK;
}

void vl_h8_step(VlH83002 *cpu) {
    h8_tick(cpu);
    /* No interrupt between an instruction that writes CCR and the next one. */
    const H8IrqInfo *src = cpu->ccr_written ? NULL : h8_accepted_interrupt(cpu);
    cpu->ccr_written = false;
    if (src)
        h8_start_interrupt(cpu, src);

    cpu->ip = cpu->pc;
    cpu->history[cpu->steps % VL_H8_HISTORY] = cpu->pc;
    cpu->steps++;

    uint32_t w = h8_fetch(cpu, 2);
    int op = (int)(w >> 8);
    int x = (int)(w & 0xFFu);
    int h = x >> 4;
    int d = x & 15;

    if (op == 14 || op == 30 || (op >> 4) == 9 || (op >> 4) == 11) {
        uint32_t b = (op >= 128) ? (uint32_t)x : h8_get(cpu, h, 1);
        if (op >= 128)
            d = op & 15;
        uint32_t a = h8_get(cpu, d, 1);
        uint32_t carry = cpu->cc & 1u;
        uint32_t z = cpu->cc & 4u;
        bool sub = (((op & 16) != 0) && op < 128) || ((op >> 4) == 11);
        uint32_t r = sub ? (a - b - carry) : (a + b + carry);
        h8_nz(cpu, r, 1);
        cpu->cc &= ~33u;
        if (z == 0)
            cpu->cc &= ~4u;
        if ((r & 256u) != 0)
            cpu->cc |= 1u;
        if (((a ^ b ^ r) & 16u) != 0)
            cpu->cc |= 32u;
        if (((a ^ r) & (sub ? (a ^ b) : ~(a ^ b)) & 128u) != 0)
            cpu->cc |= 2u;
        h8_set(cpu, d, 1, r);
        return;
    }

    if (op >= 128) {
        int alu_op;
        switch (op >> 4) {
        case 8:  alu_op = 1; break;
        case 10: alu_op = 2; break;
        case 12: alu_op = 4; break;
        case 13: alu_op = 5; break;
        case 14: alu_op = 6; break;
        case 15: alu_op = 0; break;
        default: h8_bad(cpu); return;
        }
        h8_alu(cpu, alu_op, op & 15, 1, (uint32_t)x);
        return;
    }

    if (op >= 0x40 && op < 0x50) {
        if (h8_branch(cpu, op))
            cpu->pc = (cpu->pc + (uint32_t)(int32_t)(int8_t)x) & VL_H8_MASK;
        return;
    }

    if (op >= 0x20 && op < 0x40) {
        uint32_t addr = (uint32_t)(-256 + x);
        if (op < 0x30)
            h8_set(cpu, op & 15, 1, h8_nz(cpu, vl_h8_read(cpu, addr, 1), 1));
        else
            vl_h8_write(cpu, addr, 1, h8_nz(cpu, h8_get(cpu, op & 15, 1), 1));
        return;
    }

    switch (op) {
    case 0:
        if (x != 0) h8_bad(cpu);
        break;

    case 1:
    case 0x50: case 0x51: case 0x52: case 0x53: {
        bool is_signed = (op == 1);
        if (is_signed) {
            if (x == 0) {
                int mop = (int)h8_fetch(cpu, 1);
                int mx = (int)h8_fetch(cpu, 1);
                h8_move(cpu, mop, mx, 4);
                return;
            }
            if (x == 0xF0) {
                int t = (int)h8_fetch(cpu, 1);
                int u = (int)h8_fetch(cpu, 1);
                if (t < 100 || t > 102) { h8_bad(cpu); return; }
                h8_alu(cpu, t - 96, u & 7, 4, h8_get(cpu, u >> 4, 4));
                return;
            }
            if (x != 192 && x != 208) { h8_bad(cpu); return; }
            op = (int)h8_fetch(cpu, 1);
            x = (int)h8_fetch(cpu, 1);
            h = x >> 4;
            d = x & 15;
        }
        int n = (op >= 82) ? 2 : 1;
        int32_t b = (int32_t)h8_get(cpu, h, n);
        if (is_signed)
            b = (n == 1) ? (int32_t)(int8_t)b : (int32_t)(int16_t)b;
        if ((op & 1) == 0) {
            int32_t a = (int32_t)(h8_get(cpu, d, 2 * n) & h8_mask(n));
            if (is_signed)
                a = (n == 1) ? (int32_t)(int8_t)a : (int32_t)(int16_t)a;
            uint32_t r = (uint32_t)a * (uint32_t)b;
            if (is_signed)
                cpu->cc = (cpu->cc & ~12u) | (((int32_t)r < 0) ? 8u : (r == 0 ? 4u : 0u));
            h8_set(cpu, d, 2 * n, r);
        } else {
            uint32_t raw_a = h8_get(cpu, d, 2 * n);
            if (!is_signed) {
                uint64_t ua = (uint64_t)raw_a;
                uint64_t ub = (uint64_t)(uint32_t)b;
                uint32_t sign = 1u << (n * 8 - 1);
                cpu->cc = (cpu->cc & ~12u) | ((b == 0) ? 4u : ((((uint32_t)b & sign) != 0) ? 8u : 0u));
                if (ub != 0)
                    h8_set(cpu, d, 2 * n, (uint32_t)(((ua % ub) << (8 * n)) | ((ua / ub) & h8_mask(n))));
            } else {
                int64_t sa = (n == 1) ? (int64_t)(int16_t)raw_a : (int64_t)(int32_t)raw_a;
                int64_t sb = (int64_t)b;
                cpu->cc = (cpu->cc & ~12u) | ((sb == 0) ? 4u : (((sa < 0) ^ (sb < 0)) ? 8u : 0u));
                if (sb != 0) {
                    int64_t q = sa / sb;
                    int64_t rem = sa % sb;
                    h8_set(cpu, d, 2 * n, (uint32_t)(((uint64_t)rem << (8 * n)) | ((uint64_t)q & h8_mask(n))));
                }
            }
        }
        break;
    }

    case 2:
        h8_set(cpu, d, 1, cpu->cc);
        break;

    case 3: case 4: case 5: case 6: case 7:
        switch (op) {
        case 3: cpu->cc = h8_get(cpu, d, 1); break;
        case 4: cpu->cc |= (uint32_t)x; break;
        case 5: cpu->cc ^= (uint32_t)x; break;
        case 6: cpu->cc &= (uint32_t)x; break;
        default: cpu->cc = (uint32_t)x; break;
        }
        cpu->ccr_written = true;
        break;

    case 8: case 9: case 12: case 13:
    case 24: case 25: case 28: case 29: {
        int alu_op;
        switch (op & 28) {
        case 8:  alu_op = 1; break;
        case 12: alu_op = 0; break;
        case 24: alu_op = 3; break;
        default: alu_op = 2; break;
        }
        int n = 1 + (op & 1);
        h8_alu(cpu, alu_op, d, n, h8_get(cpu, h, n));
        break;
    }

    case 10: case 26:
        if (h >= 8)
            h8_alu(cpu, (op == 10) ? 1 : 3, d, 4, h8_get(cpu, h, 4));
        else if (h == 0)
            h8_set(cpu, d, 1, h8_arithmetic(cpu, h8_get(cpu, d, 1), 1u, 1, op == 26, true));
        else
            h8_bad(cpu);
        break;

    case 11: case 27: {
        uint32_t delta;
        switch (h) {
        case 0: case 5: case 7: delta = 1u; break;
        case 8: case 13: case 15: delta = 2u; break;
        case 9: delta = 4u; break;
        default: h8_bad(cpu); return;
        }
        if ((h & 7) == 5 || (h & 7) == 7) {
            int n = ((h & 7) == 5) ? 2 : 4;
            h8_set(cpu, d, n, h8_arithmetic(cpu, h8_get(cpu, d, n), delta, n, op == 27, true));
        } else {
            cpu->er[d & 7] = (op == 11) ? (cpu->er[d & 7] + delta) : (cpu->er[d & 7] - delta);
        }
        break;
    }

    case 15: case 31:
        if (h < 8) { h8_bad(cpu); return; }
        h8_alu(cpu, (op == 15) ? 0 : 2, d, 4, h8_get(cpu, h, 4));
        break;

    case 20: case 21: case 22:
        h8_alu(cpu, op - 16, d, 1, h8_get(cpu, h, 1));
        break;

    case 0x56: {
        uint32_t frame = vl_h8_read(cpu, cpu->er[7], 4);
        cpu->er[7] += 4u;
        cpu->cc = frame >> 24;
        cpu->pc = frame & VL_H8_MASK;
        break;
    }

    case 0x54:
        cpu->pc = vl_h8_read(cpu, cpu->er[7], 4) & VL_H8_MASK;
        cpu->er[7] += 4u;
        break;

    case 0x55:
        h8_call(cpu, cpu->pc + (uint32_t)(int32_t)(int8_t)x);
        break;

    case 0x58: {
        int32_t off = (int16_t)h8_fetch(cpu, 2);
        if (h8_branch(cpu, h))
            cpu->pc = (cpu->pc + (uint32_t)off) & VL_H8_MASK;
        break;
    }

    case 0x59:
        cpu->pc = cpu->er[h & 7] & VL_H8_MASK;
        break;

    case 0x5A:
        cpu->pc = ((uint32_t)x << 16) | h8_fetch(cpu, 2);
        break;

    case 0x5C: {
        int32_t off = (int16_t)h8_fetch(cpu, 2);
        h8_call(cpu, cpu->pc + (uint32_t)off);
        break;
    }

    case 0x5D:
        h8_call(cpu, cpu->er[h & 7]);
        break;

    case 0x5E:
        h8_call(cpu, ((uint32_t)x << 16) | h8_fetch(cpu, 2));
        break;

    case 0x64: case 0x65: case 0x66:
        h8_alu(cpu, op - 0x60, d, 2, h8_get(cpu, h, 2));
        break;

    case 0x68: case 0x69: case 0x6A: case 0x6B:
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
        h8_move(cpu, op, x, 1 + (op & 1));
        break;

    case 0x60: case 0x61: case 0x62: case 0x63: case 0x67:
    case 0x70: case 0x71: case 0x72: case 0x73: case 0x77:
    case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        bool memory = (op >= 0x7C);
        uint32_t a = (op >= 0x7E) ? (uint32_t)(x - 256) : cpu->er[h & 7];
        uint32_t v = memory ? vl_h8_read(cpu, a, 1) : h8_get(cpu, d, 1);
        if (memory) {
            op = (int)h8_fetch(cpu, 1);
            h = (int)(h8_fetch(cpu, 1) >> 4);
        }
        uint32_t bit = 1u << (((op < 0x70 && op != 0x67) ? h8_get(cpu, h, 1) : (uint32_t)h) & 7u);
        switch (op) {
        case 0x60: case 0x70: v |= bit; break;
        case 0x61: case 0x71: v ^= bit; break;
        case 0x62: case 0x72: v &= ~bit; break;
        case 0x63: case 0x73:
            cpu->cc = (cpu->cc & ~4u) | ((v & bit) == 0 ? 4u : 0u);
            return;
        case 0x67:
            v = (((cpu->cc ^ (uint32_t)(h >> 3)) & 1u) != 0) ? (v | bit) : (v & ~bit);
            break;
        case 0x77:
            cpu->cc = (cpu->cc & ~1u) | ((((v & bit) == 0) ? 0u : 1u) ^ (uint32_t)(h >> 3));
            return;
        default:
            h8_bad(cpu);
            return;
        }
        if (memory)
            vl_h8_write(cpu, a, 1, v);
        else
            h8_set(cpu, d, 1, v);
        break;
    }

    case 0x17: {
        int n;
        switch (h & 7) {
        case 0: n = 1; break;
        case 1: case 5: n = 2; break;
        case 3: case 7: n = 4; break;
        default: h8_bad(cpu); return;
        }
        uint32_t v = h8_get(cpu, d, n);
        if ((h & 4) != 0) {
            v &= h8_mask(n / 2);
            if (h >= 8)
                v = (n == 2) ? (uint32_t)(int32_t)(int8_t)v : (uint32_t)(int32_t)(int16_t)v;
            h8_set(cpu, d, n, h8_nz(cpu, v, n));
        } else {
            h8_set(cpu, d, n, (h >= 8) ? h8_arithmetic(cpu, 0u, v, n, true, false) : h8_nz(cpu, ~v, n));
        }
        break;
    }

    case 0x78: {
        int t = (int)h8_fetch(cpu, 1);
        int u = (int)h8_fetch(cpu, 1);
        int n = 1 + (t & 1);
        uint32_t a = cpu->er[h & 7] + h8_fetch(cpu, 4);
        if ((t & 254) != 0x6A) { h8_bad(cpu); return; }
        if (u >= 128)
            vl_h8_write(cpu, a, n, h8_nz(cpu, h8_get(cpu, u & 15, n), n));
        else
            h8_set(cpu, u & 15, n, h8_nz(cpu, vl_h8_read(cpu, a, n), n));
        break;
    }

    case 0x10: case 0x11: case 0x12: case 0x13: {
        int n;
        switch (h & 7) {
        case 0: n = 1; break;
        case 1: n = 2; break;
        case 3: n = 4; break;
        default: h8_bad(cpu); return;
        }
        uint32_t v = h8_get(cpu, d, n);
        uint32_t sign = 1u << (8 * n - 1);
        bool left = (op & 1) == 0;
        uint32_t c = left ? ((v & sign) >> (8 * n - 1)) : (v & 1u);
        uint32_t in = (op >= 18) ? ((h >= 8) ? c : (cpu->cc & 1u))
                                 : ((!left && h >= 8) ? (v >> (8 * n - 1)) : 0u);
        uint32_t r = left ? ((v << 1) | in) : ((v >> 1) | (in * sign));
        h8_set(cpu, d, n, h8_nz(cpu, r, n));
        cpu->cc = (cpu->cc & ~1u) | c;
        if (op == 16 && h >= 8 && (((v ^ r) & sign) != 0))
            cpu->cc |= 2u;
        break;
    }

    case 0x79: case 0x7A: {
        int n = (op == 0x79) ? 2 : 4;
        h8_alu(cpu, h, d, n, h8_fetch(cpu, n));
        break;
    }

    default:
        h8_bad(cpu);
        break;
    }
    cpu->pc &= VL_H8_MASK;
}

void vl_h8_dump(VlH83002 *cpu) {
    printf("IRQs=%llu ITU=%08x %08x %08x\n",
           (unsigned long long)cpu->interrupts,
           vl_h8_read(cpu, 0xFFFF60u, 4),
           vl_h8_read(cpu, 0xFFFF64u, 4),
           vl_h8_read(cpu, 0xFFFF68u, 4));
    uint64_t start = (cpu->steps > VL_H8_HISTORY) ? (cpu->steps - VL_H8_HISTORY) : 0;
    for (uint64_t i = start; i < cpu->steps; i++) {
        uint32_t a = cpu->history[i % VL_H8_HISTORY];
        printf("%06x %08x\n", a, vl_h8_read(cpu, a, 4));
    }
    printf("steps=%llu pc=%06x ccr=%02x ", (unsigned long long)cpu->steps, cpu->pc, cpu->cc);
    for (int i = 0; i < 8; i++)
        printf("%08x ", cpu->er[i]);
    putchar('\n');
}
