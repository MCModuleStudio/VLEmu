#ifndef VL_MACHINE_VL70_H
#define VL_MACHINE_VL70_H

#include <stdint.h>
#include <stdbool.h>
#include "vl_h83002.h"
#include "vl_dspv70.h"
#include "vl_meg.h"
#include "vl_vl70_hw.h"
#include "vl_ringbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VL70_SAMPLE_RATE      44100
#define VL70_STEPS_PER_SECOND 5000000
#define VL70_RAM_BASE         0x200000u
#define VL70_RAM_SIZE         0x080000u
#define VL70_ROM_SIZE         0x200000u

typedef struct {
    VlH83002     cpu;
    VlDspV70     dsp;
    VlMeg       *meg;
    Vl70MuLcd    lcd;
    Vl70MuLcdSvg svg;
    Vl70Panel    panel;
    uint8_t      cgrom[4096];
    bool         has_svg;
    bool         has_cgrom;

    uint8_t     *rom;
    uint32_t     rom_size;
    uint8_t     *ram;

    volatile bool abort;    /* Makes vl70_machine_run_samples() return early */
    uint8_t      midi_backing[1 << 20];
    VlRingBuf    midi_rb;
    uint64_t     samples;
    uint64_t     next_midi_step;

    volatile bool  meg_enabled;
    volatile bool  auto_breath;
    volatile int   active_notes;
    volatile float volume;
    volatile float peak_l;
    volatile float peak_r;
    volatile uint32_t midi_led_until_ms;
    bool           blank_ram;
    bool           initialized;
    char           ram_path[512];
} Vl70Machine;

bool vl70_machine_init(Vl70Machine *m, const char *rom_path);
void vl70_machine_free(Vl70Machine *m);
void vl70_machine_reset(Vl70Machine *m);
bool vl70_machine_factory_set(Vl70Machine *m);
bool vl70_machine_save_ram(const Vl70Machine *m);
void vl70_machine_queue_midi(Vl70Machine *m, const uint8_t *msg, int len);
void vl70_machine_step_sample(Vl70Machine *m, float *out_l, float *out_r);
void vl70_machine_run_samples(Vl70Machine *m, int count);

#ifdef __cplusplus
}
#endif

#endif
