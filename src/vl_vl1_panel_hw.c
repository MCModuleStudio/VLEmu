#include "vl_vl1_panel_hw.h"

#include <string.h>

#ifdef _WIN32
static uint64_t ps_now_ms(void) { return (uint64_t)GetTickCount64(); }
void vl1_panel_lock(Vl1PanelState *st) { if (st->cs_init) EnterCriticalSection(&st->cs); }
void vl1_panel_unlock(Vl1PanelState *st) { if (st->cs_init) LeaveCriticalSection(&st->cs); }
#else
#include <time.h>
static uint64_t ps_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u);
}
void vl1_panel_lock(Vl1PanelState *st) { (void)st; }
void vl1_panel_unlock(Vl1PanelState *st) { (void)st; }
#endif

#define BATTERY_HEALTHY_ADC 0xD8

static int clamp7(int v) {
    if (v < 0) return 0;
    if (v > 127) return 127;
    return v;
}

static int map_midi_to_key_idx(int midi_note) {
    int idx = midi_note - 0x30;
    if (idx < 0) idx = 0;
    if (idx > 48) idx = 48;
    return idx;
}

static void enqueue_bytes(Vl1PanelState *st, const uint8_t *bytes, int count) {
    vl1_panel_lock(st);
    for (int i = 0; i < count; i++) {
        if (st->sq_count < (int)sizeof(st->sub_cpu_queue)) {
            st->sub_cpu_queue[st->sq_tail] = bytes[i];
            st->sq_tail = (st->sq_tail + 1) % (int)sizeof(st->sub_cpu_queue);
            st->sq_count++;
        }
    }
    vl1_panel_unlock(st);
}

void vl1_panel_state_init(Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc) {
    memset(st, 0, sizeof(*st));
#ifdef _WIN32
    InitializeCriticalSection(&st->cs);
    st->cs_init = true;
#endif
    st->pitch_bend = 64;
    st->mod_wheel2 = 64;
    st->cs1 = 64;
    st->cs2 = 64;
    st->auto_breath = true;
    st->master_volume = 0.85f;
    st->contrast = 0.55f;
    st->fx_enabled = true;
    st->lcd = lcd;
    st->fdc = fdc;
}

void vl1_panel_state_destroy(Vl1PanelState *st) {
#ifdef _WIN32
    if (st->cs_init) {
        DeleteCriticalSection(&st->cs);
        st->cs_init = false;
    }
#else
    (void)st;
#endif
}

void vl1_panel_state_attach_hw(Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc) {
    st->lcd = lcd;
    st->fdc = fdc;
}

void vl1_panel_press_button(Vl1PanelState *st, Vl1Button btn) {
    uint8_t msg[2] = { 0x80, (uint8_t)btn };
    enqueue_bytes(st, msg, 2);
}

void vl1_panel_release_button(Vl1PanelState *st, Vl1Button btn) {
    uint8_t msg[2] = { 0x81, (uint8_t)btn };
    enqueue_bytes(st, msg, 2);
}

void vl1_panel_turn_data_dial(Vl1PanelState *st, int delta) {
    vl1_panel_lock(st);
    st->dial_delta += delta;
    vl1_panel_unlock(st);
}

void vl1_panel_press_key(Vl1PanelState *st, int midi_note, int velocity) {
    int vel = clamp7(velocity);
    if (vel == 0) {
        vl1_panel_release_key(st, midi_note);
        return;
    }
    int key_idx = map_midi_to_key_idx(midi_note);
    int travel = ((127 - vel) * 380) / 127 + 8;
    if (travel < 8) travel = 8;
    uint8_t msg[3] = {
        (uint8_t)(0xA4 + key_idx),
        (uint8_t)((travel >> 7) & 0x3F),
        (uint8_t)(travel & 0x7F)
    };
    enqueue_bytes(st, msg, 3);
}

void vl1_panel_release_key(Vl1PanelState *st, int midi_note) {
    int key_idx = map_midi_to_key_idx(midi_note);
    uint8_t msg[3] = { (uint8_t)(0xA4 + key_idx), 0x40, 0x00 };
    enqueue_bytes(st, msg, 3);
}

