#ifndef VL_MACHINE_VL1_H
#define VL_MACHINE_VL1_H

#include <stdint.h>
#include <stdbool.h>
#include "vl_m68000.h"
#include "vl_tmp68301.h"
#include "vl_dspv_core.h"
#include "vl_t6963c.h"
#include "vl_fdc.h"
#include "vl_vl1_panel_hw.h"
#include "vl_ringbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VL1_CPU_CLOCK_HZ     16000000
#define VL1_SAMPLE_RATE      48000
#define VL1_ROM_SIZE         (1024 * 1024)
#define VL1_MAIN_RAM_BASE    0x440000u
#define VL1_MAIN_RAM_SIZE    0x080000u
#define VL1_SRAM_SAVE_OFFSET 0x000000u
#define VL1_SRAM_SAVE_SIZE   VL1_MAIN_RAM_SIZE
#define VL1_LEGACY_SRAM_SIZE 0x070000u
#define VL1_SLAVE1_RAM_BASE  0x500000u
#define VL1_SLAVE2_RAM_BASE  0x580000u
#define VL1_SLAVE_RAM_SIZE   0x040000u

typedef struct {
    VlDspVCore core;
    bool       forward_plane_order;
    uint16_t   reg04;
    uint16_t   reg26;
    int        program_upload_count;
    int        total_commands;
    int        total_words;
    int        data_writes;
    int        starts;
} Vl1DspV;

typedef struct {
    Vl1DspV slave1_dsp_a;
    Vl1DspV slave1_dsp_b;
    Vl1DspV slave2_dsp_a;
    Vl1DspV master_fx_dsp;

    volatile bool  fx_enabled;
    volatile float master_volume;
    volatile float peak_l;
    volatile float peak_r;

    float dc_prev_in_l, dc_prev_out_l;
    float dc_prev_in_r, dc_prev_out_r;
} Vl1AudioChain;

typedef struct Vl1Machine Vl1Machine;
struct Vl1Machine {
    uint8_t     *rom;
    uint8_t     *main_ram;
    uint8_t     *slave1_ram;
    uint8_t     *slave2_ram;

    VlTmp68301   master_periph;
    VlTmp68301   slave1_periph;
    VlTmp68301   slave2_periph;

    Vl1AudioChain audio;
    VlT6963C      lcd;
    VlFdc         fdc;
    Vl1PanelState panel_state;
    Vl1PanelHw    panel_hw;

    VlM68000      master_cpu;
    VlM68000      slave1_cpu;
    VlM68000      slave2_cpu;

    uint8_t       midi_backing[1 << 20];
    VlRingBuf     midi_rb;
    uint64_t      next_midi_cycle;
    uint64_t      cycle_accum;
    uint64_t      total_samples;

    uint32_t      last_master_pio_out;
    uint32_t      last_slave1_pio_out;
    uint32_t      last_slave2_pio_out;
    bool          slave1_released;
    bool          slave2_released;
    bool          slave1_ever_booted;
    bool          slave2_ever_booted;

    bool          fresh_boot;
    int           auto_select_phase;
    uint64_t      auto_select_target;
    volatile int  active_notes;
    char          sram_path[512];
};

bool vl1_load_rom(const char *explicit_path, uint8_t **out_rom);
bool vl1_machine_init(Vl1Machine *m, const char *rom_path);
void vl1_machine_free(Vl1Machine *m);
void vl1_machine_reset(Vl1Machine *m);
bool vl1_machine_save_sram(const Vl1Machine *m);
void vl1_machine_queue_midi(Vl1Machine *m, const uint8_t *msg, int len);
void vl1_machine_step_sample(Vl1Machine *m, float *out_l, float *out_r);
void vl1_machine_run_samples(Vl1Machine *m, int count);

#ifdef __cplusplus
}
#endif

#endif
