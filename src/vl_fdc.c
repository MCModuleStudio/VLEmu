#include "vl_fdc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static uint64_t fdc_now_ms(void) {
    return (uint64_t)GetTickCount64();
}
#else
#include <time.h>
static uint64_t fdc_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u);
}
#endif

#define MSR_RQM 0x80
#define MSR_DIO 0x40
#define MSR_EXM 0x20
#define MSR_CB  0x10

void vl_fdc_init(VlFdc *fdc) {
    memset(fdc, 0, sizeof(*fdc));
    vl_fdc_reset(fdc);
}

void vl_fdc_free(VlFdc *fdc) {
    free(fdc->data_buf);
    free(fdc->disk_image);
    memset(fdc, 0, sizeof(*fdc));
}

void vl_fdc_reset(VlFdc *fdc) {
    fdc->cmd_len = 0;
    fdc->cmd_expected = 0;
    fdc->res_len = 0;
    fdc->res_pos = 0;
    free(fdc->data_buf);
    fdc->data_buf = NULL;
    fdc->data_len = 0;
    fdc->data_pos = 0;
    fdc->in_exec_read = false;
    fdc->mode_reg = 0xD2;
    fdc->current_track = 0;
    fdc->seek_complete = false;
    fdc->motor_on = false;
}

static void fdc_touch(VlFdc *fdc) {
    fdc->last_activity_ms = fdc_now_ms();
}

static const char *fdc_basename(const char *path) {
    const char *p = path;
    for (const char *q = path; *q; q++) {
        if (*q == '/' || *q == '\\') p = q + 1;
    }
    return p;
}

bool vl_fdc_load_disk(VlFdc *fdc, const char *path) {
    if (!fdc || !path) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return false;
    }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return false;
    }

    free(fdc->disk_image);
    fdc->disk_image = buf;
    fdc->disk_size = (size_t)sz;
    const char *bn = fdc_basename(path);
    size_t bl = strlen(bn);
    if (bl >= sizeof(fdc->disk_name)) bl = sizeof(fdc->disk_name) - 1;
    memcpy(fdc->disk_name, bn, bl);
    fdc->disk_name[bl] = '\0';
    fdc->disk_changed = true;
    fdc->current_track = 0;
    fdc_touch(fdc);
    return true;
}

void vl_fdc_eject_disk(VlFdc *fdc) {
    free(fdc->disk_image);
    fdc->disk_image = NULL;
    fdc->disk_size = 0;
    fdc->disk_name[0] = '\0';
    fdc->disk_changed = true;
    fdc->current_track = 0;
}

bool vl_fdc_is_inserted(const VlFdc *fdc) {
    return fdc && fdc->disk_image != NULL;
}

const char *vl_fdc_get_disk_name(const VlFdc *fdc) {
    return (fdc && fdc->disk_name[0] != '\0') ? fdc->disk_name : NULL;
}

bool vl_fdc_is_activity(const VlFdc *fdc) {
    if (!fdc) return false;
    if (fdc->motor_on) return true;
    return (fdc_now_ms() - fdc->last_activity_ms) < 250u;
}

uint8_t vl_fdc_read8(VlFdc *fdc, int offset) {
    int reg = offset & 7;
    if (reg == 1) {
        if (fdc->in_exec_read && fdc->data_pos < fdc->data_len) {
            return MSR_RQM | MSR_DIO | MSR_EXM | MSR_CB;
        }
        if (fdc->res_pos < fdc->res_len) {
            return MSR_RQM | MSR_DIO | MSR_CB;
        }
        if (fdc->cmd_expected > 0 && fdc->cmd_len > 0) {
            return MSR_RQM | MSR_CB;
        }
        return MSR_RQM;
    }
    if (reg == 3) {
        fdc_touch(fdc);
        if (fdc->in_exec_read && fdc->data_pos < fdc->data_len) {
            uint8_t v = fdc->data_buf[fdc->data_pos++];
            if (fdc->data_pos >= fdc->data_len) {
                fdc->in_exec_read = false;
            }
            return v;
        }
        if (fdc->res_pos < fdc->res_len) {
            uint8_t v = fdc->res_buf[fdc->res_pos++];
            if (fdc->res_pos >= fdc->res_len) {
                fdc->res_len = 0;
                fdc->res_pos = 0;
            }
            return v;
        }
        return 0x00;
    }
    if (reg == 5) {
        uint8_t st = 0x00;
        if (fdc->disk_image != NULL) {
            st |= 0x20;
            if (fdc->disk_size > 800000u) st |= 0x04;
        }
        if (fdc->current_track == 0) st |= 0x10;
        if (fdc->disk_changed) st |= 0x80;
        return st;
    }
    return 0xFF;
}

static int fdc_cmd_length(int cmd) {
    int op = cmd & 0x1F;
    if (cmd == 0x2B) return 4;
    switch (op) {
        case 0x03: return 3;
        case 0x04: return 2;
        case 0x07: return 2;
        case 0x08: return 1;
        case 0x0A: return 2;
        case 0x0F: return 3;
        case 0x05:
        case 0x06:
        case 0x0C: return 9;
        case 0x0D: return 6;
        default:   return 1;
    }
}