void vl1_panel_set_breath(Vl1PanelState *st, int v)     { st->breath = clamp7(v); }
void vl1_panel_set_pitch_bend(Vl1PanelState *st, int v) { st->pitch_bend = clamp7(v); }
void vl1_panel_set_mod_wheel1(Vl1PanelState *st, int v) { st->mod_wheel1 = clamp7(v); }
void vl1_panel_set_mod_wheel2(Vl1PanelState *st, int v) { st->mod_wheel2 = clamp7(v); }
void vl1_panel_set_cs1(Vl1PanelState *st, int v)        { st->cs1 = clamp7(v); }
void vl1_panel_set_cs2(Vl1PanelState *st, int v)        { st->cs2 = clamp7(v); }
void vl1_panel_set_aftertouch(Vl1PanelState *st, int v) { st->aftertouch = clamp7(v); }
void vl1_panel_set_foot_ctrl1(Vl1PanelState *st, int v) { st->foot_ctrl1 = clamp7(v); }
void vl1_panel_set_foot_ctrl2(Vl1PanelState *st, int v) { st->foot_ctrl2 = clamp7(v); }

void vl1_panel_set_auto_breath(Vl1PanelState *st, bool enabled) { st->auto_breath = enabled; }
bool vl1_panel_is_auto_breath(const Vl1PanelState *st) { return st->auto_breath; }

void vl1_panel_set_master_volume(Vl1PanelState *st, float vol) {
    if (vol < 0.0f) vol = 0.0f;
    if (vol > VL1_MAX_VOLUME) vol = VL1_MAX_VOLUME;
    st->master_volume = vol;
}
float vl1_panel_get_master_volume(const Vl1PanelState *st) { return st->master_volume; }

void vl1_panel_set_contrast(Vl1PanelState *st, float c) {
    if (c < 0.0f) c = 0.0f;
    if (c > 1.0f) c = 1.0f;
    st->contrast = c;
}
float vl1_panel_get_contrast(const Vl1PanelState *st) { return st->contrast; }

void vl1_panel_set_fx_enabled(Vl1PanelState *st, bool enabled) { st->fx_enabled = enabled; }
bool vl1_panel_is_fx_enabled(const Vl1PanelState *st) { return st->fx_enabled; }

void vl1_panel_notify_midi_activity(Vl1PanelState *st) {
    st->last_midi_activity_ms = ps_now_ms();
}

void vl1_panel_set_audio_peaks(Vl1PanelState *st, float left, float right) {
    if (left > st->peak_left) st->peak_left = left > 1.0f ? 1.0f : left;
    if (right > st->peak_right) st->peak_right = right > 1.0f ? 1.0f : right;
}

void vl1_panel_copy_lcd_pixels(const Vl1PanelState *st, uint8_t dst[VL_T6963C_PIXEL_COUNT]) {
    if (st->lcd) vl_t6963c_render_240x64(st->lcd, dst);
    else memset(dst, 0, VL_T6963C_PIXEL_COUNT);
}

int64_t vl1_panel_get_lcd_version(const Vl1PanelState *st) {
    return st->lcd ? vl_t6963c_get_frame_version(st->lcd) : 0;
}

bool vl1_panel_is_play_led(const Vl1PanelState *st)        { return (st->led_bank3 & 0x01) != 0; }
bool vl1_panel_is_edit_led(const Vl1PanelState *st)        { return (st->led_bank3 & 0x02) != 0; }
bool vl1_panel_is_utility_led(const Vl1PanelState *st)     { return (st->led_bank3 & 0x04) != 0; }
bool vl1_panel_is_octave_down_led(const Vl1PanelState *st) { return (st->led_bank3 & 0x08) != 0; }
bool vl1_panel_is_octave_up_led(const Vl1PanelState *st)   { return (st->led_bank3 & 0x10) != 0; }

int vl1_panel_get_bank_led_bits(const Vl1PanelState *st)  { return st->led_bank2 & 0xFF; }
int vl1_panel_get_voice_led_bits(const Vl1PanelState *st) {
    return (st->led_bank1 & 0xFF) | ((st->led_bank0 & 0xFF) << 8);
}

