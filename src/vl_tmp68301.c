#include "vl_tmp68301.h"

#include <string.h>

#define IMR_INT0 (1u << 0)
#define IMR_INT1 (1u << 1)
#define IMR_INT2 (1u << 2)
#define IMR_SIO0 (1u << 4)
#define IMR_SIO1 (1u << 5)
#define IMR_SIO2 (1u << 6)
#define IMR_PIO  (1u << 7)
#define IMR_T0   (1u << 8)
#define IMR_T1   (1u << 9)
#define IMR_T2   (1u << 10)

void vl_tmp68301_init(VlTmp68301 *mcu, const char *name) {
    memset(mcu, 0, sizeof(*mcu));
    if (name) {
        strncpy(mcu->name, name, sizeof(mcu->name) - 1);
    }
    vl_tmp68301_reset(mcu);
}

void vl_tmp68301_reset(VlTmp68301 *mcu) {
    memset(mcu->addr_regs, 0, sizeof(mcu->addr_regs));
    mcu->addr_regs[0x0C] = 0xFF;
    mcu->addr_regs[0x0D] = 0xFC;

    memset(mcu->icr, 0, sizeof(mcu->icr));
    mcu->imr = 0xFFFF;
    mcu->ipr = 0;
    mcu->isr = 0;
    mcu->ivr = 0x00;

    memset(mcu->ext_irq_level, 0, sizeof(mcu->ext_irq_level));
    memset(mcu->ext_irq_pending, 0, sizeof(mcu->ext_irq_pending));

    mcu->p_dir = 0;
    mcu->p_cr = 0;
    mcu->p_sr = 0;
    mcu->p_cmr = 0;
    mcu->p_mr = 0;
    mcu->p_data_out = 0;
    mcu->p_pr1 = 0;
    mcu->p_pr2 = 0;

    memset(mcu->sio_mode, 0, sizeof(mcu->sio_mode));
    memset(mcu->sio_cmd, 0, sizeof(mcu->sio_cmd));
    memset(mcu->sio_baud, 0, sizeof(mcu->sio_baud));
    memset(mcu->sio_last_rx, 0, sizeof(mcu->sio_last_rx));
    memset(mcu->sio_rx_head, 0, sizeof(mcu->sio_rx_head));
    memset(mcu->sio_rx_tail, 0, sizeof(mcu->sio_rx_tail));
    memset(mcu->sio_rx_count, 0, sizeof(mcu->sio_rx_count));
    memset(mcu->sio_tx_irq_pending, 0, sizeof(mcu->sio_tx_irq_pending));
    memset(mcu->sio_err_irq_pending, 0, sizeof(mcu->sio_err_irq_pending));
    for (int ch = 0; ch < 3; ch++) {
        mcu->sio_tx_cycles_left[ch] = 0;
        mcu->sio_tx_shift[ch] = -1;
        mcu->sio_tx_hold[ch] = -1;
    }
    mcu->sio_clock_d = 0;
    mcu->sio_clock_f = 0;

    memset(mcu->tcr, 0, sizeof(mcu->tcr));
    memset(mcu->tmax1, 0, sizeof(mcu->tmax1));
    memset(mcu->tmax2, 0, sizeof(mcu->tmax2));
    memset(mcu->tcnt, 0, sizeof(mcu->tcnt));
    memset(mcu->t_prescale_acc, 0, sizeof(mcu->t_prescale_acc));
    memset(mcu->timer_pending, 0, sizeof(mcu->timer_pending));
}

bool vl_tmp68301_handles(uint32_t addr) {
    return (addr & VL_TMP68301_IO_MASK) == VL_TMP68301_IO_BASE;
}

void vl_tmp68301_set_ext_irq(VlTmp68301 *mcu, int ch, bool active) {
    if (ch < 0 || ch > 2) return;
    if (active && !mcu->ext_irq_level[ch]) {
        mcu->ext_irq_pending[ch] = true;
    }
    mcu->ext_irq_level[ch] = active;
    if (!active) {
        mcu->ext_irq_pending[ch] = false;
    }
}

