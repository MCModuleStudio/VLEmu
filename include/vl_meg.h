#ifndef VL_MEG_H
#define VL_MEG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VL_MEG_PHASER_STAGES 6
#define VL_MEG_VR_LINES      4
#define VL_MEG_ER_COUNT      15
#define VL_MEG_REV_LINES     6
#define VL_MEG_REV_REFL      4
#define VL_MEG_REV_DIFF      6

typedef struct {
    float   *buf;
    int      capacity;
    int      mask;
    int      pos;
} VlMegDelayLine;

typedef struct {
    float a1, b0, b1;
    float x1, y1;
} VlMegFirstOrder;

typedef struct {
    float b0, b1, b2, a1, a2;
    float x1, x2, y1, y2;
} VlMegBiquad;

typedef struct {
    VlMegDelayLine line;
    int   end, left, right;
    float b, pole, gain, x1, y1;
} VlMegReverbLine;

typedef struct {
    VlMegDelayLine line;
    int   delay;
    float gain;
} VlMegAllpass;

typedef enum {
    VL_MEG_MOD_OFF = 0,
    VL_MEG_MOD_CHORUS,
    VL_MEG_MOD_PHASER,
    VL_MEG_MOD_TREMOLO_PAN,
    VL_MEG_MOD_ROTARY
} VlMegModMode;

typedef struct {
    int c_base, o_base, lfo_base, lfo_group;

    VlMegFirstOrder low_shelf_l, low_shelf_r;
    VlMegBiquad     mid_eq_l, mid_eq_r;
    VlMegFirstOrder high_shelf_l, high_shelf_r;

    VlMegDelayLine  delay_l, delay_r;
    VlMegDelayLine  rot_line_l, rot_line_r;
    VlMegFirstOrder rot_split_l, rot_split_r;

    float ph_z1_l[VL_MEG_PHASER_STAGES];
    float ph_z1_r[VL_MEG_PHASER_STAGES];
    float ph_fb_l, ph_fb_r;
    float cho_fb_l, cho_fb_r;

    VlMegModMode mode;
    float lfo_phase;
    float lfo_step;
    float lfo_step_slow;
    float lfo_phase_slow;

    float base_delay_l, base_delay_r;
    float swing_l, swing_r;
    float phase_offset_r;
    bool  three_phase;
    float feedback_l, feedback_r;

    float phaser_base, phaser_span;
    float phaser_feedback;

    float am_depth_l, am_depth_r;
    float am_phase_l, am_phase_r;
    float rotary_depth;

    float out_l, out_r;
} VlMegModBlock;

typedef struct {
    int c_base;

    VlMegFirstOrder low_shelf;
    VlMegBiquad     mid_peak;
    VlMegFirstOrder high_shelf;
    VlMegBiquad     cab_lpf;
    VlMegFirstOrder dc_block;

    bool  active;
    bool  has_drive;
    bool  use_cab_lpf;
    float drive1;
    float drive2;
    float out_gain;

    float out;
} VlMegDistEqBlock;

typedef enum {
    VL_MEG_VAR_OFF = 0,
    VL_MEG_VAR_THRU,
    VL_MEG_VAR_MOD,
    VL_MEG_VAR_CROSS_DELAY,
    VL_MEG_VAR_DELAY_LCR,
    VL_MEG_VAR_ECHO,
    VL_MEG_VAR_EARLY_REF,
    VL_MEG_VAR_REVERB,
    VL_MEG_VAR_EQ2_LEFT,
    VL_MEG_VAR_WAH,
    VL_MEG_VAR_PITCH,
    VL_MEG_VAR_DYNAMICS
} VlMegVarMode;

