#include "vl_dspv_core.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define T_BASE     64
#define K_BASE     96
#define REG_ZERO   104
#define REG_ONE    105
#define REG_TRASH  106
#define PARAM_BASE 128

#define DEFAULT_BLOCK_MASK 0x3fff

/* Packed slot flags */
#define F_READ          (1u << 0)
#define F_READ_DELAY    (1u << 1)
#define F_WRITE         (1u << 2)
#define F_PLUS1         (1u << 3)
#define F_AREG          4
#define F_LOAD          6
#define F_LOAD_PREVIOUS (1u << 9)
#define F_ADDRESS       (1u << 10)
#define F_ADDRESS_2     (1u << 11)
#define F_ADDRESS_15    (1u << 12)
#define F_WRITE_DATA    (1u << 13)
#define F_R_MOVE        (1u << 16)
#define F_COND          (1u << 17)
#define F_ERROR         (1u << 18)
#define F_RARE          (1u << 19)
#define F_T_SOURCE      20
#define F_T_OUTSIDE     (1u << 23)

#define F_KEPT_BY_SKIP  (F_READ | F_READ_DELAY | F_PLUS1 | (3u << F_AREG) | (7u << F_T_SOURCE) | F_T_OUTSIDE | F_COND | F_ERROR)

/* Bit positions inside word[s] */
#define W_R     0
#define W_T     7
#define W_X     14
#define W_M     23
#define W_C     32
#define W_RD    39
#define W_TD    46
#define W_SHIFT 53
#define W_WRAP  56
#define W_CLAMP 57
#define W_NEG   59
#define W_ACC   60
#define W_ABS   62
#define W_ONE   63

static const int32_t CLAMP_TAB[8] = { 0, 1, 0, 0, 2, 3, 2, 3 };

/* Scale signed samples without left-shifting negative values. */
static inline int64_t to_acc(int32_t value) {
    return (int64_t)value * 32768;
}

static inline int shift_of(int c) {
    int code = (c >> 3) & 3;
    return code == 3 ? 4 : code;
}

static inline int32_t parameter_of(const VlDspVCore *c, int64_t glide) {
    int32_t p = (int32_t)((glide + 0x8000LL) >> 16);
    int sh = c->frac - 15;
    return (int32_t)((uint32_t)p << sh);
}

static inline int32_t sat_reg(const VlDspVCore *c, int64_t v) {
    if (v > c->max_val) return c->max_val;
    if (v < c->min_val) return c->min_val;
    return (int32_t)v;
}

static inline int32_t cut_bits(const VlDspVCore *c, int32_t v, int bits) {
    int drop = c->frac + 1 - bits;
    return drop <= 0 ? v : (int32_t)((uint32_t)(v >> drop) << drop);
}

static inline int64_t abs64_safe(int64_t x) {
    if (x >= 0) return x;
    return x == INT64_MIN ? INT64_MAX : -x;
}

static void update_rates(VlDspVCore *c) {
    for (int g = 1; g < 8; g++) {
        int i = c->rates[g == 3 ? 7 : g];
        double x = (i < 64) ? ldexp(1.0 - (i % 4) / 8.0, -(2 + i / 4)) : (1.0 - ldexp(1.0, -15));
        c->rate[g] = (int64_t)(x * ldexp(1.0, 31));
    }
}

static void clear_execution_state(VlDspVCore *c) {
    memset(c->regs, 0, sizeof(c->regs[0]) * REG_ZERO);
    c->regs[REG_ZERO] = 0;
    c->regs[REG_ONE] = 1 << 15;
    c->regs[REG_TRASH] = 0;
    memset(c->areg, 0, sizeof(c->areg));
    memset(c->serial_first, 0, sizeof(c->serial_first));
    memset(c->serial_second, 0, sizeof(c->serial_second));
    memset(c->serial_next, 0, sizeof(c->serial_next));
    memset(c->err, 0, sizeof(c->err));
    c->arriving = 0;
    memset(c->host_flag, 0, sizeof(c->host_flag));
    c->acc = 0;
    c->position = 0;
    c->mem_latch = 0;
    c->write_data = 0;
    c->output = 0;
    c->meter_value = 0;
    c->prev_r = 0;
    c->prev_t = 0;
    c->skip_to = 0;
    c->time = 0;
    c->flag = false;
    c->zero_flag = false;
    c->write_address = -1;
    c->noise = 1u;
    c->block_mask = DEFAULT_BLOCK_MASK;
}