void vl_tmp68301_pulse_ext_irq(VlTmp68301 *mcu, int ch) {
    if (ch < 0 || ch > 2) return;
    mcu->ext_irq_pending[ch] = true;
}

void vl_tmp68301_set_pio_callbacks(VlTmp68301 *mcu, void *ctx, VlTmpPioInFn in_fn, VlTmpPioOutFn out_fn) {
    mcu->pio_ctx = ctx;
    mcu->pio_in_fn = in_fn;
    mcu->pio_out_fn = out_fn;
}

uint16_t vl_tmp68301_get_pio_out(const VlTmp68301 *mcu) {
    return mcu->p_data_out;
}

void vl_tmp68301_set_uart_tx_cb(VlTmp68301 *mcu, int ch, void *ctx, VlTmpUartTxFn tx_fn) {
    if (ch >= 0 && ch < 3) {
        mcu->uart_tx_ctx[ch] = ctx;
        mcu->uart_tx_fn[ch] = tx_fn;
    }
}

void vl_tmp68301_receive_uart_byte(VlTmp68301 *mcu, int ch, uint8_t b) {
    if (ch < 0 || ch >= 3) return;
    if (mcu->sio_rx_count[ch] < VL_TMP68301_RX_FIFO_SIZE) {
        mcu->sio_rx_fifo[ch][mcu->sio_rx_head[ch]] = b;
        mcu->sio_rx_head[ch] = (mcu->sio_rx_head[ch] + 1) & (VL_TMP68301_RX_FIFO_SIZE - 1);
        mcu->sio_rx_count[ch]++;
    } else {
        mcu->sio_err_irq_pending[ch] = true;
    }
}

static inline int tx_char_cycles(const VlTmp68301 *mcu, int ch) {
    return (int)mcu->sio_baud[ch] * 8 * 10;
}

static void send_tx_char(VlTmp68301 *mcu, int ch, uint8_t value) {
    if (mcu->uart_tx_fn[ch]) {
        mcu->uart_tx_fn[ch](mcu->uart_tx_ctx[ch], value);
    }
}

static void write_transmitter(VlTmp68301 *mcu, int ch, uint8_t value) {
    int cycles = tx_char_cycles(mcu, ch);
    if (cycles == 0) {
        send_tx_char(mcu, ch, value);
    } else if (mcu->sio_tx_shift[ch] < 0) {
        mcu->sio_tx_shift[ch] = value;
        mcu->sio_tx_cycles_left[ch] = cycles;
    } else {
        mcu->sio_tx_hold[ch] = value;
    }
}

static void step_transmitter(VlTmp68301 *mcu, int ch, int cycles) {
    if (mcu->sio_tx_shift[ch] < 0) return;
    mcu->sio_tx_cycles_left[ch] -= cycles;
    while (mcu->sio_tx_shift[ch] >= 0 && mcu->sio_tx_cycles_left[ch] <= 0) {
        uint8_t done = (uint8_t)mcu->sio_tx_shift[ch];
        mcu->sio_tx_shift[ch] = mcu->sio_tx_hold[ch];
        mcu->sio_tx_hold[ch] = -1;
        int c = tx_char_cycles(mcu, ch);
        mcu->sio_tx_cycles_left[ch] += (c > 0 ? c : 1);
        send_tx_char(mcu, ch, done);
    }
}

