#ifndef VL_DSPV70_H
#define VL_DSPV70_H

#include <stdbool.h>
#include <stdint.h>
#include "vl_dspv_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VlDspV70 {
    VlDspVCore core;
    uint16_t buffer[32];
    uint16_t status;
    uint32_t commands;
    uint32_t words;
    uint32_t data_writes;
    uint32_t starts;
    uint32_t uploads;
} VlDspV70;

bool vl_dspv70_init(VlDspV70 *d);
void vl_dspv70_free(VlDspV70 *d);
void vl_dspv70_reset(VlDspV70 *d);

uint8_t vl_dspv70_read8(VlDspV70 *d, uint32_t offset);
uint16_t vl_dspv70_read16(VlDspV70 *d, uint32_t offset);
void vl_dspv70_write8(VlDspV70 *d, uint32_t offset, uint8_t val);
void vl_dspv70_write16(VlDspV70 *d, uint32_t offset, uint16_t val);

float vl_dspv70_sample(VlDspV70 *d);
void vl_dspv70_render(VlDspV70 *d, float *out, int offset, int count);
bool vl_dspv70_is_running(const VlDspV70 *d);

#ifdef __cplusplus
}
#endif

#endif