bool vl1_panel_is_midi_activity(const Vl1PanelState *st) {
    return (ps_now_ms() - st->last_midi_activity_ms) < 120u;
}

bool vl1_panel_is_fdd_activity(const Vl1PanelState *st) {
    return st->fdc ? vl_fdc_is_activity(st->fdc) : false;
}

float vl1_panel_take_peak_left(Vl1PanelState *st) {
    float p = st->peak_left;
    st->peak_left = 0.0f;
    return p;
}

float vl1_panel_take_peak_right(Vl1PanelState *st) {
    float p = st->peak_right;
    st->peak_right = 0.0f;
    return p;
}

const char *vl1_panel_get_mounted_disk_name(const Vl1PanelState *st) {
    return st->fdc ? vl_fdc_get_disk_name(st->fdc) : NULL;
}

bool vl1_panel_load_disk_image(Vl1PanelState *st, const char *path) {
    if (!st->fdc) return false;
    vl1_panel_lock(st);
    bool ok = vl_fdc_load_disk(st->fdc, path);
    vl1_panel_unlock(st);
    return ok;
}

void vl1_panel_eject_disk(Vl1PanelState *st) {
    if (!st->fdc) return;
    vl1_panel_lock(st);
    vl_fdc_eject_disk(st->fdc);
    vl1_panel_unlock(st);
}

static bool state_has_byte(Vl1PanelState *st) {
    vl1_panel_lock(st);
    bool has = st->sq_count > 0;
    vl1_panel_unlock(st);
    return has;
}

static int state_poll_byte(Vl1PanelState *st) {
    vl1_panel_lock(st);
    int b = -1;
    if (st->sq_count > 0) {
        b = st->sub_cpu_queue[st->sq_head];
        st->sq_head = (st->sq_head + 1) % (int)sizeof(st->sub_cpu_queue);
        st->sq_count--;
    }
    vl1_panel_unlock(st);
    return b;
}

static int state_consume_dial(Vl1PanelState *st) {
    vl1_panel_lock(st);
    int d = 0;
    if (st->dial_delta > 0) { st->dial_delta--; d = 1; }
    else if (st->dial_delta < 0) { st->dial_delta++; d = -1; }
    vl1_panel_unlock(st);
    return d;
}

static void state_reset_queues(Vl1PanelState *st) {
    vl1_panel_lock(st);
    st->sq_head = 0;
    st->sq_tail = 0;
    st->sq_count = 0;
    st->dial_delta = 0;
    st->led_bank0 = 0;
    st->led_bank1 = 0;
    st->led_bank2 = 0;
    st->led_bank3 = 0;
    vl1_panel_unlock(st);
}

static void state_update_led_bank(Vl1PanelState *st, int bank, int data) {
    int v = data & 0xFF;
    switch (bank) {
        case 0: st->led_bank0 = v; break;
        case 1: st->led_bank1 = v; break;
        case 2: st->led_bank2 = v; break;
        case 3: st->led_bank3 = v; break;
        default: break;
    }
}

void vl1_panel_hw_init(Vl1PanelHw *hw, Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc) {
    memset(hw, 0, sizeof(*hw));
    hw->state = st;
    hw->lcd = lcd;
    hw->fdc = fdc;
    if (st) vl1_panel_state_attach_hw(st, lcd, fdc);
    vl1_panel_hw_reset(hw);
}

void vl1_panel_hw_reset(Vl1PanelHw *hw) {
    hw->last_led_write = 0;
    hw->sub_cpu_irq_pending = false;
    hw->last_sub_cpu_byte = 0;
    hw->last_parallel_out = 0x8000;
    hw->adc_mux = 0x0F;
    hw->adc_result = BATTERY_HEALTHY_ADC;
    hw->adc_eoc = true;
    hw->dial_pulse_latched = false;
    hw->dial_dir_cw = true;
    if (hw->state) state_reset_queues(hw->state);
}

