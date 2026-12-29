#include "vl_meg.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MEG_SAMPLE_RATE  44100.0f
#define MEG_Q14          (1.0f / 16384.0f)
#define MEG_Q13          (1.0f / 8192.0f)
#define MEG_Q15          (1.0f / 32768.0f)
#define MEG_Q11          (1.0f / 2048.0f)
#define MEG_TWO_PI       6.2831853071795864769f
#define MEG_PI           3.14159265358979323846f
#define MEG_SINE_SIZE    1024
#define MEG_PROGRAM_GAIN 2.0f
#define MEG_GAIN_SMOOTH  0.02f
#define MEG_REVERB_GAIN  0.9f
#define MEG_ER_GAIN      0.65f
#define MEG_PITCH_WINDOW 768
#define MEG_SQRT2        1.41421356f

static float g_atten[256];
static float g_sine_tab[MEG_SINE_SIZE + 1];
static bool  g_tables_ready = false;

static void meg_init_tables(void) {
    if (g_tables_ready)
        return;
    for (int i = 0; i < 256; i++) {
        g_atten[i] = (i >= 0xf8) ? 0.0f : (float)pow(2.0, -i / 16.0);
    }
    for (int i = 0; i <= MEG_SINE_SIZE; i++) {
        g_sine_tab[i] = (float)sin((double)MEG_TWO_PI * (double)i / (double)MEG_SINE_SIZE);
    }
    g_tables_ready = true;
}

static inline float meg_atten(uint8_t raw) {
    return g_atten[raw];
}

static inline int meg_lfo_rate(int code) {
    return code < 128 ? code : 128 + (code - 128) * 8;
}

static inline float meg_lfo_hz(int code) {
    return (float)meg_lfo_rate(code) * (MEG_SAMPLE_RATE / 524288.0f);
}

static inline float meg_clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float meg_sanitize(float v) {
    if (!isfinite(v))
        return 0.0f;
    return fabsf(v) < 1e-24f ? 0.0f : v;
}

