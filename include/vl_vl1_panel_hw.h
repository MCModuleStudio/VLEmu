#ifndef VL_VL1_PANEL_HW_H
#define VL_VL1_PANEL_HW_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "vl_t6963c.h"
#include "vl_fdc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VL1_MAX_VOLUME 4.0f

typedef enum {
    VL1_BTN_OCTAVE_DOWN = 0x00,
    VL1_BTN_OCTAVE_UP   = 0x01,
    VL1_BTN_PLAY        = 0x02,
    VL1_BTN_EDIT        = 0x03,
    VL1_BTN_UTILITY     = 0x04,
    VL1_BTN_COPY        = 0x05,
    VL1_BTN_STORE       = 0x06,
    VL1_BTN_DEC_NO      = 0x07,
    VL1_BTN_UP          = 0x08,
    VL1_BTN_INC_YES     = 0x09,
    VL1_BTN_LEFT        = 0x0A,
    VL1_BTN_DOWN        = 0x0B,
    VL1_BTN_RIGHT       = 0x0C,
    VL1_BTN_EXIT        = 0x0E,
    VL1_BTN_ENTER_SOUND = 0x0F,
    VL1_BTN_F1          = 0x10,
    VL1_BTN_F2          = 0x11,
    VL1_BTN_F3          = 0x12,
    VL1_BTN_F4          = 0x13,
    VL1_BTN_F5          = 0x14,
    VL1_BTN_F6          = 0x15,
    VL1_BTN_F7          = 0x16,
    VL1_BTN_F8          = 0x17,
    VL1_BTN_BANK_1      = 0x18,
    VL1_BTN_BANK_2      = 0x19,
    VL1_BTN_BANK_3      = 0x1A,
    VL1_BTN_BANK_4      = 0x1C,
    VL1_BTN_BANK_5      = 0x1D,
    VL1_BTN_BANK_6      = 0x1E,
    VL1_BTN_BANK_7      = 0x1F,
    VL1_BTN_BANK_8      = 0x20,
    VL1_BTN_VOICE_1     = 0x21,
    VL1_BTN_VOICE_2     = 0x22,
    VL1_BTN_VOICE_3     = 0x23,
    VL1_BTN_VOICE_4     = 0x24,
    VL1_BTN_VOICE_5     = 0x25,
    VL1_BTN_VOICE_6     = 0x26,
    VL1_BTN_VOICE_7     = 0x27,
    VL1_BTN_VOICE_8     = 0x28,
    VL1_BTN_VOICE_9     = 0x2A,
    VL1_BTN_VOICE_10    = 0x2B,
    VL1_BTN_VOICE_11    = 0x2C,
    VL1_BTN_VOICE_12    = 0x2D,
    VL1_BTN_VOICE_13    = 0x2E,
    VL1_BTN_VOICE_14    = 0x2F,
    VL1_BTN_VOICE_15    = 0x30,
    VL1_BTN_VOICE_16    = 0x31
} Vl1Button;

typedef struct {
#ifdef _WIN32
    CRITICAL_SECTION cs;
    bool cs_init;
#endif
    uint8_t sub_cpu_queue[1024];
    int sq_head;
    int sq_tail;
    int sq_count;
    int dial_delta;

    volatile int breath;
    volatile int pitch_bend;
    volatile int mod_wheel1;
    volatile int mod_wheel2;
    volatile int cs1;
    volatile int cs2;
    volatile int aftertouch;
    volatile int foot_ctrl1;
    volatile int foot_ctrl2;

    volatile bool auto_breath;
    volatile float master_volume;
    volatile float contrast;
    volatile bool fx_enabled;

    volatile int led_bank0;
    volatile int led_bank1;
    volatile int led_bank2;
    volatile int led_bank3;

    volatile uint64_t last_midi_activity_ms;
    volatile float peak_left;
    volatile float peak_right;

    VlT6963C *lcd;
    VlFdc *fdc;
} Vl1PanelState;

typedef struct {
    Vl1PanelState *state;
    VlT6963C *lcd;
    VlFdc *fdc;

    int last_led_write;
    bool sub_cpu_irq_pending;
    int last_sub_cpu_byte;

    int last_parallel_out;
    int adc_mux;
    int adc_result;
    bool adc_eoc;

    bool dial_pulse_latched;
    bool dial_dir_cw;
} Vl1PanelHw;

