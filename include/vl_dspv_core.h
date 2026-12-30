#ifndef VL_DSPV_CORE_H
#define VL_DSPV_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_DSPV_SLOTS 256
#define VL_DSPV_MEMORY_32K 0x8000
#define VL_DSPV_MEMORY_128K 0x20000
#define VL_DSPV_READ_DELAY_24_BITS 7
#define VL_DSPV_READ_DELAY_8_BITS 10

typedef struct VlDspVCore {
    int32_t frac;
    int32_t max_val;
    int32_t min_val;
    int32_t read_delay;
    int64_t acc_max;
    int64_t acc_min;
    int32_t latch_bits;
    int32_t delay_bits;
    int32_t memory_len;

    /* unified operand register file:
     * 0..63   = R0..63
     * 64..95  = T0..31
     * 96..103 = K0..7
     * 104     = ZERO
     * 105     = ONE (1 << 15)
     * 106     = TRASH
     * 128..383 = PARAM_BASE + slot
     */
    int32_t regs[512];

    uint64_t program[2][VL_DSPV_SLOTS];
    uint16_t buffer[32];
    uint16_t rates[8];
    uint16_t internal_regs[32];
    int32_t internal_reg_index;
    uint16_t mode_reg;
    int32_t pointer;
    int32_t fill_length;
    bool running;
    bool halted;

    int32_t areg[4];
    int32_t *memory;
    int64_t err[VL_DSPV_SLOTS];
    int64_t acc;
    int32_t position;
    int32_t mem_latch;
    int32_t write_data;
    int32_t output;
    int32_t meter_value;
    bool flag;
    bool zero_flag;
    int32_t block_mask;
    int32_t serial_first[2];
    int32_t serial_second[2];
    int32_t serial_next[2];
    bool host_flag[8];
    int32_t arrival[16];
    uint32_t arriving;
    uint32_t time;
    int32_t write_address;
    int32_t skip_to;
    int32_t prev_r;
    int32_t prev_t;
    uint32_t noise;

    /* smoothed parameters, Q31 */
    int64_t current[VL_DSPV_SLOTS];
    int64_t target[VL_DSPV_SLOTS];
    int64_t rate[8];

    uint8_t ctl[VL_DSPV_SLOTS];
    uint8_t op[VL_DSPV_SLOTS];
    uint8_t ra[VL_DSPV_SLOTS];
    uint8_t kn[VL_DSPV_SLOTS];
    uint8_t tb[VL_DSPV_SLOTS];
    int32_t hi[VL_DSPV_SLOTS];
    int32_t low[VL_DSPV_SLOTS];
    uint16_t base[VL_DSPV_SLOTS];
    uint8_t group[VL_DSPV_SLOTS];
    bool control[VL_DSPV_SLOTS];
    int32_t output_slot;

    uint64_t word[VL_DSPV_SLOTS];
    uint32_t flags[VL_DSPV_SLOTS];
    int64_t clamp_low[4];
    int64_t clamp_high[4];
    int32_t smooth_slots[VL_DSPV_SLOTS];
    int32_t smooth_count;
} VlDspVCore;

bool vl_dspv_core_init(VlDspVCore *c, int fraction, int memory_words, int read_delay);
bool vl_dspv_core_init_default(VlDspVCore *c, int memory_words, int read_delay);
void vl_dspv_core_free(VlDspVCore *c);
void vl_dspv_core_reset(VlDspVCore *c);

void vl_dspv_core_write(VlDspVCore *c, int offset, uint32_t v);
bool vl_dspv_core_is_running(const VlDspVCore *c);
bool vl_dspv_core_is_halted(const VlDspVCore *c);
uint16_t vl_dspv_core_get_mode_reg(const VlDspVCore *c);
uint16_t vl_dspv_core_get_internal_reg(const VlDspVCore *c, int index);
uint16_t vl_dspv_core_get_rate_reg(const VlDspVCore *c, int group_index);
uint16_t vl_dspv_core_get_staging_word(const VlDspVCore *c, int index);

void vl_dspv_core_set_serial_input(VlDspVCore *c, int pin, int32_t first, int32_t second);
int32_t vl_dspv_core_get_t(const VlDspVCore *c, int t_reg);
int32_t vl_dspv_core_get_r(const VlDspVCore *c, int r_reg);
int32_t vl_dspv_core_get_output(const VlDspVCore *c);
int32_t vl_dspv_core_get_output_slot(const VlDspVCore *c);
int32_t vl_dspv_core_get_meter_value(const VlDspVCore *c);
int32_t vl_dspv_core_get_meter_high(const VlDspVCore *c);
int32_t vl_dspv_core_get_meter_low(const VlDspVCore *c);

int32_t vl_dspv_core_sample(VlDspVCore *c);
void vl_dspv_core_step(VlDspVCore *c, int slot);

#ifdef __cplusplus
}
#endif

#endif