void vl_tmp68301_step_cycles(VlTmp68301 *mcu, int cycles) {
    if (cycles <= 0) return;
    for (int ch = 0; ch < 3; ch++) {
        step_transmitter(mcu, ch, cycles);
    }
    for (int t = 0; t < 3; t++) {
        uint16_t ctrl = mcu->tcr[t];
        /* TCR: 15..14 CK (00=sysclk), 13..10 P (prescaler 2^P, 1..256),
         * 5..4 MR (01=MAX1, 10=MAX2), bit 2 IRQ enable, bit 0 count enable. */
        if ((ctrl & 0x0001u) == 0 || (ctrl & 0xC000u) != 0) continue;
        int p = (ctrl >> 10) & 0x0F;
        if (p > 8) p = 8;
        int prescaler = 1 << p;
        int acc = mcu->t_prescale_acc[t] + cycles;
        int ticks = acc / prescaler;
        mcu->t_prescale_acc[t] = acc % prescaler;
        if (ticks <= 0) continue;
        int mr = (ctrl >> 4) & 3;
        int max = (mr == 1) ? (int)mcu->tmax1[t] : (mr == 2) ? (int)mcu->tmax2[t] : -1;
        int cur = (int)mcu->tcnt[t] + ticks;
        if (max >= 0) {
            if (max == 0) max = 65536;
            if (cur >= max) {
                cur %= max;
                if ((ctrl & 0x0004u) != 0) {
                    mcu->timer_pending[t] = true;
                }
            }
        }
        mcu->tcnt[t] = (uint16_t)cur;
    }
}

static inline bool is_sio_rx_ready(const VlTmp68301 *mcu, int ch) {
    return mcu->sio_rx_count[ch] > 0 && ((mcu->sio_cmd[ch] & 0x04u) != 0);
}

int vl_tmp68301_get_irq_level(const VlTmp68301 *mcu) {
    int best = 0;
    uint16_t imr = mcu->imr;

    if ((mcu->ext_irq_pending[0] || mcu->ext_irq_level[0]) && (imr & IMR_INT0) == 0) {
        int lvl = mcu->icr[0] & 7;
        if (lvl > best) best = lvl;
    }
    if ((mcu->ext_irq_pending[1] || mcu->ext_irq_level[1]) && (imr & IMR_INT1) == 0) {
        int lvl = mcu->icr[1] & 7;
        if (lvl > best) best = lvl;
    }
    if ((mcu->ext_irq_pending[2] || mcu->ext_irq_level[2]) && (imr & IMR_INT2) == 0) {
        int lvl = mcu->icr[2] & 7;
        if (lvl > best) best = lvl;
    }

    static const uint16_t sio_masks[3] = { IMR_SIO0, IMR_SIO1, IMR_SIO2 };
    for (int ch = 0; ch < 3; ch++) {
        if ((imr & sio_masks[ch]) == 0) {
            if (mcu->sio_err_irq_pending[ch] || is_sio_rx_ready(mcu, ch) || mcu->sio_tx_irq_pending[ch]) {
                int lvl = mcu->icr[3 + ch] & 7;
                if (lvl > best) best = lvl;
            }
        }
    }

    static const uint16_t t_masks[3] = { IMR_T0, IMR_T1, IMR_T2 };
    for (int t = 0; t < 3; t++) {
        if (mcu->timer_pending[t] && (imr & t_masks[t]) == 0) {
            int lvl = mcu->icr[7 + t] & 7;
            if (lvl > best) best = lvl;
        }
    }

    return best;
}

int vl_tmp68301_ack_irq(VlTmp68301 *mcu, int level) {
    int base = mcu->ivr & 0xE0;
    uint16_t imr = mcu->imr;

    static const uint16_t ext_masks[3] = { IMR_INT0, IMR_INT1, IMR_INT2 };
    for (int i = 0; i < 3; i++) {
        if ((mcu->ext_irq_pending[i] || mcu->ext_irq_level[i]) && (imr & ext_masks[i]) == 0 && (mcu->icr[i] & 7) == level) {
            mcu->ext_irq_pending[i] = false;
            return base + i;
        }
    }

    static const uint16_t sio_masks[3] = { IMR_SIO0, IMR_SIO1, IMR_SIO2 };
    for (int ch = 0; ch < 3; ch++) {
        if ((imr & sio_masks[ch]) == 0 && (mcu->icr[3 + ch] & 7) == level) {
            int sio_vec_base = base + 8 + ch * 4;
            if (mcu->sio_err_irq_pending[ch]) {
                mcu->sio_err_irq_pending[ch] = false;
                return sio_vec_base;
            }
            if (is_sio_rx_ready(mcu, ch)) {
                return sio_vec_base + 1;
            }
            if (mcu->sio_tx_irq_pending[ch]) {
                mcu->sio_tx_irq_pending[ch] = false;
                return sio_vec_base + 2;
            }
        }
    }

    static const uint16_t t_masks[3] = { IMR_T0, IMR_T1, IMR_T2 };
    for (int t = 0; t < 3; t++) {
        if (mcu->timer_pending[t] && (imr & t_masks[t]) == 0 && (mcu->icr[7 + t] & 7) == level) {
            mcu->timer_pending[t] = false;
            return base + 4 + t;
        }
    }

    return -1;
}