void vl1_panel_state_init(Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc);
void vl1_panel_state_destroy(Vl1PanelState *st);
/* Guards state shared by the GUI and audio threads, including the floppy controller. */
void vl1_panel_lock(Vl1PanelState *st);
void vl1_panel_unlock(Vl1PanelState *st);
void vl1_panel_state_attach_hw(Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc);

void vl1_panel_press_button(Vl1PanelState *st, Vl1Button btn);
void vl1_panel_release_button(Vl1PanelState *st, Vl1Button btn);
void vl1_panel_turn_data_dial(Vl1PanelState *st, int delta);
void vl1_panel_press_key(Vl1PanelState *st, int midi_note, int velocity);
void vl1_panel_release_key(Vl1PanelState *st, int midi_note);

void vl1_panel_set_breath(Vl1PanelState *st, int v0to127);
void vl1_panel_set_pitch_bend(Vl1PanelState *st, int v0to127);
void vl1_panel_set_mod_wheel1(Vl1PanelState *st, int v0to127);
void vl1_panel_set_mod_wheel2(Vl1PanelState *st, int v0to127);
void vl1_panel_set_cs1(Vl1PanelState *st, int v0to127);
void vl1_panel_set_cs2(Vl1PanelState *st, int v0to127);
void vl1_panel_set_aftertouch(Vl1PanelState *st, int v0to127);
void vl1_panel_set_foot_ctrl1(Vl1PanelState *st, int v0to127);
void vl1_panel_set_foot_ctrl2(Vl1PanelState *st, int v0to127);

void vl1_panel_set_auto_breath(Vl1PanelState *st, bool enabled);
bool vl1_panel_is_auto_breath(const Vl1PanelState *st);
void vl1_panel_set_master_volume(Vl1PanelState *st, float vol);
float vl1_panel_get_master_volume(const Vl1PanelState *st);
void vl1_panel_set_contrast(Vl1PanelState *st, float contrast);
float vl1_panel_get_contrast(const Vl1PanelState *st);
void vl1_panel_set_fx_enabled(Vl1PanelState *st, bool enabled);
bool vl1_panel_is_fx_enabled(const Vl1PanelState *st);
void vl1_panel_notify_midi_activity(Vl1PanelState *st);
void vl1_panel_set_audio_peaks(Vl1PanelState *st, float left, float right);

void vl1_panel_copy_lcd_pixels(const Vl1PanelState *st, uint8_t dst[VL_T6963C_PIXEL_COUNT]);
int64_t vl1_panel_get_lcd_version(const Vl1PanelState *st);
bool vl1_panel_is_play_led(const Vl1PanelState *st);
bool vl1_panel_is_edit_led(const Vl1PanelState *st);
bool vl1_panel_is_utility_led(const Vl1PanelState *st);
bool vl1_panel_is_octave_down_led(const Vl1PanelState *st);
bool vl1_panel_is_octave_up_led(const Vl1PanelState *st);
int vl1_panel_get_bank_led_bits(const Vl1PanelState *st);
int vl1_panel_get_voice_led_bits(const Vl1PanelState *st);
bool vl1_panel_is_midi_activity(const Vl1PanelState *st);
bool vl1_panel_is_fdd_activity(const Vl1PanelState *st);
float vl1_panel_take_peak_left(Vl1PanelState *st);
float vl1_panel_take_peak_right(Vl1PanelState *st);
const char *vl1_panel_get_mounted_disk_name(const Vl1PanelState *st);
bool vl1_panel_load_disk_image(Vl1PanelState *st, const char *path);
void vl1_panel_eject_disk(Vl1PanelState *st);

void vl1_panel_hw_init(Vl1PanelHw *hw, Vl1PanelState *st, VlT6963C *lcd, VlFdc *fdc);
void vl1_panel_hw_reset(Vl1PanelHw *hw);
void vl1_panel_hw_write_led_latch(Vl1PanelHw *hw, uint16_t val16);
uint8_t vl1_panel_hw_read_sub_cpu_byte(Vl1PanelHw *hw);
bool vl1_panel_hw_has_sub_cpu_byte(Vl1PanelHw *hw);
void vl1_panel_hw_poll_sub_cpu_irq(Vl1PanelHw *hw, void (*trigger_int1)(void *ctx), void *ctx);
uint8_t vl1_panel_hw_read_adc(const Vl1PanelHw *hw);
uint16_t vl1_panel_hw_get_parallel_input(Vl1PanelHw *hw, uint16_t current_out);
void vl1_panel_hw_on_parallel_output(Vl1PanelHw *hw, uint16_t output);

#ifdef __cplusplus
}
#endif

#endif