static void pack_slot(VlDspVCore *c, int s) {
    int cv = c->ctl[s];
    int o = c->op[s];
    int32_t h = c->hi[s];
    int l = c->low[s];
    bool mk = (o & 2) != 0;
    int param = PARAM_BASE + s;
    int r = c->ra[s];
    int t = T_BASE + c->tb[s];
    int latch = K_BASE + c->kn[s];

    int mode = (o >> 3) & 3;
    int x = (mode == 0) ? REG_ZERO : (mode == 1) ? (mk ? latch : param) : ((o & 1) != 0 ? t : r);
    int m = (mode & 1) != 0 ? REG_ONE : (mk ? latch : param);
    int addend = (o & 0x40) == 0 ? REG_ZERO : ((o & 0x20) != 0 ? t : r);
    int accumulator = (o & 0xc0) != 0 ? 0 : ((o & 0x20) != 0 ? 2 : 1);
    int shift = shift_of(cv);
    int limit = (cv >> 5) & 7;
    int function = cv & 7;
    if (c->control[s]) {
        x = REG_ZERO;
        addend = REG_ZERO;
        accumulator = 1;
        shift = 0;
        limit = 0;
        function = 0;
    }
    int r_dest = (int)(((uint32_t)h >> 21) & 63u);
    int t_source = (l >> 12) & 7;
    int t_dest = t_source > 1 ? T_BASE + (int)(((uint32_t)h >> 15) & 31u) : REG_TRASH;

    c->word[s] = ((uint64_t)r << W_R)
               | ((uint64_t)t << W_T)
               | ((uint64_t)x << W_X)
               | ((uint64_t)m << W_M)
               | ((uint64_t)addend << W_C)
               | ((uint64_t)(r_dest != 0 ? r_dest : REG_TRASH) << W_RD)
               | ((uint64_t)t_dest << W_TD)
               | ((uint64_t)shift << W_SHIFT)
               | ((uint64_t)((limit & 2) != 0 ? 1 : 0) << W_WRAP)
               | ((uint64_t)CLAMP_TAB[limit] << W_CLAMP)
               | ((uint64_t)(function == 1 ? 1 : 0) << W_NEG)
               | ((uint64_t)accumulator << W_ACC)
               | ((uint64_t)(function == 2 ? 1 : 0) << W_ABS)
               | ((uint64_t)(mode & 1) << W_ONE);

    uint32_t f = ((uint32_t)((l >> 6) & 3) << F_AREG)
               | (((uint32_t)h >> 28) & 7u) << F_LOAD
               | ((uint32_t)t_source << F_T_SOURCE);
    f |= (l & 0x800) != 0 ? F_READ : ((l & 0x400) != 0 ? F_WRITE : 0u);
    f |= (l & 0x100) == 0 ? F_READ_DELAY : 0u;
    f |= (l & 0xc00) == 0xc00 ? F_PLUS1 : 0u;
    f |= ((uint32_t)h & 0x08000000u) != 0 ? F_LOAD_PREVIOUS : 0u;
    f |= (t_source > 1 && t_source < 6) ? F_T_OUTSIDE : 0u;
    f |= ((uint32_t)h & 0x00100000u) != 0 ? F_R_MOVE : 0u;
    f |= ((o & 4) != 0 && !c->control[s]) ? F_COND : 0u;
    f |= (function >= 5) ? F_ERROR : 0u;

    int tgt = (l >> 3) & 7;
    if (tgt >= 6) {
        f |= F_ADDRESS | (tgt == 7 ? F_ADDRESS_2 : 0u) | ((l & 6) != 2 ? F_ADDRESS_15 : 0u);
    } else if (tgt == 2 || tgt == 3) {
        f |= F_WRITE_DATA;
    } else if (tgt != 0) {
        f |= F_RARE;
    }
    if ((l & 1) != 0 || c->control[s]) {
        f |= F_RARE;
    }
    c->flags[s] = f;
}