typedef struct {
    VlMegModBlock mod;

    VlMegDelayLine  delay_l, delay_r;
    VlMegFirstOrder fb_lpf_l, fb_lpf_r;
    VlMegFirstOrder fb_hpf_l, fb_hpf_r;

    VlMegFirstOrder eq2_low;
    VlMegBiquad     eq2_mid;
    VlMegFirstOrder eq2_high;

    VlMegFirstOrder vr_hpf, vr_lpf;
    VlMegAllpass    in_ap0, in_ap1, out_ap_l, out_ap_r;
    VlMegReverbLine vr_lines[VL_MEG_VR_LINES];
    int   vr_pre_delay, vr_early_tap_l, vr_early_tap_r;
    float vr_early_l, vr_early_r, vr_late_l, vr_late_r;

    int   er_taps[VL_MEG_ER_COUNT];
    float er_gains[VL_MEG_ER_COUNT];

    VlMegBiquad wah_bp_l, wah_bp_r;
    float wah_env, wah_pos, wah_target, wah_sens, wah_q;
    bool  wah_touch;

    VlMegDelayLine pitch_line[2];
    float pitch_phase[2], pitch_step[2], pitch_feedback[2];
    float pitch_left[2], pitch_right[2];
    int   pitch_delay[2];

    VlMegFirstOrder exc_hpf_l, exc_hpf_r;
    float dyn_env;
    bool  dyn_is_gate, dyn_is_exciter;
    float dyn_threshold, dyn_ratio;

    VlMegVarMode mode;
    int   dly_l, dly_r, dly_c, dly_fb_l, dly_fb_r;
    float dly_fb_gain_l, dly_fb_gain_r, dly_center_gain;

    float out_l, out_r;
} VlMegVariationBlock;

typedef struct {
    VlMegFirstOrder hpf_l, hpf_r;
    VlMegFirstOrder lpf_l, lpf_r;
    VlMegFirstOrder shelf_l, shelf_r;
    VlMegDelayLine  input_l, input_r;
    VlMegAllpass    diffusers[VL_MEG_REV_DIFF];
    VlMegReverbLine lines[VL_MEG_REV_LINES];

    int   er_tap_l[VL_MEG_REV_REFL], er_tap_r[VL_MEG_REV_REFL];
    float er_gain_l[VL_MEG_REV_REFL], er_gain_r[VL_MEG_REV_REFL];
    int   pre_delay_l, pre_delay_r;
    float late_l, late_r, early_l, early_r;
    bool  active;

    float out_l, out_r;
} VlMegReverbBlock;

typedef struct VlMeg {
    int      reg;
    int      r1, r2, r3, r7, ra, r15;
    uint8_t  r4[256], r5[256], r8[256], r9[256], re[256], rf[256];
    uint8_t  r14[256], r16[256], r17[256], r18[256];
    int16_t  constant[256];
    int16_t  offset[256];

    bool mixer_initialized;
    bool dirty_chorus;
    bool dirty_variation;
    bool dirty_dist2;
    bool dirty_dist3;
    bool dirty_reverb;

    VlMegModBlock       chorus;
    VlMegVariationBlock variation;
    VlMegDistEqBlock    dist2;
    VlMegDistEqBlock    dist3;
    VlMegReverbBlock    reverb;

    float smooth_gain[128];
    bool  gains_seeded;
    bool  bypass;
    bool  buffers_allocated;

    float last_l;
    float last_r;
} VlMeg;

VlMeg *vl_meg_create(void);
void vl_meg_destroy(VlMeg *meg);

void vl_meg_init(VlMeg *meg);
void vl_meg_free(VlMeg *meg);
void vl_meg_reset(VlMeg *meg);
void vl_meg_write_reg(VlMeg *meg, uint32_t addr, uint8_t val);
uint8_t vl_meg_read_reg(VlMeg *meg, uint32_t addr);
void vl_meg_process(VlMeg *meg, float mono_in, float *out_l, float *out_r);
void vl_meg_process_block(VlMeg *meg, const float *mono_in, float *left_out, float *right_out, int count);
void vl_meg_set_enabled(VlMeg *meg, bool enabled);
bool vl_meg_is_enabled(const VlMeg *meg);

#ifdef __cplusplus
}
#endif

#endif
