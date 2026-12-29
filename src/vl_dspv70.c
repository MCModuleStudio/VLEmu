#include "vl_dspv70.h"

#include <math.h>
#include <string.h>

bool vl_dspv70_init(VlDspV70 *d) {
    if (!d) return false;
    memset(d, 0, sizeof(*d));
    return vl_dspv_core_init_default(&d->core, VL_DSPV_MEMORY_32K, VL_DSPV_READ_DELAY_8_BITS);
}

void vl_dspv70_free(VlDspV70 *d) {
    if (!d) return;
    vl_dspv_core_free(&d->core);
}

void vl_dspv70_reset(VlDspV70 *d) {
    if (!d) return;
    vl_dspv_core_reset(&d->core);
    memset(d->buffer, 0, sizeof(d->buffer));
    d->status = 0;
    d->commands = 0;
    d->words = 0;
    d->data_writes = 0;
    d->starts = 0;
    d->uploads = 0;
}

uint16_t vl_dspv70_read16(VlDspV70 *d, uint32_t offset) {
    uint32_t off = offset & 0x7eu;
    if (off == 0x02) {
        d->status ^= 0xffffu;
        return d->status;
    }
    if (off == 0x38) return (uint16_t)vl_dspv_core_get_meter_high(&d->core);
    if (off == 0x3a) return (uint16_t)vl_dspv_core_get_meter_low(&d->core);
    if (off >= 0x40 && off < 0x80) return d->buffer[(off - 0x40) >> 1];
    return 0;
}

uint8_t vl_dspv70_read8(VlDspV70 *d, uint32_t offset) {
    uint16_t w = vl_dspv70_read16(d, offset & ~1u);
    return (offset & 1u) == 0 ? (uint8_t)(w >> 8) : (uint8_t)(w & 0xffu);
}

void vl_dspv70_write16(VlDspV70 *d, uint32_t offset, uint16_t val) {
    uint32_t off = offset & 0x7eu;
    vl_dspv_core_write(&d->core, (int)off, val);
    if (off >= 0x40 && off < 0x80) {
        d->buffer[(off - 0x40) >> 1] = val;
        return;
    }
    switch (off) {
    case 0x06: {
        int slot = val >> 13;
        int count = (val >> 8) & 31;
        if (count == 0) count = 32;
        d->commands++;
        d->words += (uint32_t)count;
        if (count == 32 && (val & 0xffu) == 0xe0 && slot == 0) {
            d->uploads++;
        }
        break;
    }
    case 0x24:
        d->data_writes++;
        break;
    case 0x32:
        if (val == 1) d->starts++;
        break;
    default:
        break;
    }
}

void vl_dspv70_write8(VlDspV70 *d, uint32_t offset, uint8_t val) {
    uint32_t aligned = offset & ~1u;
    uint16_t cur = vl_dspv70_read16(d, aligned);
    uint16_t next = (offset & 1u) == 0
        ? (uint16_t)(((uint16_t)val << 8) | (cur & 0xffu))
        : (uint16_t)((cur & 0xff00u) | val);
    vl_dspv70_write16(d, aligned, next);
}

float vl_dspv70_sample(VlDspV70 *d) {
    return ldexpf((float)vl_dspv_core_sample(&d->core), -d->core.frac);
}

void vl_dspv70_render(VlDspV70 *d, float *out, int offset, int count) {
    for (int i = 0; i < count; i++) {
        out[offset + i] = ldexpf((float)vl_dspv_core_sample(&d->core), -d->core.frac);
    }
}

bool vl_dspv70_is_running(const VlDspV70 *d) {
    return vl_dspv_core_is_running(&d->core);
}