static uint16_t read_parallel_data16(const VlTmp68301 *mcu) {
    uint16_t in = mcu->pio_in_fn ? mcu->pio_in_fn(mcu->pio_ctx) : 0u;
    return (uint16_t)((mcu->p_data_out & mcu->p_dir) | (in & (uint16_t)~mcu->p_dir));
}

static void write_parallel_data16(VlTmp68301 *mcu, uint16_t val) {
    mcu->p_data_out = val;
    if (mcu->pio_out_fn) {
        mcu->pio_out_fn(mcu->pio_ctx, val);
    }
}

static uint16_t build_ipr(const VlTmp68301 *mcu) {
    uint16_t v = 0;
    if (mcu->ext_irq_pending[0] || mcu->ext_irq_level[0]) v |= IMR_INT0;
    if (mcu->ext_irq_pending[1] || mcu->ext_irq_level[1]) v |= IMR_INT1;
    if (mcu->ext_irq_pending[2] || mcu->ext_irq_level[2]) v |= IMR_INT2;
    if (mcu->sio_err_irq_pending[0] || is_sio_rx_ready(mcu, 0) || mcu->sio_tx_irq_pending[0]) v |= IMR_SIO0;
    if (mcu->sio_err_irq_pending[1] || is_sio_rx_ready(mcu, 1) || mcu->sio_tx_irq_pending[1]) v |= IMR_SIO1;
    if (mcu->sio_err_irq_pending[2] || is_sio_rx_ready(mcu, 2) || mcu->sio_tx_irq_pending[2]) v |= IMR_SIO2;
    if (mcu->timer_pending[0]) v |= IMR_T0;
    if (mcu->timer_pending[1]) v |= IMR_T1;
    if (mcu->timer_pending[2]) v |= IMR_T2;
    return v;
}

static uint16_t read_timer16(const VlTmp68301 *mcu, int t, int reg) {
    switch (reg) {
        case 0x00: return mcu->tcr[t];
        case 0x04: return mcu->tmax1[t];
        case 0x08: return mcu->tmax2[t];
        case 0x0C: return mcu->tcnt[t];
        default: return 0;
    }
}

static void write_timer16(VlTmp68301 *mcu, int t, int reg, uint16_t val) {
    switch (reg) {
        case 0x00:
            mcu->tcr[t] = val;
            if ((val & 0x0002u) != 0) {
                mcu->tcnt[t] = 0;
                mcu->t_prescale_acc[t] = 0;
                mcu->timer_pending[t] = false;
            }
            break;
        case 0x04: mcu->tmax1[t] = val; break;
        case 0x08: mcu->tmax2[t] = val; break;
        case 0x0C: mcu->tcnt[t] = val; break;
        default: break;
    }
}