static void fdc_push_res(VlFdc *fdc, int b) {
    if (fdc->res_len < (int)sizeof(fdc->res_buf)) {
        fdc->res_buf[fdc->res_len++] = (uint8_t)(b & 0xFF);
    }
}

static void fdc_exec_cmd(VlFdc *fdc) {
    int cmd = fdc->cmd_buf[0];
    int op = cmd & 0x1F;
    fdc->res_len = 0;
    fdc->res_pos = 0;
    fdc->in_exec_read = false;

    if (cmd == 0x2B || op == 0x03) {
        return;
    }
    switch (op) {
        case 0x04: {
            int hdus = fdc->cmd_buf[1] & 0x07;
            int st3 = hdus | 0x28;
            if (fdc->current_track == 0) st3 |= 0x10;
            if (!fdc->disk_image) st3 &= ~0x20;
            fdc_push_res(fdc, st3);
            break;
        }
        case 0x07:
            fdc->current_track = 0;
            fdc->seek_complete = true;
            fdc->disk_changed = false;
            break;
        case 0x0F:
            fdc->current_track = fdc->cmd_buf[2];
            fdc->seek_complete = true;
            fdc->disk_changed = false;
            break;
        case 0x08:
            if (fdc->seek_complete) {
                fdc->seek_complete = false;
                fdc_push_res(fdc, 0x20);
                fdc_push_res(fdc, fdc->current_track);
            } else {
                fdc_push_res(fdc, 0x80);
            }
            break;
        case 0x0A:
            if (!fdc->disk_image) {
                fdc_push_res(fdc, 0x48);
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, fdc->current_track);
                fdc_push_res(fdc, 0);
                fdc_push_res(fdc, 1);
                fdc_push_res(fdc, 2);
            } else {
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, fdc->current_track);
                fdc_push_res(fdc, (fdc->cmd_buf[1] >> 2) & 1);
                fdc_push_res(fdc, 1);
                fdc_push_res(fdc, 2);
            }
            break;
        case 0x06: {
            int cyl = fdc->cmd_buf[2];
            int head = fdc->cmd_buf[3];
            int sec = fdc->cmd_buf[4];
            int n = fdc->cmd_buf[5];
            int eot = fdc->cmd_buf[6];
            int sec_size = 128 << (n < 5 ? n : 5);
            if (!fdc->disk_image) {
                fdc_push_res(fdc, 0x48 | ((head & 1) << 2));
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, 0x00);
                fdc_push_res(fdc, cyl);
                fdc_push_res(fdc, head);
                fdc_push_res(fdc, sec);
                fdc_push_res(fdc, n);
                break;
            }
            int spt = fdc->disk_size > 800000u ? 18 : 9;
            int count = (eot - sec + 1) > 1 ? (eot - sec + 1) : 1;
            size_t lba = (size_t)(((cyl * 2) + (head & 1)) * spt + (sec > 0 ? sec - 1 : 0));
            size_t byte_off = lba * (size_t)sec_size;
            size_t total_bytes = (size_t)count * (size_t)sec_size;
            free(fdc->data_buf);
            fdc->data_buf = (uint8_t *)calloc(total_bytes, 1);
            if (fdc->data_buf && byte_off < fdc->disk_size) {
                size_t avail = fdc->disk_size - byte_off;
                size_t copy = total_bytes < avail ? total_bytes : avail;
                memcpy(fdc->data_buf, fdc->disk_image + byte_off, copy);
            }
            fdc->data_len = fdc->data_buf ? total_bytes : 0;
            fdc->data_pos = 0;
            fdc->in_exec_read = (fdc->data_len > 0);
            fdc_push_res(fdc, (head & 1) << 2);
            fdc_push_res(fdc, 0x00);
            fdc_push_res(fdc, 0x00);
            fdc_push_res(fdc, cyl);
            fdc_push_res(fdc, head);
            fdc_push_res(fdc, sec + count);
            fdc_push_res(fdc, n);
            break;
        }
        default:
            fdc_push_res(fdc, 0x80);
            break;
    }
}

void vl_fdc_write8(VlFdc *fdc, int offset, uint8_t val) {
    int reg = offset & 7;
    if (reg == 1) {
        fdc->mode_reg = val;
        if (val == 0xD3) {
            fdc->cmd_len = 0;
            fdc->cmd_expected = 0;
            fdc->res_len = 0;
            fdc->res_pos = 0;
            fdc->in_exec_read = false;
            fdc->motor_on = false;
        } else if (val == 0xE2 || val == 0xE3) {
            fdc->motor_on = (val == 0xE3);
            fdc_touch(fdc);
        } else if (val == 0xD2) {
            fdc->motor_on = false;
        }
        return;
    }
    if (reg == 3) {
        fdc_touch(fdc);
        if (fdc->cmd_expected == 0) {
            fdc->cmd_buf[0] = val;
            fdc->cmd_len = 1;
            fdc->cmd_expected = fdc_cmd_length(val);
        } else if (fdc->cmd_len < (int)sizeof(fdc->cmd_buf)) {
            fdc->cmd_buf[fdc->cmd_len++] = val;
        }
        if (fdc->cmd_len >= fdc->cmd_expected) {
            fdc_exec_cmd(fdc);
            fdc->cmd_len = 0;
            fdc->cmd_expected = 0;
        }
    }
}