void vl1_panel_hw_write_led_latch(Vl1PanelHw *hw, uint16_t val16) {
    int data = val16 & 0xFF;
    int strobes = (val16 >> 8) & 0x0F;
    int prev_strobes = (hw->last_led_write >> 8) & 0x0F;
    int rising = strobes & ~prev_strobes;
    if (hw->state && rising != 0) {
        for (int bank = 0; bank < 4; bank++) {
            if (rising & (1 << bank)) {
                state_update_led_bank(hw->state, bank, data);
            }
        }
    }
    hw->last_led_write = val16;
}

uint8_t vl1_panel_hw_read_sub_cpu_byte(Vl1PanelHw *hw) {
    hw->sub_cpu_irq_pending = false;
    if (hw->state) {
        int next = state_poll_byte(hw->state);
        if (next >= 0) hw->last_sub_cpu_byte = next;
    }
    return (uint8_t)(hw->last_sub_cpu_byte & 0xFF);
}

bool vl1_panel_hw_has_sub_cpu_byte(Vl1PanelHw *hw) {
    return hw->state ? state_has_byte(hw->state) : false;
}

void vl1_panel_hw_poll_sub_cpu_irq(Vl1PanelHw *hw, void (*trigger_int1)(void *ctx), void *ctx) {
    if (!hw->sub_cpu_irq_pending && hw->state && state_has_byte(hw->state)) {
        hw->sub_cpu_irq_pending = true;
        if (trigger_int1) trigger_int1(ctx);
    }
}

uint8_t vl1_panel_hw_read_adc(const Vl1PanelHw *hw) {
    return (uint8_t)(hw->adc_result & 0xFF);
}

uint16_t vl1_panel_hw_get_parallel_input(Vl1PanelHw *hw, uint16_t current_out) {
    (void)current_out;
    uint16_t in = 0;
    if (hw->adc_eoc) in |= 0x0020u;
    if (hw->fdc && vl_fdc_is_inserted(hw->fdc)) in |= 0x0800u;
    if (!hw->dial_pulse_latched && hw->state) {
        int step = state_consume_dial(hw->state);
        if (step != 0) {
            hw->dial_pulse_latched = true;
            hw->dial_dir_cw = (step > 0);
        }
    }
    if (hw->dial_pulse_latched) {
        in |= 0x2000u;
        if (!hw->dial_dir_cw) in |= 0x4000u;
    }
    return in;
}

static int sample_adc_ch(const Vl1PanelState *st, int mux) {
    if (!st) return (mux == 0x0F) ? BATTERY_HEALTHY_ADC : 0x80;
    switch (mux & 0x0F) {
        case 0x00: {
            int inv = 255 - (st->breath * 2);
            return inv < 0 ? 0 : (inv > 255 ? 255 : inv);
        }
        case 0x01: return st->aftertouch * 2 > 255 ? 255 : st->aftertouch * 2;
        case 0x02: return st->cs2 * 2 > 255 ? 255 : st->cs2 * 2;
        case 0x03: return st->cs1 * 2 > 255 ? 255 : st->cs1 * 2;
        case 0x04: return st->pitch_bend * 2 > 255 ? 255 : st->pitch_bend * 2;
        case 0x06: return st->mod_wheel1 * 2 > 255 ? 255 : st->mod_wheel1 * 2;
        case 0x08: return st->mod_wheel2 * 2 > 255 ? 255 : st->mod_wheel2 * 2;
        case 0x0A: return st->foot_ctrl1 * 2 > 255 ? 255 : st->foot_ctrl1 * 2;
        case 0x0C: return st->foot_ctrl2 * 2 > 255 ? 255 : st->foot_ctrl2 * 2;
        case 0x0F: return BATTERY_HEALTHY_ADC;
        default:   return 0x00;
    }
}

void vl1_panel_hw_on_parallel_output(Vl1PanelHw *hw, uint16_t output) {
    bool prev_start = (hw->last_parallel_out & 0x0010) != 0;
    bool cur_start = (output & 0x0010) != 0;
    if (!prev_start && cur_start) {
        hw->adc_mux = output & 0x0F;
        hw->adc_result = sample_adc_ch(hw->state, hw->adc_mux);
        hw->adc_eoc = true;
    }
    if ((output & 0x8000u) == 0) {
        hw->dial_pulse_latched = false;
    }
    hw->last_parallel_out = output;
}