uint8_t vl_tmp68301_read8(VlTmp68301 *mcu, uint32_t addr) {
    uint32_t off = addr & 0x3FFu;

    if (off < 0x10u) {
        return mcu->addr_regs[off];
    }

    if (off >= 0x80u && off < 0xA0u) {
        uint32_t r = off - 0x80u;
        if (r < 0x14u && (r & 1u) == 1u) {
            return mcu->icr[r >> 1];
        }
        switch (r) {
            case 0x14: return (uint8_t)(mcu->imr >> 8);
            case 0x15: return (uint8_t)(mcu->imr & 0xFF);
            case 0x16: return (uint8_t)(build_ipr(mcu) >> 8);
            case 0x17: return (uint8_t)(build_ipr(mcu) & 0xFF);
            case 0x18: return (uint8_t)(mcu->isr >> 8);
            case 0x19: return (uint8_t)(mcu->isr & 0xFF);
            case 0x1B: return mcu->ivr;
            default: return 0;
        }
    }

    if (off >= 0x100u && off < 0x110u) {
        switch (off - 0x100u) {
            case 0x00: return (uint8_t)(mcu->p_dir >> 8);
            case 0x01: return (uint8_t)(mcu->p_dir & 0xFF);
            case 0x03: return mcu->p_cr;
            case 0x05: return mcu->p_sr;
            case 0x07: return mcu->p_cmr;
            case 0x09: return mcu->p_mr;
            case 0x0A: return (uint8_t)(read_parallel_data16(mcu) >> 8);
            case 0x0B: return (uint8_t)(read_parallel_data16(mcu) & 0xFF);
            case 0x0D: return mcu->p_pr1;
            case 0x0F: return mcu->p_pr2;
            default: return 0;
        }
    }

    if (off >= 0x180u && off < 0x1B0u) {
        int ch = (int)((off - 0x180u) >> 4);
        int reg = (int)(off & 0x0Fu);
        switch (reg) {
            case 0x01: return mcu->sio_mode[ch];
            case 0x03: return mcu->sio_cmd[ch];
            case 0x05: return mcu->sio_baud[ch];
            case 0x07: {
                uint8_t st = 0;
                if (mcu->sio_tx_hold[ch] < 0) st |= 0x01;
                if (mcu->sio_tx_shift[ch] < 0) st |= 0x04;
                if (mcu->sio_rx_count[ch] > 0) st |= 0x02;
                return st;
            }
            case 0x09: {
                if (mcu->sio_rx_count[ch] > 0) {
                    uint8_t b = mcu->sio_rx_fifo[ch][mcu->sio_rx_tail[ch]];
                    mcu->sio_rx_tail[ch] = (mcu->sio_rx_tail[ch] + 1) & (VL_TMP68301_RX_FIFO_SIZE - 1);
                    mcu->sio_rx_count[ch]--;
                    mcu->sio_last_rx[ch] = b;
                    return b;
                }
                return mcu->sio_last_rx[ch];
            }
            case 0x0D: return mcu->sio_clock_d;
            case 0x0F: return mcu->sio_clock_f;
            default: return 0;
        }
    }

    if (off >= 0x200u && off < 0x260u) {
        int t = (int)((off - 0x200u) >> 5);
        int reg = (int)(off & 0x1Fu);
        uint16_t val16 = read_timer16(mcu, t, reg & ~1);
        return ((reg & 1) == 0) ? (uint8_t)(val16 >> 8) : (uint8_t)(val16 & 0xFF);
    }

    return 0;
}

uint16_t vl_tmp68301_read16(VlTmp68301 *mcu, uint32_t addr) {
    uint32_t off = addr & 0x3FEu;

    if (off == 0x94u) return mcu->imr;
    if (off == 0x96u) return build_ipr(mcu);
    if (off == 0x98u) return mcu->isr;
    if (off == 0x100u) return mcu->p_dir;
    if (off == 0x10Au) return read_parallel_data16(mcu);
    if (off >= 0x200u && off < 0x260u) {
        int t = (int)((off - 0x200u) >> 5);
        int reg = (int)(off & 0x1Eu);
        return read_timer16(mcu, t, reg);
    }

    uint8_t hi = vl_tmp68301_read8(mcu, addr);
    uint8_t lo = vl_tmp68301_read8(mcu, addr + 1u);
    return (uint16_t)(((uint16_t)hi << 8) | lo);
}