static void decode_slot(VlDspVCore *c, int s) {
    uint64_t o = c->program[0][s];
    uint64_t p = c->program[1][s];
    uint32_t l = (uint32_t)o;
    int32_t h = (int32_t)(o >> 32);

    c->ctl[s] = (uint8_t)(l >> 24);
    c->op[s] = (uint8_t)((l >> 16) & 255u);
    c->ra[s] = (uint8_t)((l >> 7) & 63u);
    c->kn[s] = (uint8_t)((l >> 13) & 7u);
    c->tb[s] = (uint8_t)(l & 31u);
    c->hi[s] = h;
    c->low[s] = h & 0xffff;
    c->control[s] = (h < 0);
    c->base[s] = (uint16_t)((p >> 48) & 0xffffu);
    int g = (int)((p >> 32) & 7u);
    c->group[s] = (uint8_t)g;
    c->smooth_count = -1;
    c->target[s] = (int64_t)(int16_t)((p >> 16) & 0xffffu) * 65536;
    if (g == 0) {
        c->current[s] = c->target[s];
    }
    c->regs[PARAM_BASE + s] = parameter_of(c, c->current[s]);

    pack_slot(c, s);
}

static void start_program(VlDspVCore *c) {
    clear_execution_state(c);
    update_rates(c);
    c->output_slot = -1;
    for (int s = 0; s < VL_DSPV_SLOTS; s++) {
        if (c->control[s]) continue;
        if ((c->op[s] & 0x7f) == 0x11) {
            c->output_slot = s;
        }
    }
    c->running = true;
}

static inline void write_memory(VlDspVCore *c, int32_t address, int32_t value) {
    if (address >= 0 && address < c->memory_len) {
        c->memory[address] = value;
    }
}

static inline int32_t calc_address(const VlDspVCore *c, int s, bool delay_line, int32_t index) {
    int32_t start = c->base[s];
    int32_t bank = (c->base[(s - 1) & 255] & 1) << 16;
    int32_t bm = c->block_mask;
    int32_t within = delay_line
        ? ((start & ~bm) | ((start + c->position + index) & bm))
        : (start + index);
    return (bank | (within & 0xffff)) & (c->memory_len - 1);
}

static inline void select_delay_blocks(VlDspVCore *c, int32_t operand) {
    int32_t value = operand >> (c->frac - 15);
    c->block_mask = ((~value & 0xfff) << 4) | 15;
}

static inline void step_noise(VlDspVCore *c) {
    uint32_t n = c->noise;
    n ^= n << 13;
    n ^= n >> 17;
    n ^= n << 5;
    c->noise = n;
}

static void glide_parameters(VlDspVCore *c) {
    if (c->smooth_count < 0) {
        int cnt = 0;
        for (int s = 0; s < VL_DSPV_SLOTS; s++) {
            if (c->group[s] != 0) {
                c->smooth_slots[cnt++] = s;
            }
        }
        c->smooth_count = cnt;
    }
    for (int i = 0; i < c->smooth_count; i++) {
        int s = c->smooth_slots[i];
        int64_t cur = c->current[s];
        int64_t to = c->target[s];
        if (cur != to) {
            cur += ((to - cur) * c->rate[c->group[s]]) >> 31;
            c->current[s] = cur;
            c->regs[PARAM_BASE + s] = parameter_of(c, cur);
        }
    }
}

static inline int64_t slot_product(const VlDspVCore *c, int s, bool from_latch, int32_t rv, int32_t tv) {
    int32_t mult = c->regs[from_latch ? (K_BASE + c->kn[s]) : (PARAM_BASE + s)];
    int o = c->op[s];
    int32_t x = (o & 1) != 0 ? tv : rv;
    switch ((o >> 3) & 3) {
    case 0: return 0;
    case 1: return to_acc(mult);
    case 2: return ((int64_t)mult * (int64_t)x) >> (c->frac - 15);
    default: return to_acc(x);
    }
}

static inline int32_t outside_source(const VlDspVCore *c, int s, int source) {
    switch (source) {
    case 2:
    case 3:
        return (s < 128 ? c->serial_second : c->serial_first)[source - 2];
    case 5:
        return ((int32_t)c->noise) >> (31 - c->frac);
    default:
        return 0;
    }
}

