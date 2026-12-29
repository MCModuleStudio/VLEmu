#ifndef VL_M68000_H
#define VL_M68000_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    void *ctx;
    uint8_t (*read8)(void *ctx, uint32_t addr);
    uint16_t (*read16)(void *ctx, uint32_t addr);
    uint32_t (*read32)(void *ctx, uint32_t addr);
    void (*write8)(void *ctx, uint32_t addr, uint8_t val);
    void (*write16)(void *ctx, uint32_t addr, uint16_t val);
    void (*write32)(void *ctx, uint32_t addr, uint32_t val);
    int (*irq_ack)(void *ctx, int level); /* returns vector 0..255, or -1 for autovector */
} VlBus68k;

typedef struct VlM68000 {
    VlBus68k bus;
    uint32_t d[8];
    uint32_t a[8];
    uint32_t usp;
    uint32_t ssp;
    uint32_t pc;
    uint16_t sr;
    bool halted;
    bool stopped;
    int irq_level;
    bool nmi_pending;
    int cycle_overshoot;
    uint64_t total_cycles;
} VlM68000;

void vl_m68k_init(VlM68000 *cpu, VlBus68k bus);
void vl_m68k_reset(VlM68000 *cpu);
void vl_m68k_set_halted(VlM68000 *cpu, bool halted);
bool vl_m68k_is_halted(const VlM68000 *cpu);
void vl_m68k_set_irq_level(VlM68000 *cpu, int level);
int vl_m68k_step(VlM68000 *cpu);
void vl_m68k_run_cycles(VlM68000 *cpu, int cycles);
uint32_t vl_m68k_get_pc(const VlM68000 *cpu);
uint16_t vl_m68k_get_sr(const VlM68000 *cpu);
uint32_t vl_m68k_get_d(const VlM68000 *cpu, int n);
uint32_t vl_m68k_get_a(const VlM68000 *cpu, int n);
uint64_t vl_m68k_get_cycles(const VlM68000 *cpu);

#endif