void vl_tmp68301_write8(VlTmp68301 *mcu, uint32_t addr, uint8_t val) {
    uint32_t off = addr & 0x3FFu;

    if (off < 0x10u) {
        mcu->addr_regs[off] = val;
        return;
    }

    if (off >= 0x80u && off < 0xA0u) {
        uint32_t r = off - 0x80u;
        if (r < 0x14u && (r & 1u) == 1u) {
            mcu->icr[r >> 1] = val;
            return;
        }
        switch (r) {
            case 0x14: mcu->imr = (uint16_t)((mcu->imr & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x15: mcu->imr = (uint16_t)((mcu->imr & 0xFF00u) | val); break;
            case 0x16: mcu->ipr = (uint16_t)((mcu->ipr & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x17: mcu->ipr = (uint16_t)((mcu->ipr & 0xFF00u) | val); break;
            case 0x18: mcu->isr = (uint16_t)((mcu->isr & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x19: mcu->isr = (uint16_t)((mcu->isr & 0xFF00u) | val); break;
            case 0x1B: mcu->ivr = val; break;
            default: break;
        }
        return;
    }

    if (off >= 0x100u && off < 0x110u) {
        switch (off - 0x100u) {
            case 0x00: mcu->p_dir = (uint16_t)((mcu->p_dir & 0x00FFu) | ((uint16_t)val << 8)); break;
            case 0x01: mcu->p_dir = (uint16_t)((mcu->p_dir & 0xFF00u) | val); break;
            case 0x03: mcu->p_cr = val; break;
            case 0x05: mcu->p_sr = val; break;
            case 0x07: mcu->p_cmr = val; break;
            case 0x09: mcu->p_mr = val; break;
            case 0x0A: write_parallel_data16(mcu, (uint16_t)((mcu->p_data_out & 0x00FFu) | ((uint16_t)val << 8))); break;
            case 0x0B: write_parallel_data16(mcu, (uint16_t)((mcu->p_data_out & 0xFF00u) | val)); break;
            case 0x0D: mcu->p_pr1 = val; break;
            case 0x0F: mcu->p_pr2 = val; break;
            default: break;
        }
        return;
    }

    if (off >= 0x180u && off < 0x1B0u) {
        int ch = (int)((off - 0x180u) >> 4);
        int reg = (int)(off & 0x0Fu);
        switch (reg) {
            case 0x01: mcu->sio_mode[ch] = val; break;
            case 0x03:
                mcu->sio_cmd[ch] = val;
                if ((val & 0x10u) != 0) {
                    mcu->sio_err_irq_pending[ch] = false;
                }
                break;
            case 0x05: mcu->sio_baud[ch] = val; break;
            case 0x09:
                write_transmitter(mcu, ch, val);
                break;
            case 0x0D: mcu->sio_clock_d = val; break;
            case 0x0F: mcu->sio_clock_f = val; break;
            default: break;
        }
        return;
    }

    if (off >= 0x200u && off < 0x260u) {
        int t = (int)((off - 0x200u) >> 5);
        int reg = (int)(off & 0x1Fu);
        uint16_t cur = read_timer16(mcu, t, reg & ~1);
        uint16_t next = ((reg & 1) == 0)
            ? (uint16_t)((cur & 0x00FFu) | ((uint16_t)val << 8))
            : (uint16_t)((cur & 0xFF00u) | val);
        write_timer16(mcu, t, reg & ~1, next);
    }
}

void vl_tmp68301_write16(VlTmp68301 *mcu, uint32_t addr, uint16_t val) {
    uint32_t off = addr & 0x3FEu;

    if (off == 0x94u) { mcu->imr = val; return; }
    if (off == 0x96u) { mcu->ipr = val; return; }
    if (off == 0x98u) { mcu->isr = val; return; }
    if (off == 0x100u) { mcu->p_dir = val; return; }
    if (off == 0x10Au) { write_parallel_data16(mcu, val); return; }
    if (off >= 0x200u && off < 0x260u) {
        int t = (int)((off - 0x200u) >> 5);
        int reg = (int)(off & 0x1Eu);
        write_timer16(mcu, t, reg, val);
        return;
    }

    vl_tmp68301_write8(mcu, addr, (uint8_t)(val >> 8));
    vl_tmp68301_write8(mcu, addr + 1u, (uint8_t)(val & 0xFF));
}