static inline int64_t feedback_error(VlDspVCore *c, int s, int64_t result) {
    int64_t exact = result + c->err[s];
    int64_t cut = exact & ~INT64_C(0x7fff);
    if (cut > c->acc_max || cut < c->acc_min) {
        c->err[s] = 0;
        return cut > c->acc_max ? c->acc_max : c->acc_min;
    }
    c->err[s] = exact - cut;
    return cut;
}

static int32_t control_jump(VlDspVCore *c, int s, int32_t skip) {
    int o = c->op[s];
    int number = ((c->ctl[s] & 3) << 1) | ((o >> 7) & 1);
    bool taken = false;
    switch (o & 0x7f) {
    case 0x21:
    case 0x31:
        c->host_flag[number & 7] = (o & 0x10) != 0;
        taken = false;
        break;
    case 0x40: taken = !c->host_flag[number & 7]; break;
    case 0x50: taken = c->host_flag[number & 7]; break;
    case 0x61: taken = true; break;
    case 0x62: taken = !c->zero_flag; break;
    case 0x63: taken = c->zero_flag; break;
    case 0x64: taken = !c->flag && !c->zero_flag; break;
    case 0x68: taken = c->flag; break;
    default: taken = false; break;
    }
    return taken ? (int32_t)((c->program[0][s] >> 8) & 0xffu) : skip;
}

static inline int32_t rare_codes(VlDspVCore *c, int s, int32_t previous, bool negative, int32_t skip) {
    switch ((c->low[s] >> 3) & 7) {
    case 1: c->meter_value = previous; break;
    case 4: select_delay_blocks(c, previous); break;
    case 5: c->position = previous >> (c->frac - 15); break;
    default: break;
    }
    if ((c->low[s] & 1) != 0) {
        c->flag = negative;
        c->zero_flag = (previous == 0);
    }
    return c->control[s] ? control_jump(c, s, skip) : skip;
}

bool vl_dspv_core_init(VlDspVCore *c, int fraction, int memory_words, int read_delay) {
    if (!c) return false;
    if (read_delay < 1 || read_delay > 15) return false;
    if (memory_words < 0x4000 || (memory_words & (memory_words - 1)) != 0) return false;
    if (fraction < 15 || fraction > 31) return false;

    memset(c, 0, sizeof(*c));
    c->memory = (int32_t *)calloc((size_t)memory_words, sizeof(int32_t));
    if (!c->memory) return false;

    uint32_t sign_bit = 1u << fraction;
    c->frac = fraction;
    c->max_val = (int32_t)(sign_bit - 1u);
    c->min_val = (int32_t)(0u - sign_bit);
    c->acc_max = to_acc(c->max_val);
    c->acc_min = to_acc(c->min_val);
    c->read_delay = read_delay;
    c->latch_bits = 16;
    c->delay_bits = (fraction + 1 < 24) ? (fraction + 1) : 24;
    c->memory_len = memory_words;
    c->block_mask = DEFAULT_BLOCK_MASK;
    c->write_address = -1;
    c->output_slot = -1;
    c->halted = true;
    c->running = false;
    c->noise = 1u;
    c->smooth_count = -1;

    c->clamp_low[0] = INT64_MIN;
    c->clamp_low[1] = c->acc_min;
    c->clamp_low[2] = 0;
    c->clamp_low[3] = c->acc_min;

    c->clamp_high[0] = INT64_MAX;
    c->clamp_high[1] = c->acc_max;
    c->clamp_high[2] = c->acc_max;
    c->clamp_high[3] = c->acc_max;

    c->regs[REG_ONE] = 1 << 15;
    for (int s = 0; s < VL_DSPV_SLOTS; s++) {
        decode_slot(c, s);
    }
    update_rates(c);
    return true;
}

bool vl_dspv_core_init_default(VlDspVCore *c, int memory_words, int read_delay) {
    return vl_dspv_core_init(c, 31, memory_words, read_delay);
}

void vl_dspv_core_free(VlDspVCore *c) {
    if (!c) return;
    free(c->memory);
    c->memory = NULL;
    c->memory_len = 0;
}

