#ifndef VL_ENGINE_H
#define VL_ENGINE_H

#include <stdint.h>
#include <stdbool.h>
#include "vl_vl1_panel_hw.h"
#include "vl_vl70_hw.h"
#include "vl_smf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VL_ENGINE_MAX_VOLUME 4.0f

typedef enum {
    VL_MODEL_VL70M = 0,
    VL_MODEL_VL1   = 1
} VlModel;

typedef struct VlEngine VlEngine;

VlEngine *vl_engine_create(VlModel model, const char *rom_path);
void      vl_engine_destroy(VlEngine *eng);

VlModel   vl_engine_get_model(const VlEngine *eng);
int       vl_engine_get_sample_rate(const VlEngine *eng);

bool      vl_engine_start_audio(VlEngine *eng);
void      vl_engine_stop_and_save(VlEngine *eng);
bool      vl_engine_is_running(const VlEngine *eng);

void      vl_engine_run_samples(VlEngine *eng, int count);
/* Runs the VL70-m factory set if there is no battery RAM file yet. The audio thread does
 * this itself; call it before rendering offline. */
bool      vl_engine_prepare(VlEngine *eng);
/* Seconds the firmware needs from reset until it accepts MIDI. */
double    vl_engine_get_boot_sec(const VlEngine *eng);
void      vl_engine_render_stereo(VlEngine *eng, float *interleaved_lr, int frames);

int       vl_engine_list_midi_inputs(char names[][128], int max_count);
bool      vl_engine_select_midi_input(VlEngine *eng, int index); /* -1 = None */
bool      vl_engine_select_midi_input_by_name(VlEngine *eng, const char *substr);
int       vl_engine_get_selected_midi_input(const VlEngine *eng);

void      vl_engine_send_midi_bytes(VlEngine *eng, const uint8_t *msg, int len);
void      vl_engine_send_midi_note(VlEngine *eng, int note, int vel, bool on);
void      vl_engine_send_midi_cc(VlEngine *eng, int cc, int val);
void      vl_engine_send_midi_pitch_bend(VlEngine *eng, int val0to127);

bool      vl_engine_load_smf(VlEngine *eng, const char *path);
void      vl_engine_smf_set_paused(VlEngine *eng, bool paused);
bool      vl_engine_smf_is_paused(const VlEngine *eng);
void      vl_engine_smf_restart(VlEngine *eng);
bool      vl_engine_smf_is_active(const VlEngine *eng);
bool      vl_engine_smf_is_finished(const VlEngine *eng);
double    vl_engine_smf_get_position_sec(const VlEngine *eng);
double    vl_engine_smf_get_duration_sec(const VlEngine *eng);
const char *vl_engine_smf_get_name(const VlEngine *eng);

void        vl_engine_set_volume(VlEngine *eng, float vol);
float       vl_engine_get_volume(const VlEngine *eng);
void        vl_engine_set_fx_enabled(VlEngine *eng, bool enabled);
bool        vl_engine_is_fx_enabled(const VlEngine *eng);
void        vl_engine_set_auto_breath(VlEngine *eng, bool enabled);
bool        vl_engine_is_auto_breath(const VlEngine *eng);
float       vl_engine_get_peak_left(VlEngine *eng);
float       vl_engine_get_peak_right(VlEngine *eng);
bool        vl_engine_is_midi_activity(const VlEngine *eng);
const char *vl_engine_get_status(const VlEngine *eng);

/* Model-specific hardware/panel accessors (return NULL for wrong model) */
Vl1PanelState *vl_engine_get_vl1_panel_state(VlEngine *eng);
Vl70Panel     *vl_engine_get_vl70_panel(VlEngine *eng);
Vl70MuLcd     *vl_engine_get_vl70_lcd(VlEngine *eng);
const Vl70MuLcdSvg *vl_engine_get_vl70_svg(const VlEngine *eng);
const uint8_t *vl_engine_get_vl70_cgrom(const VlEngine *eng); /* 4096 bytes */

#ifdef __cplusplus
}
#endif

#endif