static inline float meg_fast_tanh(float x) {
    if (x <= -3.0f) return -1.0f;
    if (x >=  3.0f) return  1.0f;
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static inline float meg_sine(float phase) {
    if (!isfinite(phase))
        return 0.0f;
    phase -= floorf(phase);
    if (phase >= 1.0f || phase < 0.0f)
        phase = 0.0f;
    float x = phase * (float)MEG_SINE_SIZE;
    int i = (int)x;
    float f = x - (float)i;
    return g_sine_tab[i] * (1.0f - f) + g_sine_tab[i + 1] * f;
}

static inline int meg_length_or(int raw, int min_v, int max_v, int fallback) {
    int v = raw & 0xffff;
    return (v < min_v || v > max_v) ? fallback : v;
}

static inline int meg_clamp_delay(int raw, int min_v, int max_v, int fallback) {
    if (raw < min_v || raw > max_v)
        return fallback;
    return raw;
}

static bool dl_alloc(VlMegDelayLine *dl, int min_size) {
    int n = 1;
    while (n < min_size)
        n <<= 1;
    dl->buf = (float *)calloc((size_t)n, sizeof(float));
    if (!dl->buf) {
        dl->capacity = 0;
        dl->mask = 0;
        dl->pos = 0;
        return false;
    }
    dl->capacity = n;
    dl->mask = n - 1;
    dl->pos = 0;
    return true;
}

static void dl_free(VlMegDelayLine *dl) {
    free(dl->buf);
    dl->buf = NULL;
    dl->capacity = 0;
    dl->mask = 0;
    dl->pos = 0;
}

static void dl_clear(VlMegDelayLine *dl) {
    if (dl->buf && dl->capacity > 0)
        memset(dl->buf, 0, (size_t)dl->capacity * sizeof(float));
    dl->pos = 0;
}

static inline void dl_push(VlMegDelayLine *dl, float v) {
    dl->buf[dl->pos] = meg_sanitize(v);
    dl->pos = (dl->pos + 1) & dl->mask;
}

static inline float dl_tap(const VlMegDelayLine *dl, int delay) {
    int d = delay;
    if (d < 0)
        d = 0;
    else if (d >= dl->capacity - 1)
        d = dl->capacity - 2;
    return dl->buf[(dl->pos - 1 - d) & dl->mask];
}

static inline float dl_tap_frac(const VlMegDelayLine *dl, float delay) {
    if (delay < 0.0f)
        delay = 0.0f;
    else if (delay > (float)(dl->capacity - 3))
        delay = (float)(dl->capacity - 3);
    int i = (int)delay;
    float f = delay - (float)i;
    int idx0 = (dl->pos - 1 - i) & dl->mask;
    int idx1 = (idx0 - 1) & dl->mask;
    return dl->buf[idx0] * (1.0f - f) + dl->buf[idx1] * f;
}

static inline void fo_set_bypass(VlMegFirstOrder *f) {
    f->a1 = 0.0f;
    f->b0 = 1.0f;
    f->b1 = 0.0f;
}

static inline void fo_set_coeffs(VlMegFirstOrder *f, float a1, float b0, float b1) {
    if (a1 == 0.0f && b0 == 0.0f && b1 == 0.0f) {
        fo_set_bypass(f);
        return;
    }
    f->a1 = meg_clamp(a1, -0.9992f, 0.9992f);
    f->b0 = meg_clamp(b0, -8.0f, 8.0f);
    f->b1 = meg_clamp(b1, -8.0f, 8.0f);
}

static inline void fo_set_one_pole_lp(VlMegFirstOrder *f, float hz) {
    float p = (float)exp(-(double)MEG_TWO_PI * (double)meg_clamp(hz, 20.0f, MEG_SAMPLE_RATE * 0.45f) / (double)MEG_SAMPLE_RATE);
    f->a1 = p;
    f->b0 = 1.0f - p;
    f->b1 = 0.0f;
}

static inline void fo_set_one_pole_hp(VlMegFirstOrder *f, float hz) {
    float p = (float)exp(-(double)MEG_TWO_PI * (double)meg_clamp(hz, 10.0f, MEG_SAMPLE_RATE * 0.45f) / (double)MEG_SAMPLE_RATE);
    float g = 0.5f * (1.0f + p);
    f->a1 = p;
    f->b0 = g;
    f->b1 = -g;
}

static inline void fo_reset(VlMegFirstOrder *f) {
    f->x1 = 0.0f;
    f->y1 = 0.0f;
}

static inline float fo_process(VlMegFirstOrder *f, float x) {
    float y = meg_sanitize(f->a1 * f->y1 + f->b0 * x + f->b1 * f->x1);
    f->x1 = x;
    f->y1 = y;
    return y;
}

static inline void bq_set_bypass(VlMegBiquad *f) {
    f->b0 = 1.0f;
    f->b1 = 0.0f;
    f->b2 = 0.0f;
    f->a1 = 0.0f;
    f->a2 = 0.0f;
}

static inline void bq_set_coeffs(VlMegBiquad *f, float a2, float a1, float b2, float b1, float b0) {
    if (b0 == 0.0f && b1 == 0.0f && b2 == 0.0f && a1 == 0.0f && a2 == 0.0f) {
        bq_set_bypass(f);
        return;
    }
    float ca2 = meg_clamp(a2, -0.9985f, 0.9985f);
    float max_a1 = (1.0f - ca2) - 0.0005f;
    if (max_a1 <= 0.0f || fabsf(a1) >= max_a1) {
        bq_set_bypass(f);
        return;
    }
    f->a2 = ca2;
    f->a1 = a1;
    f->b0 = meg_clamp(b0, -8.0f, 8.0f);
    f->b1 = meg_clamp(b1, -8.0f, 8.0f);
    f->b2 = meg_clamp(b2, -8.0f, 8.0f);
}

static inline void bq_set_band_pass(VlMegBiquad *f, float hz, float q) {
    float w = MEG_TWO_PI * meg_clamp(hz, 40.0f, MEG_SAMPLE_RATE * 0.45f) / MEG_SAMPLE_RATE;
    float alpha = sinf(w) / (2.0f * (q > 0.25f ? q : 0.25f));
    float cos_w = cosf(w);
    float inv_a0 = 1.0f / (1.0f + alpha);
    f->b0 = alpha * inv_a0;
    f->b1 = 0.0f;
    f->b2 = -alpha * inv_a0;
    f->a1 = 2.0f * cos_w * inv_a0;
    f->a2 = -(1.0f - alpha) * inv_a0;
}

static inline void bq_reset(VlMegBiquad *f) {
    f->x1 = f->x2 = f->y1 = f->y2 = 0.0f;
}

static inline float bq_process(VlMegBiquad *f, float x) {
    float y = meg_sanitize(f->b0 * x + f->b1 * f->x1 + f->b2 * f->x2 + f->a1 * f->y1 + f->a2 * f->y2);
    f->x2 = f->x1;
    f->x1 = x;
    f->y2 = f->y1;
    f->y1 = y;
    return y;
}

static inline void rl_configure(VlMegReverbLine *rl, int end, int left, int right,
                                int16_t b, int16_t pole, int16_t gain) {
    rl->end = end;
    rl->left = meg_length_or(left, 1, 8000, end);
    rl->right = meg_length_or(right, 1, 8000, end);
    rl->pole = meg_clamp((float)pole * MEG_Q14, -0.95f, 0.95f);
    rl->b = meg_clamp((float)b * MEG_Q14, 0.0f, 0.4975f * (1.0f - fabsf(rl->pole)));
    rl->gain = (float)gain * MEG_Q13;
}

static inline void rl_clear(VlMegReverbLine *rl) {
    dl_clear(&rl->line);
    rl->x1 = 0.0f;
    rl->y1 = 0.0f;
}

static inline float rl_left(const VlMegReverbLine *rl) {
    return dl_tap(&rl->line, rl->left);
}

static inline float rl_right(const VlMegReverbLine *rl) {
    return dl_tap(&rl->line, rl->right);
}

static inline void rl_push(VlMegReverbLine *rl, float in) {
    float x = dl_tap(&rl->line, rl->end);
    float y = meg_sanitize(rl->b * (x + rl->x1) + rl->pole * rl->y1);
    rl->x1 = x;
    rl->y1 = y;
    dl_push(&rl->line, meg_clamp(y + in * rl->gain, -4.0f, 4.0f));
}

static inline void ap_configure(VlMegAllpass *ap, int delay_samples, float g) {
    int max_d = ap->line.capacity - 2;
    if (delay_samples < 8) delay_samples = 8;
    if (delay_samples > max_d) delay_samples = max_d;
    ap->delay = delay_samples;
    ap->gain = meg_clamp(g, -0.75f, 0.75f);
}

static inline void ap_clear(VlMegAllpass *ap) {
    dl_clear(&ap->line);
}

static inline float ap_process(VlMegAllpass *ap, float x) {
    if (ap->gain == 0.0f) {
        dl_push(&ap->line, x);
        return x;
    }
    float d = dl_tap(&ap->line, ap->delay);
    float v = meg_sanitize(x + ap->gain * d);
    dl_push(&ap->line, v);
    return meg_sanitize(d - ap->gain * v);
}

static void dist_init(VlMegDistEqBlock *d, int c_base) {
    memset(d, 0, sizeof(*d));
    d->c_base = c_base;
    fo_set_bypass(&d->low_shelf);
    bq_set_bypass(&d->mid_peak);
    fo_set_bypass(&d->high_shelf);
    bq_set_bypass(&d->cab_lpf);
    fo_set_one_pole_hp(&d->dc_block, 25.0f);
    d->drive1 = 1.0f;
    d->drive2 = 1.0f;
    d->out_gain = 1.0f;
}

static void dist_reset(VlMegDistEqBlock *d) {
    fo_reset(&d->low_shelf);
    bq_reset(&d->mid_peak);
    fo_reset(&d->high_shelf);
    bq_reset(&d->cab_lpf);
    fo_reset(&d->dc_block);
    d->out = 0.0f;
}

static void dist_configure(VlMegDistEqBlock *d, const VlMeg *dev, bool enabled) {
    const int16_t *c = dev->constant;
    int base = d->c_base;
    bool has_coeffs = false;
    for (int i = 0; i < 0x18; i++) {
        if (c[base + i] != 0) {
            has_coeffs = true;
            break;
        }
    }
    d->active = enabled && has_coeffs;
    if (!d->active)
        return;

    /* Low Shelf (c[+03]=a1, c[+05]=b1, c[+06]=b0 in Q2.14) */
    fo_set_coeffs(&d->low_shelf,
                  (float)c[base + 0x03] * MEG_Q14,
                  (float)c[base + 0x06] * MEG_Q14,
                  (float)c[base + 0x05] * MEG_Q14);

    /* Mid Peak Biquad (c[+08]=a2, c[+09]=a1, c[+0a]=b2, c[+0b]=b1, c[+0c]=b0 in Q2.14) */
    bq_set_coeffs(&d->mid_peak,
                  (float)c[base + 0x08] * MEG_Q14,
                  (float)c[base + 0x09] * MEG_Q14,
                  (float)c[base + 0x0a] * MEG_Q14,
                  (float)c[base + 0x0b] * MEG_Q14,
                  (float)c[base + 0x0c] * MEG_Q14);

    /* Drive stages: c[+0d] == 0x8000 for Dist/OD/AmpSim; unsigned Q4.11 gains */
    d->has_drive = (c[base + 0x0d] == (int16_t)0x8000);
    if (d->has_drive) {
        d->drive1 = (float)(uint16_t)c[base + 0x01] * MEG_Q11;
        d->drive2 = (float)(uint16_t)c[base + 0x07] * MEG_Q11;
        d->out_gain = (float)(uint16_t)c[base] * MEG_Q11;
    } else {
        d->drive1 = 1.0f;
        d->drive2 = 1.0f;
        d->out_gain = 1.0f;
    }

    /* High Shelf vs 2nd-order Cabinet LPF */
    d->use_cab_lpf = (c[base + 0x0e] != 0 && c[base + 0x10] != 0);
    if (d->use_cab_lpf) {
        bq_set_coeffs(&d->cab_lpf,
                      (float)c[base + 0x0e] * MEG_Q11,
                      (float)c[base + 0x0f] * MEG_Q11,
                      (float)c[base + 0x10] * MEG_Q11,
                      (float)c[base + 0x11] * MEG_Q11,
                      (float)c[base + 0x12] * MEG_Q11);
    } else {
        fo_set_coeffs(&d->high_shelf,
                      (float)c[base + 0x0f] * MEG_Q11,
                      (float)c[base + 0x12] * MEG_Q11,
                      (float)c[base + 0x11] * MEG_Q11);
    }
}

/* Quadratic soft clipper: unit slope at 0, zero slope at +/-1, bounded in [-0.5, +0.5]. */
static inline float dist_clip_stage(float u) {
    float c = meg_clamp(u, -1.0f, 1.0f);
    return c - 0.5f * c * fabsf(c);
}

static float dist_process(VlMegDistEqBlock *d, float in) {
    if (!d->active) {
        d->out = 0.0f;
        return 0.0f;
    }
    /* Both drive gains before one soft clipper; low shelf behind it. */
    float x = d->has_drive ? dist_clip_stage(in * d->drive1 * d->drive2) : in;
    x = fo_process(&d->low_shelf, x);
    if (d->has_drive)
        x = fo_process(&d->dc_block, meg_clamp(x, -1.0f, 1.0f)) * d->out_gain;
    x = bq_process(&d->mid_peak, x);
    x = d->use_cab_lpf ? bq_process(&d->cab_lpf, x) : fo_process(&d->high_shelf, x);
    d->out = meg_clamp(x, -2.0f, 2.0f);
    return d->out;
}

static void mod_init(VlMegModBlock *m, int c_base, int o_base, int lfo_base, int lfo_group) {
    memset(m, 0, sizeof(*m));
    m->c_base = c_base;
    m->o_base = o_base;
    m->lfo_base = lfo_base;
    m->lfo_group = lfo_group;

    fo_set_bypass(&m->low_shelf_l);
    fo_set_bypass(&m->low_shelf_r);
    bq_set_bypass(&m->mid_eq_l);
    bq_set_bypass(&m->mid_eq_r);
    fo_set_bypass(&m->high_shelf_l);
    fo_set_bypass(&m->high_shelf_r);

    dl_alloc(&m->delay_l, 4096);
    dl_alloc(&m->delay_r, 4096);
    dl_alloc(&m->rot_line_l, 1024);
    dl_alloc(&m->rot_line_r, 1024);
    fo_set_one_pole_lp(&m->rot_split_l, 800.0f);
    fo_set_one_pole_lp(&m->rot_split_r, 800.0f);

    m->mode = VL_MEG_MOD_OFF;
    m->base_delay_l = 400.0f;
    m->base_delay_r = 400.0f;
    m->swing_l = 40.0f;
    m->swing_r = 40.0f;
    m->phase_offset_r = 0.25f;
    m->phaser_feedback = 0.45f;
    m->rotary_depth = 0.6f;
}

static void mod_free(VlMegModBlock *m) {
    dl_free(&m->delay_l);
    dl_free(&m->delay_r);
    dl_free(&m->rot_line_l);
    dl_free(&m->rot_line_r);
}

static void mod_reset(VlMegModBlock *m) {
    fo_reset(&m->low_shelf_l);
    fo_reset(&m->low_shelf_r);
    bq_reset(&m->mid_eq_l);
    bq_reset(&m->mid_eq_r);
    fo_reset(&m->high_shelf_l);
    fo_reset(&m->high_shelf_r);
    dl_clear(&m->delay_l);
    dl_clear(&m->delay_r);
    dl_clear(&m->rot_line_l);
    dl_clear(&m->rot_line_r);
    fo_reset(&m->rot_split_l);
    fo_reset(&m->rot_split_r);
    for (int i = 0; i < VL_MEG_PHASER_STAGES; i++) {
        m->ph_z1_l[i] = 0.0f;
        m->ph_z1_r[i] = 0.0f;
    }
    m->ph_fb_l = m->ph_fb_r = 0.0f;
    m->cho_fb_l = m->cho_fb_r = 0.0f;
    m->out_l = m->out_r = 0.0f;
}

static void mod_sync_lfo(VlMegModBlock *m) {
    if (m->lfo_step == 0.0f) {
        m->lfo_phase = 0.0f;
        m->lfo_phase_slow = 0.0f;
    }
}

static void mod_configure(VlMegModBlock *m, const VlMeg *dev, int prog) {
    const int16_t *c = dev->constant;
    const int16_t *o = dev->offset;
    int cb = m->c_base;
    int ob = m->o_base;
    int lb = m->lfo_base;

    bool has_consts = false;
    for (int i = 0; i < 0x38; i++) {
        if (c[cb + i] != 0) {
            has_consts = true;
            break;
        }
    }
    if (!has_consts) {
        m->mode = VL_MEG_MOD_OFF;
        return;
    }

    int r16v = dev->r16[m->lfo_group];
    m->lfo_step = meg_lfo_hz(r16v) / MEG_SAMPLE_RATE;
    m->lfo_step_slow = m->lfo_step * 0.35f;

    if (prog == 5) {
        m->mode = VL_MEG_MOD_PHASER;
        m->phaser_feedback = meg_clamp((float)c[cb + 0x01] * MEG_Q15, -0.82f, 0.82f);
        m->phaser_base = meg_clamp((float)c[cb + 0x1b] * MEG_Q15, 0.0f, 1.0f);
        m->phaser_span = meg_clamp((float)c[cb + 0x1a] * MEG_Q15, 0.0f, 1.0f);

        fo_set_coeffs(&m->low_shelf_l, c[cb + 0x25] * MEG_Q14, c[cb + 0x27] * MEG_Q14, c[cb + 0x26] * MEG_Q14);
        fo_set_coeffs(&m->low_shelf_r, c[cb + 0x25] * MEG_Q14, c[cb + 0x27] * MEG_Q14, c[cb + 0x26] * MEG_Q14);
        bq_set_bypass(&m->mid_eq_l);
        bq_set_bypass(&m->mid_eq_r);
        fo_set_coeffs(&m->high_shelf_l, c[cb + 0x30] * MEG_Q13, c[cb + 0x32] * MEG_Q13, c[cb + 0x31] * MEG_Q13);
        fo_set_coeffs(&m->high_shelf_r, c[cb + 0x30] * MEG_Q13, c[cb + 0x32] * MEG_Q13, c[cb + 0x31] * MEG_Q13);
        return;
    }

    float ls_a1 = c[cb + 0x0c] * MEG_Q14, ls_b1 = c[cb + 0x0d] * MEG_Q14, ls_b0 = c[cb + 0x0e] * MEG_Q14;
    fo_set_coeffs(&m->low_shelf_l, ls_a1, ls_b0, ls_b1);
    fo_set_coeffs(&m->low_shelf_r, ls_a1, ls_b0, ls_b1);

    float m_a2 = c[cb + 0x11] * MEG_Q14, m_a1 = c[cb + 0x12] * MEG_Q14;
    float m_b2 = c[cb + 0x13] * MEG_Q14, m_b1 = c[cb + 0x14] * MEG_Q14, m_b0 = c[cb + 0x15] * MEG_Q14;
    bq_set_coeffs(&m->mid_eq_l, m_a2, m_a1, m_b2, m_b1, m_b0);
    bq_set_coeffs(&m->mid_eq_r, m_a2, m_a1, m_b2, m_b1, m_b0);

    float hs_a1 = c[cb + 0x1c] * MEG_Q13, hs_b1 = c[cb + 0x1d] * MEG_Q13, hs_b0 = c[cb + 0x1e] * MEG_Q13;
    fo_set_coeffs(&m->high_shelf_l, hs_a1, hs_b0, hs_b1);
    fo_set_coeffs(&m->high_shelf_r, hs_a1, hs_b0, hs_b1);

    int o2  = (uint16_t)o[ob + 0x02];
    int o9  = (uint16_t)o[ob + 0x09];
    int oF  = (uint16_t)o[ob + 0x0f];
    int o15 = (uint16_t)o[ob + 0x15];

    int d0 = dev->r17[lb];
    int d1 = dev->r17[lb + 1];
    int d2 = dev->r17[lb + 2];
    int d3 = dev->r17[lb + 3];
    int d4 = dev->r17[lb + 4];
    int d5 = dev->r17[lb + 5];
    int d6 = dev->r17[lb + 6];

    int p1 = dev->r18[lb + 1];
    int p2 = dev->r18[lb + 2];
    int p4 = dev->r18[lb + 4];
    int p5 = dev->r18[lb + 5];

    if (d0 > 0 && d1 > 0 && d2 > 0 && d3 > 0 && d4 > 0 && d5 > 0 && d6 > 0 && o2 <= 64) {
        m->mode = VL_MEG_MOD_ROTARY;
        m->rotary_depth = meg_clamp((float)(d2 + d4) / 256.0f, 0.25f, 1.0f);
        return;
    }

    if (o2 <= 16 && o15 <= 16 && (d2 > 0 || d4 > 0)) {
        m->mode = VL_MEG_MOD_TREMOLO_PAN;
        m->am_depth_l = meg_clamp((float)d2 / 255.0f, 0.0f, 1.0f);
        m->am_depth_r = meg_clamp((float)d4 / 255.0f, 0.0f, 1.0f);
        m->am_phase_l = (float)(p2 & 0x0f) / 8.0f;
        m->am_phase_r = (float)(p4 & 0x0f) / 8.0f;
        return;
    }

    m->mode = VL_MEG_MOD_CHORUS;
    int raw_swing_l = d0 > d1 ? d0 : d1;
    int raw_swing_r = d3 > d5 ? d3 : d5;
    if (raw_swing_r == 0)
        raw_swing_r = raw_swing_l;

    int tap_l = (o9 > 0 && o9 < o2) ? o9 : o2;
    int tap_r = (oF > 0 && oF < o15) ? oF : (o15 > 0 ? o15 : tap_l);
    float max_del = (float)(m->delay_l.capacity - 8);
    float max_sw_l = (float)tap_l * 0.85f;
    if (max_sw_l < 1.0f) max_sw_l = 1.0f;
    if (max_sw_l > 400.0f) max_sw_l = 400.0f;
    float max_sw_r = (float)tap_r * 0.85f;
    if (max_sw_r < 1.0f) max_sw_r = 1.0f;
    if (max_sw_r > 400.0f) max_sw_r = 400.0f;

    m->swing_l = meg_clamp((float)raw_swing_l * 0.45f, 0.0f, max_sw_l);
    m->swing_r = meg_clamp((float)raw_swing_r * 0.45f, 0.0f, max_sw_r);
    m->base_delay_l = meg_clamp((float)tap_l, m->swing_l + 2.0f, max_del - m->swing_l);
    m->base_delay_r = meg_clamp((float)tap_r, m->swing_r + 2.0f, max_del - m->swing_r);

    int p_diff = (p5 - p1) & 0x0f;
    m->phase_offset_r = (p_diff == 0) ? 0.25f : ((float)p_diff / 8.0f);
    m->three_phase = (d2 > 0 && d4 > 0) || ((dev->r18[lb + 2] & 0xe0) != 0);

    float fb_r = (float)c[cb + 0x35] * MEG_Q15;
    float fb_l = (c[cb + 0x31] != 0) ? (float)c[cb + 0x31] * MEG_Q15 : fb_r;
    m->feedback_l = meg_clamp(fb_l, -0.88f, 0.88f);
    m->feedback_r = meg_clamp(fb_r, -0.88f, 0.88f);
}

static void mod_process_chorus(VlMegModBlock *m, float in_l, float in_r) {
    float x_l = fo_process(&m->high_shelf_l, bq_process(&m->mid_eq_l, fo_process(&m->low_shelf_l, in_l)));
    float x_r = fo_process(&m->high_shelf_r, bq_process(&m->mid_eq_r, fo_process(&m->low_shelf_r, in_r)));

    float s_l = meg_sine(m->lfo_phase);
    float s_r = meg_sine(m->lfo_phase + m->phase_offset_r);

    float d_l = m->base_delay_l + m->swing_l * s_l;
    float d_r = m->base_delay_r + m->swing_r * s_r;

    float w_l = dl_tap_frac(&m->delay_l, d_l);
    float w_r = dl_tap_frac(&m->delay_r, d_r);

    if (m->three_phase) {
        float d_l2 = m->base_delay_l + m->swing_l * meg_sine(m->lfo_phase + 0.3333f);
        float d_l3 = m->base_delay_l + m->swing_l * meg_sine(m->lfo_phase + 0.6667f);
        float d_r2 = m->base_delay_r + m->swing_r * meg_sine(m->lfo_phase + m->phase_offset_r + 0.3333f);
        float d_r3 = m->base_delay_r + m->swing_r * meg_sine(m->lfo_phase + m->phase_offset_r + 0.6667f);
        w_l = (w_l + dl_tap_frac(&m->delay_l, d_l2) + dl_tap_frac(&m->delay_l, d_l3)) * (1.0f / 3.0f);
        w_r = (w_r + dl_tap_frac(&m->delay_r, d_r2) + dl_tap_frac(&m->delay_r, d_r3)) * (1.0f / 3.0f);
    }

    m->cho_fb_l = meg_sanitize(w_l * m->feedback_l);
    m->cho_fb_r = meg_sanitize(w_r * m->feedback_r);
    dl_push(&m->delay_l, meg_clamp(x_l + m->cho_fb_l, -2.0f, 2.0f));
    dl_push(&m->delay_r, meg_clamp(x_r + m->cho_fb_r, -2.0f, 2.0f));

    m->out_l = meg_clamp(w_l, -2.0f, 2.0f);
    m->out_r = meg_clamp(w_r, -2.0f, 2.0f);
}

static void mod_process_phaser(VlMegModBlock *m, float in_l, float in_r) {
    float mod_l = 0.5f + 0.5f * meg_sine(m->lfo_phase);
    float mod_r = 0.5f + 0.5f * meg_sine(m->lfo_phase + 0.25f);

    float f_l = 100.0f * (float)pow(2.0, 6.0 * (double)(m->phaser_base + mod_l * m->phaser_span));
    float f_r = 100.0f * (float)pow(2.0, 6.0 * (double)(m->phaser_base + mod_r * m->phaser_span));

    float w_l = (float)tan((double)MEG_PI * (double)meg_clamp(f_l, 40.0f, MEG_SAMPLE_RATE * 0.42f) / (double)MEG_SAMPLE_RATE);
    float w_r = (float)tan((double)MEG_PI * (double)meg_clamp(f_r, 40.0f, MEG_SAMPLE_RATE * 0.42f) / (double)MEG_SAMPLE_RATE);
    float a_l = (w_l - 1.0f) / (w_l + 1.0f);
    float a_r = (w_r - 1.0f) / (w_r + 1.0f);

    float x_l = meg_clamp(in_l + m->ph_fb_l * m->phaser_feedback, -2.0f, 2.0f);
    float x_r = meg_clamp(in_r + m->ph_fb_r * m->phaser_feedback, -2.0f, 2.0f);
    for (int i = 0; i < VL_MEG_PHASER_STAGES; i++) {
        float y_l = meg_sanitize(a_l * x_l + m->ph_z1_l[i]);
        m->ph_z1_l[i] = meg_sanitize(x_l - a_l * y_l);
        x_l = y_l;

        float y_r = meg_sanitize(a_r * x_r + m->ph_z1_r[i]);
        m->ph_z1_r[i] = meg_sanitize(x_r - a_r * y_r);
        x_r = y_r;
    }
    m->ph_fb_l = x_l;
    m->ph_fb_r = x_r;

    float mix_l = 0.5f * (in_l + x_l);
    float mix_r = 0.5f * (in_r + x_r);
    m->out_l = meg_clamp(fo_process(&m->high_shelf_l, fo_process(&m->low_shelf_l, mix_l)), -2.0f, 2.0f);
    m->out_r = meg_clamp(fo_process(&m->high_shelf_r, fo_process(&m->low_shelf_r, mix_r)), -2.0f, 2.0f);
}

static void mod_process_tremolo_pan(VlMegModBlock *m, float in_l, float in_r) {
    float x_l = fo_process(&m->high_shelf_l, bq_process(&m->mid_eq_l, fo_process(&m->low_shelf_l, in_l)));
    float x_r = fo_process(&m->high_shelf_r, bq_process(&m->mid_eq_r, fo_process(&m->low_shelf_r, in_r)));
    float mod_l = 0.5f * (1.0f + meg_sine(m->lfo_phase + m->am_phase_l));
    float mod_r = 0.5f * (1.0f + meg_sine(m->lfo_phase + m->am_phase_r));
    float g_l = 1.0f - m->am_depth_l * (1.0f - mod_l);
    float g_r = 1.0f - m->am_depth_r * (1.0f - mod_r);
    m->out_l = meg_clamp(x_l * g_l, -2.0f, 2.0f);
    m->out_r = meg_clamp(x_r * g_r, -2.0f, 2.0f);
}

static void mod_process_rotary(VlMegModBlock *m, float in_l, float in_r) {
    m->lfo_phase_slow += m->lfo_step_slow;
    if (m->lfo_phase_slow >= 1.0f)
        m->lfo_phase_slow -= 1.0f;

    float x_l = fo_process(&m->high_shelf_l, bq_process(&m->mid_eq_l, fo_process(&m->low_shelf_l, in_l)));
    float x_r = fo_process(&m->high_shelf_r, bq_process(&m->mid_eq_r, fo_process(&m->low_shelf_r, in_r)));
    float low_l = fo_process(&m->rot_split_l, x_l);
    float low_r = fo_process(&m->rot_split_r, x_r);
    float high_l = x_l - low_l;
    float high_r = x_r - low_r;

    dl_push(&m->rot_line_l, high_l);
    dl_push(&m->rot_line_r, high_r);

    float h_sin_l = meg_sine(m->lfo_phase);
    float h_sin_r = meg_sine(m->lfo_phase + 0.5f);
    float b_sin_l = meg_sine(m->lfo_phase_slow);
    float b_sin_r = meg_sine(m->lfo_phase_slow + 0.5f);

    float dop_l = dl_tap_frac(&m->rot_line_l, 48.0f + 22.0f * m->rotary_depth * h_sin_l);
    float dop_r = dl_tap_frac(&m->rot_line_r, 48.0f + 22.0f * m->rotary_depth * h_sin_r);

    float h_gain_l = 0.72f + 0.28f * m->rotary_depth * h_sin_l;
    float h_gain_r = 0.72f + 0.28f * m->rotary_depth * h_sin_r;
    float b_gain_l = 0.80f + 0.20f * m->rotary_depth * b_sin_l;
    float b_gain_r = 0.80f + 0.20f * m->rotary_depth * b_sin_r;

    m->out_l = meg_clamp(low_l * b_gain_l + dop_l * h_gain_l, -2.0f, 2.0f);
    m->out_r = meg_clamp(low_r * b_gain_r + dop_r * h_gain_r, -2.0f, 2.0f);
}

static void mod_process(VlMegModBlock *m, float in_l, float in_r) {
    if (m->mode == VL_MEG_MOD_OFF) {
        m->out_l = 0.0f;
        m->out_r = 0.0f;
        return;
    }

    m->lfo_phase += m->lfo_step;
    if (m->lfo_phase >= 1.0f)
        m->lfo_phase -= 1.0f;

    switch (m->mode) {
    case VL_MEG_MOD_CHORUS:      mod_process_chorus(m, in_l, in_r); break;
    case VL_MEG_MOD_PHASER:      mod_process_phaser(m, in_l, in_r); break;
    case VL_MEG_MOD_TREMOLO_PAN: mod_process_tremolo_pan(m, in_l, in_r); break;
    case VL_MEG_MOD_ROTARY:      mod_process_rotary(m, in_l, in_r); break;
    default:                     m->out_l = 0.0f; m->out_r = 0.0f; break;
    }
}

static const int k_er_at[VL_MEG_ER_COUNT] = {
    0x27, 0x1d, 0x28, 0x1e, 0x29, 0x1f, 0x2a, 0x22, 0x2b, 0x23, 0x2c, 0x33, 0x2d, 0x34, 0x1c
};
static const int k_er_gain_at[VL_MEG_ER_COUNT] = {
    0x62, 0x43, 0x63, 0x45, 0x64, 0x46, 0x65, 0x59, 0x66, 0x5b, 0x67, 0x41, 0x68, 0x3e, 0x69
};
static const int k_vr_from[VL_MEG_VR_LINES]     = { 0x2b, 0x2f, 0x30, 0x31 };
static const int k_vr_end[VL_MEG_VR_LINES]      = { 0x1d, 0x1e, 0x20, 0x21 };
static const int k_vr_left[VL_MEG_VR_LINES]     = { 0x26, 0x27, 0x28, 0x29 };
static const int k_vr_right[VL_MEG_VR_LINES]    = { 0x2a, 0x2c, 0x2d, 0x2e };
static const int k_vr_loop[VL_MEG_VR_LINES]     = { 0x41, 0x44, 0x47, 0x4a };
static const int k_vr_gain[VL_MEG_VR_LINES]     = { 0x51, 0x59, 0x5e, 0x60 };
static const int k_vr_fallback[VL_MEG_VR_LINES] = { 4127, 3671, 3191, 2713 };

static void var_init(VlMegVariationBlock *v) {
    memset(v, 0, sizeof(*v));
    mod_init(&v->mod, 0x38, 0x1c, 7, 1);

    dl_alloc(&v->delay_l, 65536);
    dl_alloc(&v->delay_r, 65536);
    fo_set_bypass(&v->fb_lpf_l);
    fo_set_bypass(&v->fb_lpf_r);
    fo_set_bypass(&v->fb_hpf_l);
    fo_set_bypass(&v->fb_hpf_r);

    fo_set_bypass(&v->eq2_low);
    bq_set_bypass(&v->eq2_mid);
    fo_set_bypass(&v->eq2_high);

    fo_set_bypass(&v->vr_hpf);
    fo_set_bypass(&v->vr_lpf);
    dl_alloc(&v->in_ap0.line, 2048);   v->in_ap0.delay = 251;   v->in_ap0.gain = 0.48f;
    dl_alloc(&v->in_ap1.line, 2048);   v->in_ap1.delay = 367;   v->in_ap1.gain = 0.48f;
    dl_alloc(&v->out_ap_l.line, 2048); v->out_ap_l.delay = 439; v->out_ap_l.gain = 0.52f;
    dl_alloc(&v->out_ap_r.line, 2048); v->out_ap_r.delay = 487; v->out_ap_r.gain = 0.52f;

    for (int i = 0; i < VL_MEG_VR_LINES; i++) {
        dl_alloc(&v->vr_lines[i].line, 8192);
        v->vr_lines[i].end = 4000;
        v->vr_lines[i].left = 4000;
        v->vr_lines[i].right = 4000;
    }

    for (int i = 0; i < 2; i++) {
        dl_alloc(&v->pitch_line[i], 16384);
        v->pitch_phase[i] = 0.5f;
        v->pitch_delay[i] = 1;
    }

    fo_set_one_pole_hp(&v->exc_hpf_l, 2400.0f);
    fo_set_one_pole_hp(&v->exc_hpf_r, 2400.0f);
    bq_set_band_pass(&v->wah_bp_l, 800.0f, 2.5f);
    bq_set_band_pass(&v->wah_bp_r, 800.0f, 2.5f);
    v->wah_q = 0.7f;
    v->dyn_threshold = 0.12f;
    v->dyn_ratio = 0.25f;

    v->mode = VL_MEG_VAR_OFF;
    v->dly_l = 8820;
    v->dly_r = 11025;
    v->dly_c = 6615;
    v->dly_fb_l = 11025;
    v->dly_fb_r = 11025;
    v->dly_fb_gain_l = 0.3f;
    v->dly_fb_gain_r = 0.3f;
}

static void var_free(VlMegVariationBlock *v) {
    mod_free(&v->mod);
    dl_free(&v->delay_l);
    dl_free(&v->delay_r);
    dl_free(&v->in_ap0.line);
    dl_free(&v->in_ap1.line);
    dl_free(&v->out_ap_l.line);
    dl_free(&v->out_ap_r.line);
    for (int i = 0; i < VL_MEG_VR_LINES; i++)
        dl_free(&v->vr_lines[i].line);
    for (int i = 0; i < 2; i++)
        dl_free(&v->pitch_line[i]);
}

static void var_reset(VlMegVariationBlock *v) {
    mod_reset(&v->mod);
    dl_clear(&v->delay_l);
    dl_clear(&v->delay_r);
    fo_reset(&v->fb_lpf_l);
    fo_reset(&v->fb_lpf_r);
    fo_reset(&v->fb_hpf_l);
    fo_reset(&v->fb_hpf_r);
    fo_reset(&v->eq2_low);
    bq_reset(&v->eq2_mid);
    fo_reset(&v->eq2_high);
    fo_reset(&v->vr_hpf);
    fo_reset(&v->vr_lpf);
    ap_clear(&v->in_ap0);
    ap_clear(&v->in_ap1);
    ap_clear(&v->out_ap_l);
    ap_clear(&v->out_ap_r);
    for (int i = 0; i < VL_MEG_VR_LINES; i++)
        rl_clear(&v->vr_lines[i]);
    bq_reset(&v->wah_bp_l);
    bq_reset(&v->wah_bp_r);
    v->wah_env = 0.0f;
    for (int i = 0; i < 2; i++) {
        dl_clear(&v->pitch_line[i]);
        v->pitch_phase[i] = 0.5f;
    }
    fo_reset(&v->exc_hpf_l);
    fo_reset(&v->exc_hpf_r);
    v->dyn_env = 0.0f;
    v->out_l = v->out_r = 0.0f;
}

static inline float var_program_gain(const VlMegVariationBlock *v) {
    switch (v->mode) {
    case VL_MEG_VAR_REVERB:
    case VL_MEG_VAR_CROSS_DELAY:
    case VL_MEG_VAR_DELAY_LCR:
    case VL_MEG_VAR_ECHO:
        return 1.0f;
    default:
        return MEG_PROGRAM_GAIN;
    }
}

static void var_configure_echo_filters(VlMegVariationBlock *v, const int16_t *c) {
    fo_set_coeffs(&v->fb_lpf_l, c[0x3f] * MEG_Q14, c[0x3d] * MEG_Q14, c[0x3e] * MEG_Q14);
    fo_set_coeffs(&v->fb_lpf_r, c[0x3f] * MEG_Q14, c[0x3d] * MEG_Q14, c[0x3e] * MEG_Q14);
    fo_set_coeffs(&v->fb_hpf_l, c[0x56] * MEG_Q13, c[0x58] * MEG_Q13, c[0x57] * MEG_Q13);
    fo_set_coeffs(&v->fb_hpf_r, c[0x56] * MEG_Q13, c[0x58] * MEG_Q13, c[0x57] * MEG_Q13);
}

static void var_configure_early_ref(VlMegVariationBlock *v, const int16_t *c, const int16_t *o) {
    for (int i = 0; i < VL_MEG_ER_COUNT; i++) {
        int tap = (int)(uint16_t)o[k_er_at[i]] - (int)(uint16_t)o[0x2f];
        bool there = (tap > 0 && tap < 32768);
        v->er_taps[i] = there ? tap : 0;
        v->er_gains[i] = there ? meg_clamp((float)c[k_er_gain_at[i]] * MEG_Q14, -1.0f, 1.0f) * MEG_ER_GAIN : 0.0f;
    }
    ap_configure(&v->in_ap0,   meg_length_or(o[0x24] - o[0x30], 8, 2046, 251), (float)c[0x5f] * MEG_Q14);
    ap_configure(&v->in_ap1,   meg_length_or(o[0x32] - o[0x37], 8, 2046, 367), (float)c[0x6d] * MEG_Q14);
    ap_configure(&v->out_ap_l, meg_length_or(o[0x25] - o[0x31], 8, 2046, 439), (float)c[0x61] * MEG_Q14);
    ap_configure(&v->out_ap_r, meg_length_or(o[0x26] - o[0x36], 8, 2046, 487), (float)c[0x6b] * MEG_Q14);
    fo_set_coeffs(&v->fb_lpf_l, c[0x3b] * MEG_Q14, c[0x3c] * MEG_Q14, c[0x3d] * MEG_Q14);
    fo_set_coeffs(&v->fb_hpf_l, c[0x50] * MEG_Q13, c[0x52] * MEG_Q13, c[0x51] * MEG_Q13);
}

static void var_configure_reverb(VlMegVariationBlock *v, const int16_t *c, const int16_t *o) {
    fo_set_coeffs(&v->vr_hpf, c[0x56] * MEG_Q13, c[0x58] * MEG_Q13, c[0x57] * MEG_Q13);
    fo_set_coeffs(&v->vr_lpf, c[0x3f] * MEG_Q14, c[0x3d] * MEG_Q14, c[0x3e] * MEG_Q14);

    int write = o[0x23];
    v->vr_pre_delay   = meg_length_or(o[0x34] - write, 1, 32000, 600);
    v->vr_early_tap_l = meg_length_or(o[0x24] - write, 1, 32000, 400);
    v->vr_early_tap_r = meg_length_or(o[0x25] - write, 1, 32000, 470);
    v->vr_early_l = (float)c[0x53] * MEG_Q14;
    v->vr_early_r = (float)c[0x63] * MEG_Q14;
    v->vr_late_l  = (float)c[0x54] * MEG_Q14;
    v->vr_late_r  = (float)c[0x62] * MEG_Q14;

    ap_configure(&v->in_ap0,   meg_length_or(o[0x32] - o[0x1f], 8, 2046, 251), (float)c[0x3c] * MEG_Q14);
    ap_configure(&v->in_ap1,   meg_length_or(o[0x33] - o[0x37], 8, 2046, 367), (float)c[0x6d] * MEG_Q14);
    ap_configure(&v->out_ap_l, meg_length_or(o[0x1c] - o[0x35], 8, 2046, 439), (float)c[0x69] * MEG_Q14);
    ap_configure(&v->out_ap_r, meg_length_or(o[0x22] - o[0x36], 8, 2046, 487), (float)c[0x6b] * MEG_Q14);

    for (int i = 0; i < VL_MEG_VR_LINES; i++) {
        int from = o[k_vr_from[i]];
        rl_configure(&v->vr_lines[i],
                     meg_length_or(o[k_vr_end[i]] - from, 16, 8000, k_vr_fallback[i]),
                     o[k_vr_left[i]] - from,
                     o[k_vr_right[i]] - from,
                     c[k_vr_loop[i]],
                     c[k_vr_loop[i] + 2],
                     c[k_vr_gain[i]]);
    }
}

static void var_configure_pitch(VlMegVariationBlock *v, const VlMeg *dev) {
    const int16_t *c = dev->constant;
    int rate = meg_lfo_rate(dev->r16[1]);
    for (int i = 0; i < 2; i++) {
        int depth = dev->r17[7 + 2 * i];
        bool up = (dev->r18[7 + 2 * i] & 8) != 0;
        float speed = (float)(depth * rate) / 65536.0f;
        v->pitch_step[i] = (up ? -speed : speed) / (float)MEG_PITCH_WINDOW;
        int tap = (int)(uint16_t)dev->offset[i == 0 ? 0x1f : 0x27]
                  - (i == 0 ? 0 : 0x3a00)
                  - (up ? (depth << 3) : 0);
        if (tap < 1) tap = 1;
        if (tap > 15000) tap = 15000;
        v->pitch_delay[i] = tap;
        v->pitch_left[i] = (float)c[0x42 + i] * MEG_Q14;
        v->pitch_right[i] = (float)c[0x45 + i] * MEG_Q14;
        v->pitch_feedback[i] = meg_clamp((float)c[i == 0 ? 0x6d : 0x5e] * MEG_Q15, -0.98f, 0.98f);
    }
}

static void var_configure(VlMegVariationBlock *v, const VlMeg *dev) {
    const int16_t *c = dev->constant;
    const int16_t *o = dev->offset;
    int prog = (dev->r3 >> 3) & 7;
    bool r14b1 = (dev->r14[1] != 0);
    bool r14b2 = (dev->r14[2] != 0) || (dev->r8[1] == 0x30 && dev->r8[3] == 0x30);
    int r16v = dev->r16[1];

    int active_consts = 0;
    for (int i = 0x38; i < 0x38 + 0x38; i++) {
        if (c[i] != 0)
            active_consts++;
    }
    int active_offs = 0;
    for (int i = 0x1c; i < 0x1c + 0x1c; i++) {
        if (o[i] != 0)
            active_offs++;
    }

    if (active_consts == 0 && !r14b2) {
        v->mode = VL_MEG_VAR_OFF;
        return;
    }

    switch (prog) {
    case 0:
        if (r14b1 && r14b2) {
            v->mode = VL_MEG_VAR_EQ2_LEFT;
            fo_set_coeffs(&v->eq2_low, c[0x44] * MEG_Q14, c[0x46] * MEG_Q14, c[0x45] * MEG_Q14);
            bq_set_coeffs(&v->eq2_mid, c[0x49] * MEG_Q14, c[0x4a] * MEG_Q14, c[0x4b] * MEG_Q14,
                          c[0x4c] * MEG_Q14, c[0x4d] * MEG_Q14);
            fo_set_coeffs(&v->eq2_high, c[0x54] * MEG_Q13, c[0x56] * MEG_Q13, c[0x55] * MEG_Q13);
        } else if (r14b2) {
            v->mode = VL_MEG_VAR_THRU;
        } else if (r16v != 0 || (o[0x25] != 0 && o[0x1e] != 0)) {
            v->mode = VL_MEG_VAR_MOD;
            mod_configure(&v->mod, dev, 0);
        } else if (o[0x25] != 0 || o[0x31] != 0) {
            v->mode = VL_MEG_VAR_CROSS_DELAY;
            int t_l = (uint16_t)o[0x25];
            int t_r = (uint16_t)o[0x31];
            int base_r = (int)(uint16_t)o[0x35] - (int)(uint16_t)o[0x37];
            if (t_r > base_r && base_r > 0x1000)
                t_r -= base_r;
            v->dly_l = meg_clamp_delay(t_l, 64, 56000, 7500);
            v->dly_r = meg_clamp_delay(t_r, 64, 56000, 7500);
            v->dly_fb_gain_l = meg_clamp((float)c[0x69] * MEG_Q15, -0.88f, 0.88f);
            v->dly_fb_gain_r = meg_clamp((float)c[0x6d] * MEG_Q15, -0.88f, 0.88f);
            fo_set_coeffs(&v->fb_lpf_l, c[0x44] * MEG_Q14, c[0x45] * MEG_Q14, c[0x46] * MEG_Q14);
            fo_set_coeffs(&v->fb_lpf_r, c[0x44] * MEG_Q14, c[0x45] * MEG_Q14, c[0x46] * MEG_Q14);
            fo_set_coeffs(&v->fb_hpf_l, c[0x54] * MEG_Q13, c[0x56] * MEG_Q13, c[0x55] * MEG_Q13);
            fo_set_coeffs(&v->fb_hpf_r, c[0x54] * MEG_Q13, c[0x56] * MEG_Q13, c[0x55] * MEG_Q13);
        } else {
            v->mode = (active_offs == 0 && c[0x38] == 0 && c[0x41] == 0) ? VL_MEG_VAR_OFF : VL_MEG_VAR_THRU;
        }
        break;
    case 1:
        if (r14b2) {
            bool before = (v->mode == VL_MEG_VAR_WAH);
            v->mode = VL_MEG_VAR_WAH;
            v->wah_touch = (c[0x38] != 0);
            v->wah_target = meg_clamp((float)(c[0x39] - 8005) / 24741.0f, 0.0f, 1.0f);
            if (!before)
                v->wah_pos = v->wah_target;
            v->wah_sens = meg_clamp((float)c[0x4b] / 32766.0f, 0.0f, 1.0f);
            int damping = abs((int)c[0x53]);
            v->wah_q = damping != 0 ? meg_clamp(32768.0f / (float)damping, 0.7f, 12.0f) : 0.7f;
        } else {
            v->mode = VL_MEG_VAR_PITCH;
            var_configure_pitch(v, dev);
        }
        break;
    case 2:
        if (active_offs <= 16) {
            v->mode = VL_MEG_VAR_DELAY_LCR;
            v->dly_l    = meg_clamp_delay((uint16_t)o[0x1d], 44, 56000, 14000);
            v->dly_r    = meg_clamp_delay((uint16_t)o[0x27], 44, 56000, 7400);
            v->dly_c    = meg_clamp_delay((uint16_t)o[0x1e], 44, 56000, 22000);
            v->dly_fb_l = meg_clamp_delay((uint16_t)o[0x1c], 44, 56000, 22000);
            bool two = ((uint16_t)o[0x32] >= 7 && o[0x24] == (int16_t)(o[0x32] + 1));
            v->dly_fb_r = two ? meg_clamp_delay((uint16_t)o[0x24], 44, 56000, 22000) : v->dly_fb_l;
            float fb = meg_clamp((float)c[0x5d] * MEG_Q15, -0.90f, 0.90f);
            v->dly_fb_gain_l = fb;
            v->dly_fb_gain_r = fb;
            v->dly_center_gain = two ? 0.0f : meg_clamp((float)c[0x45] * MEG_Q15, 0.0f, 1.0f);
            fo_set_coeffs(&v->fb_lpf_l, c[0x3b] * MEG_Q14, c[0x3c] * MEG_Q14, c[0x3d] * MEG_Q14);
            fo_set_coeffs(&v->fb_lpf_r, c[0x3b] * MEG_Q14, c[0x3c] * MEG_Q14, c[0x3d] * MEG_Q14);
            fo_set_coeffs(&v->fb_hpf_l, c[0x50] * MEG_Q13, c[0x52] * MEG_Q13, c[0x51] * MEG_Q13);
            fo_set_coeffs(&v->fb_hpf_r, c[0x50] * MEG_Q13, c[0x52] * MEG_Q13, c[0x51] * MEG_Q13);
        } else {
            v->mode = VL_MEG_VAR_EARLY_REF;
            var_configure_early_ref(v, c, o);
        }
        break;
    case 3:
        if (r14b2) {
            v->mode = VL_MEG_VAR_THRU;
        } else {
            v->mode = VL_MEG_VAR_DYNAMICS;
            v->dyn_is_exciter = (c[0x5e] != 0 || c[0x5f] != 0 || c[0x60] != 0);
            v->dyn_is_gate = !v->dyn_is_exciter && c[0x3a] == 0;
            v->dyn_threshold = 0.08f;
            v->dyn_ratio = 0.25f;
        }
        break;
    case 4:
        if (o[0x23] != 0 && o[0x34] == (int16_t)(o[0x23] + 1)
            && o[0x2b] == (int16_t)(o[0x23] + 2) && o[0x1e] == (int16_t)(o[0x23] + 3)) {
            v->mode = VL_MEG_VAR_ECHO;
            v->dly_l = v->dly_r = meg_clamp_delay((int)(uint16_t)o[0x1d] - (int)(uint16_t)o[0x31], 1, 56000, 7500);
            v->dly_fb_gain_l = v->dly_fb_gain_r = meg_clamp((float)c[0x52] * MEG_Q15, -0.88f, 0.88f);
            var_configure_echo_filters(v, c);
        } else if (active_offs > 16) {
            v->mode = VL_MEG_VAR_REVERB;
            var_configure_reverb(v, c, o);
        } else {
            v->mode = VL_MEG_VAR_ECHO;
            int t_l = (uint16_t)o[0x1d];
            int t_r = (uint16_t)o[0x1e];
            int base_r = (uint16_t)o[0x2f];
            if (t_r > base_r && base_r > 0x1000)
                t_r -= base_r;
            v->dly_l = meg_clamp_delay(t_l, 44, 56000, 7500);
            v->dly_r = meg_clamp_delay(t_r, 44, 56000, 7800);
            v->dly_fb_gain_l = meg_clamp((float)c[0x52] * MEG_Q15, -0.88f, 0.88f);
            v->dly_fb_gain_r = meg_clamp((float)c[0x5a] * MEG_Q15, -0.88f, 0.88f);
            var_configure_echo_filters(v, c);
        }
        break;
    case 5:
        v->mode = VL_MEG_VAR_MOD;
        mod_configure(&v->mod, dev, 5);
        break;
    default:
        v->mode = VL_MEG_VAR_THRU;
        break;
    }
}

static void var_process_reverb(VlMegVariationBlock *v, float in_l, float in_r) {
    dl_push(&v->delay_l, fo_process(&v->vr_lpf, fo_process(&v->vr_hpf, 0.5f * (in_l + in_r))));
    float diffused = ap_process(&v->in_ap1, ap_process(&v->in_ap0, dl_tap(&v->delay_l, v->vr_pre_delay)));
    float l = 0.0f, r = 0.0f;
    for (int i = 0; i < VL_MEG_VR_LINES; i++) {
        l += rl_left(&v->vr_lines[i]);
        r += rl_right(&v->vr_lines[i]);
        rl_push(&v->vr_lines[i], diffused);
    }
    l = l * v->vr_late_l + dl_tap(&v->delay_l, v->vr_early_tap_l) * v->vr_early_l;
    r = r * v->vr_late_r + dl_tap(&v->delay_l, v->vr_early_tap_r) * v->vr_early_r;
    v->out_l = meg_clamp(ap_process(&v->out_ap_l, l * MEG_REVERB_GAIN), -2.0f, 2.0f);
    v->out_r = meg_clamp(ap_process(&v->out_ap_r, r * MEG_REVERB_GAIN), -2.0f, 2.0f);
}

static void var_process_wah(VlMegVariationBlock *v, float in_l, float in_r) {
    v->wah_pos += 0.05f * (v->wah_target - v->wah_pos);
    float pos = v->wah_pos;
    if (v->wah_touch) {
        float peak = fabsf(in_l) > fabsf(in_r) ? fabsf(in_l) : fabsf(in_r);
        float coeff = peak > v->wah_env ? 0.015f : 0.0008f;
        v->wah_env = meg_sanitize(v->wah_env + coeff * (peak - v->wah_env));
        pos = meg_clamp(pos + meg_clamp(v->wah_env * 3.5f, 0.0f, 1.0f) * v->wah_sens, 0.0f, 1.0f);
    }
    float hz = 200.0f * (float)pow(2.0, 5.0 * (double)pos);
    bq_set_band_pass(&v->wah_bp_l, hz, v->wah_q);
    bq_set_band_pass(&v->wah_bp_r, hz, v->wah_q);
    v->out_l = meg_clamp(bq_process(&v->wah_bp_l, in_l) * 1.4f + in_l * 0.25f, -2.0f, 2.0f);
    v->out_r = meg_clamp(bq_process(&v->wah_bp_r, in_r) * 1.4f + in_r * 0.25f, -2.0f, 2.0f);
}

static void var_process_pitch(VlMegVariationBlock *v, float in_l, float in_r) {
    float in = 0.5f * (in_l + in_r);
    float sum_l = 0.0f, sum_r = 0.0f;
    for (int i = 0; i < 2; i++) {
        float p1 = v->pitch_phase[i];
        if (v->pitch_step[i] != 0.0f) {
            p1 += v->pitch_step[i];
            p1 -= floorf(p1);
        } else {
            p1 += meg_clamp(0.5f - p1, -0.0002f, 0.0002f);
        }
        v->pitch_phase[i] = p1;
        float p2 = p1 + 0.5f;
        if (p2 >= 1.0f)
            p2 -= 1.0f;
        float w1 = 0.5f - 0.5f * cosf(MEG_TWO_PI * p1);
        int base = v->pitch_delay[i] - MEG_PITCH_WINDOW / 2;
        if (base < 1) base = 1;
        float y = dl_tap_frac(&v->pitch_line[i], (float)(base - 1) + p1 * (float)MEG_PITCH_WINDOW) * w1
                + dl_tap_frac(&v->pitch_line[i], (float)(base - 1) + p2 * (float)MEG_PITCH_WINDOW) * (1.0f - w1);
        dl_push(&v->pitch_line[i], meg_clamp(in + y * v->pitch_feedback[i], -2.0f, 2.0f));
        sum_l += y * v->pitch_left[i];
        sum_r += y * v->pitch_right[i];
    }
    v->out_l = meg_clamp(sum_l, -2.0f, 2.0f);
    v->out_r = meg_clamp(sum_r, -2.0f, 2.0f);
}

static void var_process_dynamics(VlMegVariationBlock *v, float in_l, float in_r) {
    if (v->dyn_is_exciter) {
        float hi_l = fo_process(&v->exc_hpf_l, in_l);
        float hi_r = fo_process(&v->exc_hpf_r, in_r);
        v->out_l = meg_clamp(in_l + meg_fast_tanh(hi_l * 3.0f) * 0.25f, -2.0f, 2.0f);
        v->out_r = meg_clamp(in_r + meg_fast_tanh(hi_r * 3.0f) * 0.25f, -2.0f, 2.0f);
        return;
    }
    float peak = fabsf(in_l) > fabsf(in_r) ? fabsf(in_l) : fabsf(in_r);
    float coeff = peak > v->dyn_env ? 0.008f : 0.0004f;
    v->dyn_env = meg_sanitize(v->dyn_env + coeff * (peak - v->dyn_env));
    float gain = 1.0f;
    if (v->dyn_is_gate) {
        gain = v->dyn_env < v->dyn_threshold ? meg_clamp(v->dyn_env / v->dyn_threshold, 0.0f, 1.0f) : 1.0f;
    } else if (v->dyn_env > v->dyn_threshold) {
        float over = v->dyn_env / v->dyn_threshold;
        gain = (float)pow((double)over, (double)(v->dyn_ratio - 1.0f));
    }
    v->out_l = meg_clamp(in_l * gain, -2.0f, 2.0f);
    v->out_r = meg_clamp(in_r * gain, -2.0f, 2.0f);
}

static void var_process(VlMegVariationBlock *v, float in_l, float in_r) {
    switch (v->mode) {
    case VL_MEG_VAR_OFF:
        v->out_l = 0.0f;
        v->out_r = 0.0f;
        break;
    case VL_MEG_VAR_THRU:
        v->out_l = in_l;
        v->out_r = in_r;
        break;
    case VL_MEG_VAR_MOD:
        mod_process(&v->mod, in_l, in_r);
        v->out_l = v->mod.out_l;
        v->out_r = v->mod.out_r;
        break;
    case VL_MEG_VAR_EQ2_LEFT: {
        float x = fo_process(&v->eq2_high, bq_process(&v->eq2_mid, fo_process(&v->eq2_low, in_l)));
        v->out_l = meg_clamp(x, -2.0f, 2.0f);
        v->out_r = v->out_l;
        break;
    }
    case VL_MEG_VAR_DELAY_LCR: {
        float tap_l = dl_tap(&v->delay_l, v->dly_l);
        float tap_r = dl_tap(&v->delay_r, v->dly_r);
        float tap_c = 0.5f * (dl_tap(&v->delay_l, v->dly_c) + dl_tap(&v->delay_r, v->dly_c)) * v->dly_center_gain;
        float fb_l = fo_process(&v->fb_lpf_l, fo_process(&v->fb_hpf_l, dl_tap(&v->delay_l, v->dly_fb_l))) * v->dly_fb_gain_l;
        float fb_r = fo_process(&v->fb_lpf_r, fo_process(&v->fb_hpf_r, dl_tap(&v->delay_r, v->dly_fb_r))) * v->dly_fb_gain_r;
        dl_push(&v->delay_l, meg_clamp(in_l + fb_l, -2.0f, 2.0f));
        dl_push(&v->delay_r, meg_clamp(in_r + fb_r, -2.0f, 2.0f));
        v->out_l = meg_clamp(tap_l + tap_c, -2.0f, 2.0f);
        v->out_r = meg_clamp(tap_r + tap_c, -2.0f, 2.0f);
        break;
    }
    case VL_MEG_VAR_ECHO: {
        float tap_l = dl_tap(&v->delay_l, v->dly_l);
        float tap_r = dl_tap(&v->delay_r, v->dly_r);
        float fb_l = fo_process(&v->fb_lpf_l, fo_process(&v->fb_hpf_l, tap_l)) * v->dly_fb_gain_l;
        float fb_r = fo_process(&v->fb_lpf_r, fo_process(&v->fb_hpf_r, tap_r)) * v->dly_fb_gain_r;
        dl_push(&v->delay_l, meg_clamp(in_l + fb_l, -2.0f, 2.0f));
        dl_push(&v->delay_r, meg_clamp(in_r + fb_r, -2.0f, 2.0f));
        v->out_l = meg_clamp(tap_l, -2.0f, 2.0f);
        v->out_r = meg_clamp(tap_r, -2.0f, 2.0f);
        break;
    }
    case VL_MEG_VAR_CROSS_DELAY: {
        float tap_l = dl_tap(&v->delay_l, v->dly_l);
        float tap_r = dl_tap(&v->delay_r, v->dly_r);
        float fb_to_l = fo_process(&v->fb_lpf_l, fo_process(&v->fb_hpf_l, tap_r)) * v->dly_fb_gain_r;
        float fb_to_r = fo_process(&v->fb_lpf_r, fo_process(&v->fb_hpf_r, tap_l)) * v->dly_fb_gain_l;
        dl_push(&v->delay_l, meg_clamp(in_l + fb_to_l, -2.0f, 2.0f));
        dl_push(&v->delay_r, meg_clamp(in_r + fb_to_r, -2.0f, 2.0f));
        v->out_l = meg_clamp(tap_l, -2.0f, 2.0f);
        v->out_r = meg_clamp(tap_r, -2.0f, 2.0f);
        break;
    }
    case VL_MEG_VAR_EARLY_REF: {
        float mono = fo_process(&v->fb_lpf_l, fo_process(&v->fb_hpf_l, 0.5f * (in_l + in_r)));
        dl_push(&v->delay_l, ap_process(&v->in_ap1, ap_process(&v->in_ap0, mono)));
        float sum_l = 0.0f, sum_r = 0.0f;
        for (int i = 0; i < VL_MEG_ER_COUNT; i++) {
            float s = dl_tap(&v->delay_l, v->er_taps[i]) * v->er_gains[i];
            if ((i & 1) == 0) sum_l += s;
            else              sum_r += s;
        }
        v->out_l = meg_clamp(ap_process(&v->out_ap_l, sum_l), -2.0f, 2.0f);
        v->out_r = meg_clamp(ap_process(&v->out_ap_r, sum_r), -2.0f, 2.0f);
        break;
    }
    case VL_MEG_VAR_REVERB:   var_process_reverb(v, in_l, in_r); break;
    case VL_MEG_VAR_WAH:      var_process_wah(v, in_l, in_r); break;
    case VL_MEG_VAR_PITCH:    var_process_pitch(v, in_l, in_r); break;
    case VL_MEG_VAR_DYNAMICS: var_process_dynamics(v, in_l, in_r); break;
    }
}

static const int k_rev_er_at_l[VL_MEG_REV_REFL]   = { 0x52, 0x5e, 0x54, 0x63 };
static const int k_rev_er_at_r[VL_MEG_REV_REFL]   = { 0x5c, 0x53, 0x62, 0x55 };
static const int k_rev_er_gain_l[VL_MEG_REV_REFL] = { 0xb4, 0xb5, 0xb6, 0xb7 };
static const int k_rev_er_gain_r[VL_MEG_REV_REFL] = { 0xc4, 0xc5, 0xce, 0xcf };

static const int k_rev_ap_from[VL_MEG_REV_DIFF]  = { 0x57, 0x5f, 0x59, 0x64, 0x5d, 0x66 };
static const int k_rev_ap_end[VL_MEG_REV_DIFF]   = { 0x50, 0x5b, 0x51, 0x60, 0x56, 0x61 };
static const int k_rev_ap_gain[VL_MEG_REV_DIFF]  = { 0xad, 0xbd, 0xb1, 0xc7, 0xb9, 0xcb };
static const int k_rev_ap_usual[VL_MEG_REV_DIFF] = { 211, 287, 491, 706, 528, 759 };

static const int k_rev_line_from[VL_MEG_REV_LINES]     = { 0x74, 0x75, 0x7c, 0x7d, 0x7e, 0x7f };
static const int k_rev_line_end[VL_MEG_REV_LINES]      = { 0x6d, 0x6f, 0x76, 0x77, 0x78, 0x79 };
static const int k_rev_line_left[VL_MEG_REV_LINES]     = { 0x65, 0x67, 0x68, 0x69, 0x6a, 0x6c };
static const int k_rev_line_right[VL_MEG_REV_LINES]    = { 0x70, 0x71, 0x72, 0x73, 0x7a, 0x7b };
static const int k_rev_line_gain[VL_MEG_REV_LINES]     = { 0xe7, 0xe9, 0xf7, 0xf9, 0xfb, 0xfd };
static const int k_rev_line_fallback[VL_MEG_REV_LINES] = { 4507, 3989, 3347, 2801, 2477, 2017 };

static void rev_init(VlMegReverbBlock *r) {
    memset(r, 0, sizeof(*r));
    fo_set_bypass(&r->hpf_l);
    fo_set_bypass(&r->hpf_r);
    fo_set_bypass(&r->lpf_l);
    fo_set_bypass(&r->lpf_r);
    fo_set_bypass(&r->shelf_l);
    fo_set_bypass(&r->shelf_r);
    dl_alloc(&r->input_l, 16384);
    dl_alloc(&r->input_r, 16384);
    for (int i = 0; i < VL_MEG_REV_DIFF; i++) {
        dl_alloc(&r->diffusers[i].line, 2048);
        r->diffusers[i].delay = k_rev_ap_usual[i];
        r->diffusers[i].gain = 0.5f;
    }
    for (int i = 0; i < VL_MEG_REV_LINES; i++) {
        dl_alloc(&r->lines[i].line, 8192);
        r->lines[i].end = 4000;
        r->lines[i].left = 4000;
        r->lines[i].right = 4000;
    }
    r->pre_delay_l = 600;
    r->pre_delay_r = 600;
}

static void rev_free(VlMegReverbBlock *r) {
    dl_free(&r->input_l);
    dl_free(&r->input_r);
    for (int i = 0; i < VL_MEG_REV_DIFF; i++)
        dl_free(&r->diffusers[i].line);
    for (int i = 0; i < VL_MEG_REV_LINES; i++)
        dl_free(&r->lines[i].line);
}

static void rev_reset(VlMegReverbBlock *r) {
    fo_reset(&r->hpf_l);
    fo_reset(&r->hpf_r);
    fo_reset(&r->lpf_l);
    fo_reset(&r->lpf_r);
    fo_reset(&r->shelf_l);
    fo_reset(&r->shelf_r);
    dl_clear(&r->input_l);
    dl_clear(&r->input_r);
    for (int i = 0; i < VL_MEG_REV_DIFF; i++)
        ap_clear(&r->diffusers[i]);
    for (int i = 0; i < VL_MEG_REV_LINES; i++)
        rl_clear(&r->lines[i]);
    r->out_l = r->out_r = 0.0f;
}

static void rev_configure(VlMegReverbBlock *r, const VlMeg *dev) {
    const int16_t *c = dev->constant;
    const int16_t *o = dev->offset;

    bool has_coeffs = false;
    for (int i = 0xa0; i <= 0xfd; i++) {
        if (c[i] != 0) {
            has_coeffs = true;
            break;
        }
    }
    r->active = (dev->r14[4] != 0) && has_coeffs;
    if (!r->active)
        return;

    fo_set_coeffs(&r->hpf_l,   c[0xf3] * MEG_Q13, c[0xf5] * MEG_Q13, c[0xf4] * MEG_Q13);
    fo_set_coeffs(&r->hpf_r,   c[0xf3] * MEG_Q13, c[0xf5] * MEG_Q13, c[0xf4] * MEG_Q13);
    fo_set_coeffs(&r->lpf_l,   c[0xe3] * MEG_Q14, c[0xe4] * MEG_Q14, c[0xe5] * MEG_Q14);
    fo_set_coeffs(&r->lpf_r,   c[0xe3] * MEG_Q14, c[0xe4] * MEG_Q14, c[0xe5] * MEG_Q14);
    fo_set_coeffs(&r->shelf_l, c[0xea] * MEG_Q14, c[0xec] * MEG_Q14, c[0xeb] * MEG_Q14);
    fo_set_coeffs(&r->shelf_r, c[0xea] * MEG_Q14, c[0xec] * MEG_Q14, c[0xeb] * MEG_Q14);

    int write_l = o[0x6b], write_r = o[0x6e];
    r->pre_delay_l = meg_length_or(o[0x58] - write_l, 1, 16000, 600);
    r->pre_delay_r = meg_length_or(o[0x5a] - write_r, 1, 16000, 600);
    for (int i = 0; i < VL_MEG_REV_REFL; i++) {
        bool cross = (i & 1) != 0;
        r->er_tap_l[i] = meg_length_or(o[k_rev_er_at_l[i]] - (cross ? write_r : write_l), 1, 16000, 400 + i * 350);
        r->er_tap_r[i] = meg_length_or(o[k_rev_er_at_r[i]] - (cross ? write_l : write_r), 1, 16000, 470 + i * 370);
        r->er_gain_l[i] = (float)c[k_rev_er_gain_l[i]] * MEG_Q14;
        r->er_gain_r[i] = (float)c[k_rev_er_gain_r[i]] * MEG_Q14;
    }

    for (int i = 0; i < VL_MEG_REV_DIFF; i++) {
        ap_configure(&r->diffusers[i],
                     meg_length_or(o[k_rev_ap_end[i]] - o[k_rev_ap_from[i]], 8, 2046, k_rev_ap_usual[i]),
                     (float)c[k_rev_ap_gain[i]] * MEG_Q14);
    }

    for (int i = 0; i < VL_MEG_REV_LINES; i++) {
        int from = o[k_rev_line_from[i]];
        rl_configure(&r->lines[i],
                     meg_length_or(o[k_rev_line_end[i]] - from, 16, 8000, k_rev_line_fallback[i]),
                     o[k_rev_line_left[i]] - from,
                     o[k_rev_line_right[i]] - from,
                     c[0xa1 + 2 * i],
                     c[0xa0 + 2 * i],
                     c[k_rev_line_gain[i]]);
    }
    r->late_l  = (float)c[0xd3] * MEG_Q14;
    r->late_r  = (float)c[0xdd] * MEG_Q14;
    r->early_l = (float)c[0xd4] * MEG_Q14;
    r->early_r = (float)c[0xde] * MEG_Q14;
}

static void rev_process(VlMegReverbBlock *r, float in_l, float in_r) {
    if (!r->active) {
        r->out_l = 0.0f;
        r->out_r = 0.0f;
        return;
    }
    dl_push(&r->input_l, fo_process(&r->shelf_l, fo_process(&r->lpf_l, fo_process(&r->hpf_l, in_l))));
    dl_push(&r->input_r, fo_process(&r->shelf_r, fo_process(&r->lpf_r, fo_process(&r->hpf_r, in_r))));

    float er_l = 0.0f, er_r = 0.0f;
    for (int i = 0; i < VL_MEG_REV_REFL; i++) {
        bool cross = (i & 1) != 0;
        er_l += dl_tap(cross ? &r->input_r : &r->input_l, r->er_tap_l[i]) * r->er_gain_l[i];
        er_r += dl_tap(cross ? &r->input_l : &r->input_r, r->er_tap_r[i]) * r->er_gain_r[i];
    }

    float both = dl_tap(&r->input_l, r->pre_delay_l) + dl_tap(&r->input_r, r->pre_delay_r);
    float diffused = ap_process(&r->diffusers[1], ap_process(&r->diffusers[0], both));
    float l = 0.0f, rr = 0.0f;
    for (int i = 0; i < VL_MEG_REV_LINES; i++) {
        l += rl_left(&r->lines[i]);
        rr += rl_right(&r->lines[i]);
        rl_push(&r->lines[i], diffused);
    }

    float wet_l = (er_l * r->early_l + l * r->late_l) * MEG_REVERB_GAIN;
    float wet_r = (er_r * r->early_r + rr * r->late_r) * MEG_REVERB_GAIN;
    r->out_l = meg_clamp(ap_process(&r->diffusers[3], ap_process(&r->diffusers[2], wet_l)), -2.0f, 2.0f);
    r->out_r = meg_clamp(ap_process(&r->diffusers[5], ap_process(&r->diffusers[4], wet_r)), -2.0f, 2.0f);
}

static void meg_mark_const_dirty(VlMeg *meg, int idx) {
    if (idx < 0x38)      meg->dirty_chorus = true;
    else if (idx < 0x70) meg->dirty_variation = true;
    else if (idx < 0x88) meg->dirty_dist2 = true;
    else if (idx < 0xa0) meg->dirty_dist3 = true;
    else                 meg->dirty_reverb = true;
}

static void meg_mark_offset_dirty(VlMeg *meg, int idx) {
    if (idx < 0x1c)      meg->dirty_chorus = true;
    else if (idx < 0x38) meg->dirty_variation = true;
    else if (idx >= 0x50) meg->dirty_reverb = true;
}

static void meg_mark_lfo_dirty(VlMeg *meg, int idx) {
    if (idx < 7)       meg->dirty_chorus = true;
    else if (idx < 14) meg->dirty_variation = true;
}

static void meg_clear_sections(VlMeg *meg, int mask) {
    if (mask & 0x01) mod_reset(&meg->chorus);
    if (mask & 0x02) {
        var_reset(&meg->variation);
        dist_reset(&meg->dist2);
    }
    if (mask & 0x04) dist_reset(&meg->dist2);
    if (mask & 0x08) dist_reset(&meg->dist3);
    if (mask & 0x10) rev_reset(&meg->reverb);
}

static void meg_commit_lfo(VlMeg *meg, int mask) {
    if (mask & 0x01) mod_sync_lfo(&meg->chorus);
    if (mask & 0x02) mod_sync_lfo(&meg->variation.mod);
}

static void meg_refresh_if_dirty(VlMeg *meg) {
    if (meg->dirty_chorus) {
        meg->dirty_chorus = false;
        mod_configure(&meg->chorus, meg, meg->r3 & 7);
    }
    if (meg->dirty_variation) {
        meg->dirty_variation = false;
        var_configure(&meg->variation, meg);
    }
    if (meg->dirty_dist2) {
        meg->dirty_dist2 = false;
        dist_configure(&meg->dist2, meg, true);
    }
    if (meg->dirty_dist3) {
        meg->dirty_dist3 = false;
        dist_configure(&meg->dist3, meg, true);
    }
    if (meg->dirty_reverb) {
        meg->dirty_reverb = false;
        rev_configure(&meg->reverb, meg);
    }
}

static inline float meg_g(VlMeg *meg, int slot) {
    float target = meg_atten(meg->r9[slot]);
    if (!meg->gains_seeded) {
        meg->smooth_gain[slot] = target;
        return target;
    }
    float cur = meg->smooth_gain[slot];
    if (cur != target) {
        float next = cur + MEG_GAIN_SMOOTH * (target - cur);
        if (fabsf(target - next) < 1e-5f)
            next = target;
        meg->smooth_gain[slot] = next;
        return next;
    }
    return cur;
}

static inline float meg_soft_limit(float x) {
    float ax = fabsf(x);
    if (ax <= 0.9f)
        return x;
    float over = ax - 0.9f;
    float limited = 0.9f + 0.1f * (over / (0.1f + over));
    return x < 0.0f ? -limited : limited;
}

VlMeg *vl_meg_create(void) {
    VlMeg *meg = (VlMeg *)calloc(1, sizeof(VlMeg));
    if (!meg)
        return NULL;
    vl_meg_init(meg);
    return meg;
}

void vl_meg_destroy(VlMeg *meg) {
    if (!meg)
        return;
    vl_meg_free(meg);
    free(meg);
}

void vl_meg_init(VlMeg *meg) {
    if (!meg)
        return;
    meg_init_tables();
    if (meg->buffers_allocated)
        vl_meg_free(meg);

    memset(meg, 0, sizeof(*meg));
    memset(meg->r9, 0xff, sizeof(meg->r9));
    meg->dirty_chorus = true;
    meg->dirty_variation = true;
    meg->dirty_dist2 = true;
    meg->dirty_dist3 = true;
    meg->dirty_reverb = true;

    mod_init(&meg->chorus, 0x00, 0x00, 0, 0);
    var_init(&meg->variation);
    dist_init(&meg->dist2, 0x70);
    dist_init(&meg->dist3, 0x88);
    rev_init(&meg->reverb);
    meg->buffers_allocated = true;
}

void vl_meg_free(VlMeg *meg) {
    if (!meg || !meg->buffers_allocated)
        return;
    mod_free(&meg->chorus);
    var_free(&meg->variation);
    rev_free(&meg->reverb);
    meg->buffers_allocated = false;
}

void vl_meg_reset(VlMeg *meg) {
    if (!meg)
        return;
    mod_reset(&meg->chorus);
    var_reset(&meg->variation);
    dist_reset(&meg->dist2);
    dist_reset(&meg->dist3);
    rev_reset(&meg->reverb);
    meg->gains_seeded = false;
    meg->last_l = 0.0f;
    meg->last_r = 0.0f;
}

uint8_t vl_meg_read_reg(VlMeg *meg, uint32_t addr) {
    (void)meg;
    uint32_t a = addr & 31u;
    switch (a) {
    case 0x02: return 0; /* DRAM clear complete / idle */
    case 0x10:
    case 0x11: return 0; /* Level / status readback */
    default:   return 0;
    }
}

void vl_meg_write_reg(VlMeg *meg, uint32_t addr, uint8_t val) {
    if (!meg)
        return;
    uint32_t a = addr & 31u;
    int v = val;
    switch (a) {
    case 0x00: meg->reg = v; break;
    case 0x01: meg->r1 = v; break;
    case 0x02:
        meg->r2 = v;
        meg_clear_sections(meg, v);
        break;
    case 0x03:
        if (meg->r3 != v) {
            meg->r3 = v;
            meg->dirty_chorus = true;
            meg->dirty_variation = true;
        }
        break;
    case 0x04: meg->r4[meg->reg] = val; break;
    case 0x05: meg->r5[meg->reg] = val; break;
    case 0x07: meg->r7 = v; break;
    case 0x08:
        meg->r8[meg->reg] = val;
        meg->dirty_variation = true;
        meg->dirty_dist2 = true;
        break;
    case 0x09:
        meg->r9[meg->reg] = val;
        meg->mixer_initialized = true;
        break;
    case 0x0a: meg->ra = v; break;
    case 0x0c:
        meg->constant[meg->reg] = (int16_t)(((uint16_t)meg->constant[meg->reg] & 0x00ffu) | ((uint16_t)v << 8));
        meg_mark_const_dirty(meg, meg->reg);
        break;
    case 0x0d:
        meg->constant[meg->reg] = (int16_t)(((uint16_t)meg->constant[meg->reg] & 0xff00u) | (uint16_t)v);
        meg_mark_const_dirty(meg, meg->reg);
        break;
    case 0x0e: meg->re[meg->reg] = val; break;
    case 0x0f: meg->rf[meg->reg] = val; break;
    case 0x12:
        meg->offset[meg->reg] = (int16_t)(((uint16_t)meg->offset[meg->reg] & 0x00ffu) | ((uint16_t)v << 8));
        meg_mark_offset_dirty(meg, meg->reg);
        break;
    case 0x13:
        meg->offset[meg->reg] = (int16_t)(((uint16_t)meg->offset[meg->reg] & 0xff00u) | (uint16_t)v);
        meg_mark_offset_dirty(meg, meg->reg);
        break;
    case 0x14:
        meg->r14[meg->reg] = val;
        switch (meg->reg) {
        case 0: meg->dirty_chorus = true; break;
        case 1: meg->dirty_variation = true; break;
        case 2:
            meg->dirty_variation = true;
            meg->dirty_dist2 = true;
            break;
        case 3: meg->dirty_dist3 = true; break;
        case 4: meg->dirty_reverb = true; break;
        default: break;
        }
        break;
    case 0x15:
        meg->r15 = v;
        meg_commit_lfo(meg, v);
        break;
    case 0x16:
        meg->r16[meg->reg] = val;
        if (meg->reg == 0)      meg->dirty_chorus = true;
        else if (meg->reg == 1) meg->dirty_variation = true;
        break;
    case 0x17:
        meg->r17[meg->reg] = val;
        meg_mark_lfo_dirty(meg, meg->reg);
        break;
    case 0x18:
        meg->r18[meg->reg] = val;
        meg_mark_lfo_dirty(meg, meg->reg);
        break;
    default:
        break;
    }
}

void vl_meg_set_enabled(VlMeg *meg, bool enabled) {
    if (meg)
        meg->bypass = !enabled;
}

bool vl_meg_is_enabled(const VlMeg *meg) {
    return meg ? !meg->bypass : false;
}

void vl_meg_process(VlMeg *meg, float dry_in, float *out_l_ptr, float *out_r_ptr) {
    if (!meg) {
        if (out_l_ptr) *out_l_ptr = dry_in;
        if (out_r_ptr) *out_r_ptr = dry_in;
        return;
    }
    if (meg->bypass || !meg->mixer_initialized) {
        meg->last_l = dry_in;
        meg->last_r = dry_in;
        if (out_l_ptr) *out_l_ptr = dry_in;
        if (out_r_ptr) *out_r_ptr = dry_in;
        return;
    }

    meg_refresh_if_dirty(meg);

    float in = meg_sanitize(dry_in);

    /* ---- Block 3: Voice Input Distortion / 3-Band EQ (c[0x88..0x9f]) ---- */
    float g_blk3_in  = meg_g(meg, 0x25);
    float g_blk3_dry = meg_g(meg, 0x75);
    float g_blk3_wet = meg_g(meg, 0x7d);
    float blk3_out = 0.0f;
    if (g_blk3_in > 0.0f) {
        float blk3_in = in * g_blk3_in;
        float blk3_wet = g_blk3_wet > 0.0f ? dist_process(&meg->dist3, blk3_in) : 0.0f;
        blk3_out = blk3_in * g_blk3_dry + blk3_wet * g_blk3_wet;
    }

    /* ---- Block 1: Variation ---- */
    float var_in_l = in * meg_g(meg, 0x10) + blk3_out * meg_g(meg, 0x1d);
    float var_in_r = in * meg_g(meg, 0x11) + blk3_out * meg_g(meg, 0x2d);
    float g_var_gate_l = meg_g(meg, 0x67), g_var_gate_r = meg_g(meg, 0x6f);
    float g_var_dry_l  = meg_g(meg, 0x72), g_var_dry_r  = meg_g(meg, 0x73);
    float g_var_wet_l  = meg_g(meg, 0x7a), g_var_wet_r  = meg_g(meg, 0x7b);
    float var_wet_l = 0.0f, var_wet_r = 0.0f;
    if (g_var_gate_l > 0.0f || g_var_gate_r > 0.0f) {
        var_process(&meg->variation, var_in_l * g_var_gate_l, var_in_r * g_var_gate_r);
        float pg = var_program_gain(&meg->variation);
        var_wet_l = meg->variation.out_l * pg;
        var_wet_r = meg->variation.out_r * pg;
    }
    float var_out_l = var_in_l * g_var_dry_l + var_wet_l * g_var_wet_l;
    float var_out_r = var_in_r * g_var_dry_r + var_wet_r * g_var_wet_r;

    /* ---- Block 2: Variation Dist / AmpSim / 3BEQ / 2BEQ-R / Wah (c[0x70..0x87]) ---- */
    float blk2_out = 0.0f;
    bool r14b1 = (meg->r14[1] != 0);
    float g_blk2_dry = meg_g(meg, 0x74), g_blk2_wet = meg_g(meg, 0x7c);
    float g2a = meg_g(meg, 0x2a), g2b = meg_g(meg, 0x2b), g21 = meg_g(meg, 0x21);
    bool blk2_used = (meg->r14[2] != 0) || g_blk2_wet > 0.0f || g2a > 0.0f || g2b > 0.0f || g21 > 0.0f;
    if (blk2_used) {
        float blk2_in;
        if (r14b1) {
            blk2_in = in * g21 * MEG_PROGRAM_GAIN;
        } else if (g2a > 0.0f || g2b > 0.0f) {
            blk2_in = var_out_l * g2a + var_out_r * g2b;
        } else {
            blk2_in = 0.5f * (var_out_l + var_out_r);
        }
        float blk2_wet = g_blk2_wet > 0.0f ? dist_process(&meg->dist2, blk2_in) : 0.0f;
        blk2_out = blk2_in * g_blk2_dry + blk2_wet * g_blk2_wet;
    }

    /* ---- Block 0: Chorus ---- */
    float cho_in_l = in * meg_g(meg, 0x04) + var_out_l * meg_g(meg, 0x0a) + blk2_out * meg_g(meg, 0x0c) + blk3_out * meg_g(meg, 0x0d);
    float cho_in_r = in * meg_g(meg, 0x04) + var_out_r * meg_g(meg, 0x0b) + blk2_out * meg_g(meg, 0x0c) + blk3_out * meg_g(meg, 0x0d);
    float g_cho_gate_l = meg_g(meg, 0x66), g_cho_gate_r = meg_g(meg, 0x6e);
    float cho_wet_l = 0.0f, cho_wet_r = 0.0f;
    if (g_cho_gate_l > 0.0f || g_cho_gate_r > 0.0f) {
        mod_process(&meg->chorus, cho_in_l * g_cho_gate_l, cho_in_r * g_cho_gate_r);
        cho_wet_l = meg->chorus.out_l * MEG_PROGRAM_GAIN;
        cho_wet_r = meg->chorus.out_r * MEG_PROGRAM_GAIN;
    }
    float cho_out_l = cho_in_l * meg_g(meg, 0x70) + cho_wet_l * meg_g(meg, 0x78);
    float cho_out_r = cho_in_r * meg_g(meg, 0x71) + cho_wet_r * meg_g(meg, 0x79);

    /* ---- Block 4: System Reverb ---- */
    float mono_rev_send = in * meg_g(meg, 0x32) + blk2_out * meg_g(meg, 0x3c) + blk3_out * meg_g(meg, 0x3d);
    float rev_in_l = 0.5f * mono_rev_send + cho_out_l * meg_g(meg, 0x38) + var_out_l * meg_g(meg, 0x3a);
    float rev_in_r = 0.5f * mono_rev_send + cho_out_r * meg_g(meg, 0x39) + var_out_r * meg_g(meg, 0x3b);
    float rev_out_l = 0.0f, rev_out_r = 0.0f;
    float g_rev_gate_l = meg_g(meg, 0x7e), g_rev_gate_r = meg_g(meg, 0x7f);
    if (g_rev_gate_l > 0.0f || g_rev_gate_r > 0.0f) {
        rev_process(&meg->reverb, rev_in_l, rev_in_r);
        rev_out_l = meg->reverb.out_l * g_rev_gate_l;
        rev_out_r = meg->reverb.out_r * g_rev_gate_r;
    }

    /* ---- DAC Stereo Output Sum ---- */
    float out_l = in * meg_g(meg, 0x46) + cho_out_l * meg_g(meg, 0x48) + var_out_l * meg_g(meg, 0x4a)
                + blk2_out * meg_g(meg, 0x4c) + blk3_out * meg_g(meg, 0x4d) + rev_out_l * meg_g(meg, 0x4e);
    float out_r = in * meg_g(meg, 0x57) + cho_out_r * meg_g(meg, 0x59) + var_out_r * meg_g(meg, 0x5b)
                + blk2_out * meg_g(meg, 0x5c) + blk3_out * meg_g(meg, 0x5d) + rev_out_r * meg_g(meg, 0x5f);

    out_l = meg_soft_limit(out_l * MEG_SQRT2);
    out_r = meg_soft_limit(out_r * MEG_SQRT2);

    meg->last_l = meg_sanitize(out_l);
    meg->last_r = meg_sanitize(out_r);
    meg->gains_seeded = true;

    if (out_l_ptr) *out_l_ptr = meg->last_l;
    if (out_r_ptr) *out_r_ptr = meg->last_r;
}

void vl_meg_process_block(VlMeg *meg, const float *mono_in, float *left_out, float *right_out, int count) {
    for (int i = 0; i < count; i++) {
        vl_meg_process(meg, mono_in[i], &left_out[i], &right_out[i]);
    }
}