void vl_dspv_core_reset(VlDspVCore *c) {
    if (!c) return;
    memset(c->program, 0, sizeof(c->program));
    memset(c->buffer, 0, sizeof(c->buffer));
    if (c->memory && c->memory_len > 0) {
        memset(c->memory, 0, (size_t)c->memory_len * sizeof(int32_t));
    }
    memset(c->rates, 0, sizeof(c->rates));
    memset(c->internal_regs, 0, sizeof(c->internal_regs));
    memset(c->current, 0, sizeof(c->current));
    memset(c->target, 0, sizeof(c->target));
    for (int s = 0; s < VL_DSPV_SLOTS; s++) {
        decode_slot(c, s);
    }
    clear_execution_state(c);
    c->internal_reg_index = 0;
    c->mode_reg = 0;
    c->pointer = 0;
    c->fill_length = 0;
    c->output_slot = -1;
    c->running = false;
    c->halted = true;
    update_rates(c);
}

void vl_dspv_core_write(VlDspVCore *c, int offset, uint32_t v) {
    v &= 0xffffu;
    if (offset >= 0x40 && offset < 0x80) {
        c->buffer[(offset - 0x40) >> 1] = (uint16_t)v;
        return;
    }
    switch (offset) {
    case 0x00:
        if (v == 0) {
            c->halted = false;
            start_program(c);
        } else {
            c->halted = true;
            c->running = false;
        }
        break;
    case 0x06: {
        int slot = (int)(v >> 13);
        int count = (int)((v >> 8) & 31u);
        if (count == 0) count = 32;
        int bank = slot >> 2;
        int lane = slot & 3;
        int shift = 16 * lane;
        if (bank >= 2) break;
        uint64_t keep = ~(0xffffULL << shift);
        for (int i = 0; i < count; i++) {
            int index = (int)((v + (uint32_t)i) & 255u);
            c->program[bank][index] = (c->program[bank][index] & keep) | ((uint64_t)c->buffer[i] << shift);
            decode_slot(c, index);
        }
        break;
    }
    case 0x08:
        c->mode_reg = (uint16_t)v;
        break;
    case 0x0a:
        c->internal_reg_index = (int)(v & 31u);
        break;
    case 0x0c:
        c->internal_regs[c->internal_reg_index & 31] = (uint16_t)v;
        break;
    case 0x12: case 0x14: case 0x16: case 0x18:
    case 0x1a: case 0x1c: case 0x1e:
        c->rates[(offset - 0x10) >> 1] = (uint16_t)v;
        update_rates(c);
        break;
    case 0x20:
        c->pointer = (c->pointer & 0xffff) | (int32_t)(v << 16);
        break;
    case 0x22:
        c->pointer = (int32_t)((uint32_t)c->pointer & 0xffff0000u) | (int32_t)v;
        break;
    case 0x24:
        write_memory(c, c->pointer, (int32_t)((uint32_t)(int32_t)(int16_t)v << (c->frac - 15)));
        c->pointer++;
        break;
    case 0x28:
        c->fill_length = (int32_t)v;
        break;
    case 0x2a: {
        int32_t count = c->fill_length << 4;
        for (int32_t i = 0; i < count; i++) {
            write_memory(c, c->pointer + i, 0);
        }
        c->pointer += count;
        break;
    }
    case 0x30:
    case 0x32:
        if (v >= 1 && v <= 3) {
            c->host_flag[v - 1] = (offset == 0x32);
        }
        break;
    default:
        break;
    }
}

bool vl_dspv_core_is_running(const VlDspVCore *c) { return c->running; }
bool vl_dspv_core_is_halted(const VlDspVCore *c) { return c->halted; }
uint16_t vl_dspv_core_get_mode_reg(const VlDspVCore *c) { return c->mode_reg; }
uint16_t vl_dspv_core_get_internal_reg(const VlDspVCore *c, int index) { return c->internal_regs[index & 31]; }
uint16_t vl_dspv_core_get_rate_reg(const VlDspVCore *c, int group_index) {
    return (group_index >= 1 && group_index < 8) ? c->rates[group_index] : 0;
}
uint16_t vl_dspv_core_get_staging_word(const VlDspVCore *c, int index) { return c->buffer[index & 31]; }

void vl_dspv_core_set_serial_input(VlDspVCore *c, int pin, int32_t first, int32_t second) {
    int p = pin & 1;
    c->serial_first[p] = sat_reg(c, first);
    c->serial_second[p] = c->serial_next[p];
    c->serial_next[p] = sat_reg(c, second);
}

