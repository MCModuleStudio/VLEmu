#ifndef VL_FDC_H
#define VL_FDC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t cmd_buf[16];
    int cmd_len;
    int cmd_expected;

    uint8_t res_buf[16];
    int res_len;
    int res_pos;

    uint8_t *data_buf;
    size_t data_len;
    size_t data_pos;
    bool in_exec_read;

    int mode_reg;
    int current_track;
    bool seek_complete;
    bool motor_on;
    volatile uint64_t last_activity_ms;

    uint8_t *disk_image;
    size_t disk_size;
    char disk_name[260];
    bool disk_changed;
} VlFdc;

void vl_fdc_init(VlFdc *fdc);
void vl_fdc_free(VlFdc *fdc);
void vl_fdc_reset(VlFdc *fdc);
uint8_t vl_fdc_read8(VlFdc *fdc, int offset);
void vl_fdc_write8(VlFdc *fdc, int offset, uint8_t val);
bool vl_fdc_load_disk(VlFdc *fdc, const char *path);
void vl_fdc_eject_disk(VlFdc *fdc);
bool vl_fdc_is_inserted(const VlFdc *fdc);
const char *vl_fdc_get_disk_name(const VlFdc *fdc);
bool vl_fdc_is_activity(const VlFdc *fdc);

#ifdef __cplusplus
}
#endif

#endif