int32_t vl_dspv_core_get_t(const VlDspVCore *c, int t_reg) { return c->regs[T_BASE + (t_reg & 31)]; }
int32_t vl_dspv_core_get_r(const VlDspVCore *c, int r_reg) { return c->regs[r_reg & 63]; }
int32_t vl_dspv_core_get_output(const VlDspVCore *c) { return c->output; }
int32_t vl_dspv_core_get_output_slot(const VlDspVCore *c) { return c->output_slot; }
int32_t vl_dspv_core_get_meter_value(const VlDspVCore *c) { return c->meter_value; }
int32_t vl_dspv_core_get_meter_high(const VlDspVCore *c) { return (c->meter_value >> (c->frac - 15)) & 0xffff; }
int32_t vl_dspv_core_get_meter_low(const VlDspVCore *c) {
    int sh = c->frac - 15;
    int64_t val = to_acc(c->meter_value) >> sh;
    return (int32_t)val & 0x7fff;
}

int32_t vl_dspv_core_sample(VlDspVCore *c) {
    if (!c->running) return 0;

    glide_parameters(c);
    step_noise(c);

    int32_t *file = c->regs;
    const uint32_t *slot_flags = c->flags;
    int32_t *memory = c->memory;
    int32_t *arrived = c->arrival;
    const uint64_t *words = c->word;
    const int64_t *low_tab = c->clamp_low;
    const int64_t *high_tab = c->clamp_high;

    const int f = c->frac;
    const int32_t max_v = c->max_val;
    const int register_drop = 31 - f;
    const int wrap_shift = 64 - f - 16;
    const int out_slot = c->output_slot;
    const int latch_drop = (f + 1 - c->latch_bits > 0) ? (f + 1 - c->latch_bits) : 0;
    const int delay_drop = (f + 1 - c->delay_bits > 0) ? (f + 1 - c->delay_bits) : 0;
    const int r_delay = c->read_delay;

    int64_t sum = c->acc;
    uint32_t now = c->time;
    uint32_t pending = c->arriving;
    int32_t latch = c->mem_latch;
    int32_t data = c->write_data;
    int32_t address = c->write_address;
    int32_t last_r = c->prev_r;
    int32_t last_t = c->prev_t;
    int32_t skip = 0;

    for (int s = 0; s < VL_DSPV_SLOTS; s++, now++) {
        int at = now & 15;
        if (((pending >> at) & 1u) != 0) {
            latch = arrived[at];
            pending &= ~(1u << at);
        }
        uint64_t w = words[s];
        uint32_t fl = slot_flags[s];
        if (s < skip) {
            w = (w & ~(127ULL << W_RD)) | ((uint64_t)REG_TRASH << W_RD);
            if ((fl & F_T_OUTSIDE) == 0) {
                w = (w & ~(127ULL << W_TD)) | ((uint64_t)REG_TRASH << W_TD);
            }
            fl &= F_KEPT_BY_SKIP;
        }
        int32_t rv = file[w & 127u];
        int32_t tv = file[(w >> W_T) & 127u];
        if (s == out_slot) {
            c->output = tv;
        }
        int32_t previous = ((int32_t)((uint32_t)(int32_t)(sum >> 15) << register_drop)) >> register_drop;

        int64_t prod = ((int64_t)file[(w >> W_M) & 511u] * (int64_t)file[(w >> W_X) & 511u])
                     >> ((f - 15) & ~(int)((int64_t)w >> W_ONE));
        if ((fl & F_COND) != 0 && c->flag) {
            prod = slot_product(c, s, (c->op[s] & 2) == 0, rv, tv);
        }
        int source = (int)((w >> W_ACC) & 3u);
        int64_t addend = to_acc(file[(w >> W_C) & 127u])
                       + (int64_t)((uint64_t)(-(int64_t)(source & 1)) & (uint64_t)sum)
                       + (int64_t)((uint64_t)(-(int64_t)(source >> 1)) & (uint64_t)(sum >> 15));
        uint64_t negate = (uint64_t)(-(int64_t)((w >> W_NEG) & 1u))
                        ^ ((uint64_t)(-(int64_t)((w >> W_ABS) & 1u)) & (uint64_t)(addend >> 63));
        int64_t base_add = (int64_t)((uint64_t)addend ^ negate) - (int64_t)negate;
        int sh = (int)((w >> W_SHIFT) & 7u);
        int64_t result = (int64_t)(((uint64_t)base_add + (uint64_t)prod) << sh);
        int wrap = (-(int)((w >> W_WRAP) & 1u)) & wrap_shift;
        int clamp_mode = (int)((w >> W_CLAMP) & 3u);
        if (wrap != 0) {
            result = (int64_t)((uint64_t)result << wrap) >> wrap;
        }
        if (clamp_mode == 3) {
            result = abs64_safe(result);
        }
        if (result < low_tab[clamp_mode]) result = low_tab[clamp_mode];
        if (result > high_tab[clamp_mode]) result = high_tab[clamp_mode];
        if ((fl & F_ERROR) != 0) {
            result = feedback_error(c, s, result);
        }

        file[(w >> W_RD) & 127u] = (fl & F_R_MOVE) != 0 ? last_r : previous;
        int t_source = (int)((fl >> F_T_SOURCE) & 7u);
        int32_t t_val;
        if (t_source == 6) t_val = previous;
        else if (t_source == 4) t_val = latch;
        else if (t_source == 7) t_val = last_t;
        else t_val = outside_source(c, s, t_source);
        file[(w >> W_TD) & 127u] = t_val;

        int load = (int)((fl >> F_LOAD) & 7u);
        if (load != 0) {
            int32_t val;
            if ((fl & F_LOAD_PREVIOUS) == 0) {
                val = file[PARAM_BASE + s];
            } else if ((fl & F_ADDRESS) == 0) {
                val = previous;
            } else {
                val = (int32_t)((uint32_t)previous << ((fl & F_ADDRESS_15) != 0 ? 15 : 11)) & max_v;
            }
            file[K_BASE + load] = (int32_t)((uint32_t)(val >> latch_drop) << latch_drop);
        }

        int32_t write_addr = address;
        address = -1;
        if ((fl & (F_READ | F_WRITE)) != 0) {
            int32_t tgt = calc_address(c, s, (fl & F_READ_DELAY) != 0,
                                       c->areg[(fl >> F_AREG) & 3u] + (int32_t)((fl >> 3) & 1u));
            if ((fl & F_READ) != 0) {
                int arr_idx = (now + r_delay) & 15;
                arrived[arr_idx] = memory[tgt];
                pending |= 1u << arr_idx;
            } else {
                address = tgt;
            }
        }
        if ((fl & F_ADDRESS) != 0) {
            c->areg[(fl & F_ADDRESS_2) != 0 ? 2 : 1] = previous >> (f - ((fl & F_ADDRESS_15) != 0 ? 15 : 11));
        } else if ((fl & F_WRITE_DATA) != 0) {
            data = previous;
        }
        if (write_addr >= 0) {
            memory[write_addr] = (int32_t)((uint32_t)(data >> delay_drop) << delay_drop);
        }
        if ((fl & F_RARE) != 0) {
            skip = rare_codes(c, s, previous, sum < 0, skip);
        }
        last_r = rv;
        last_t = tv;
        sum = result;
    }

    c->acc = sum;
    c->time = now;
    c->arriving = pending;
    c->mem_latch = latch;
    c->write_data = data;
    c->write_address = address;
    c->prev_r = last_r;
    c->prev_t = last_t;
    return c->output;
}

void vl_dspv_core_step(VlDspVCore *c, int s) {
    s &= 255;
    if (s == 0) {
        c->skip_to = 0;
        glide_parameters(c);
        step_noise(c);
    }
    int at = c->time & 15;
    if (((c->arriving >> at) & 1u) != 0) {
        c->mem_latch = c->arrival[at];
        c->arriving &= ~(1u << at);
    }
    int o = c->op[s];
    int cv = c->ctl[s];
    int32_t h = c->hi[s];
    int l = c->low[s];
    int32_t rv = c->regs[c->ra[s]];
    int32_t tv = c->regs[T_BASE + c->tb[s]];
    int32_t param = parameter_of(c, c->current[s]);
    int register_drop = 31 - c->frac;
    int32_t previous = ((int32_t)((uint32_t)(int32_t)(c->acc >> 15) << register_drop)) >> register_drop;
    if (s == c->output_slot) {
        c->output = tv;
    }

    int64_t result = c->acc;
    if (!c->control[s]) {
        bool use_latch = ((o & 2) != 0) != (((o & 4) != 0) && c->flag);
        int64_t prod = slot_product(c, s, use_latch, rv, tv);
        int64_t addend;
        if ((o & 0x40) != 0) {
            addend = to_acc((o & 0x20) != 0 ? tv : rv);
        } else if ((o & 0x80) != 0) {
            addend = 0;
        } else if ((o & 0x20) != 0) {
            addend = c->acc >> 15;
        } else {
            addend = c->acc;
        }
        int function = cv & 7;
        if (function == 2) addend = abs64_safe(addend);
        else if (function == 1) addend = -addend;

        result = (int64_t)(((uint64_t)addend + (uint64_t)prod) << shift_of(cv));
        if ((cv & 0x40) != 0) {
            int wrap_shift = 64 - c->frac - 16;
            result = (int64_t)((uint64_t)result << wrap_shift) >> wrap_shift;
        }
        bool limit = (cv & 0x20) != 0;
        bool positive = (cv & 0x80) != 0;
        if (positive && limit) {
            int64_t a = abs64_safe(result);
            result = a < c->acc_max ? a : c->acc_max;
        } else if (positive) {
            if (result < 0) result = 0;
            else if (result > c->acc_max) result = c->acc_max;
        } else if (limit && (cv & 0x40) == 0) {
            if (result < c->acc_min) result = c->acc_min;
            else if (result > c->acc_max) result = c->acc_max;
        }
        if (function >= 5) {
            result = feedback_error(c, s, result);
        }
    }

    bool skipped = (s < c->skip_to);
    int r_dest = (int)(((uint32_t)h >> 21) & 63u);
    int t_dest = T_BASE + (int)(((uint32_t)h >> 15) & 31u);
    int t_source = (l >> 12) & 7;
    int load = (int)(((uint32_t)h >> 28) & 7u);
    if (r_dest != 0 && !skipped) {
        c->regs[r_dest] = ((uint32_t)h & 0x00100000u) != 0 ? c->prev_r : previous;
    }
    switch (t_source) {
    case 0:
    case 1:
        break;
    case 4:
        c->regs[t_dest] = c->mem_latch;
        break;
    case 6:
    case 7:
        if (!skipped) c->regs[t_dest] = (t_source == 7) ? c->prev_t : previous;
        break;
    default:
        c->regs[t_dest] = outside_source(c, s, t_source);
        break;
    }
    int tgt = (l >> 3) & 7;
    int scale = ((l & 6) == 2) ? 11 : 15;
    if (load != 0 && !skipped) {
        int32_t val;
        if (((uint32_t)h & 0x08000000u) == 0) {
            val = param;
        } else if (tgt >= 6) {
            val = (int32_t)((uint32_t)previous << scale) & c->max_val;
        } else {
            val = previous;
        }
        c->regs[K_BASE + load] = cut_bits(c, val, c->latch_bits);
    }

    int32_t pending_write = c->write_address;
    c->write_address = -1;
    int access = (l >> 10) & 3;
    if (access != 0) {
        int32_t place = calc_address(c, s, (l & 0x100) == 0,
                                     c->areg[(l >> 6) & 3] + (access == 3 ? 1 : 0));
        if (access > 1) {
            int arr_idx = (c->time + c->read_delay) & 15;
            c->arrival[arr_idx] = c->memory[place];
            c->arriving |= 1u << arr_idx;
        } else if (!skipped) {
            c->write_address = place;
        }
    }
    if (!skipped) {
        if (tgt >= 6) {
            c->areg[tgt - 5] = previous >> (c->frac - scale);
        } else if (tgt == 2 || tgt == 3) {
            c->write_data = previous;
        }
        c->skip_to = rare_codes(c, s, previous, c->acc < 0, c->skip_to);
    }
    if (pending_write >= 0) {
        c->memory[pending_write] = cut_bits(c, c->write_data, c->delay_bits);
    }

    c->prev_r = rv;
    c->prev_t = tv;
    c->acc = result;
    c->time++;
}
