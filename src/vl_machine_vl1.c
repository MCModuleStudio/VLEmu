#include "vl_machine_vl1.h"
#include "vl_assets.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VL1_SLICE_CYCLES 32
#define VL1_DC_R         0.9992f
#define VL1_HIGH_NAME    "vl1v2h.ic26"
#define VL1_LOW_NAME     "vl1v2l.ic67"
#define VL1_HALF_SIZE    (512 * 1024)

static bool vl1_dspv_init(Vl1DspV *d, uint32_t mem_words, bool forward_plane_order) {
    memset(d, 0, sizeof(*d));
    d->forward_plane_order = forward_plane_order;
    return vl_dspv_core_init_default(&d->core, mem_words, VL_DSPV_READ_DELAY_24_BITS);
}

static void vl1_dspv_reset(Vl1DspV *d) {
    vl_dspv_core_reset(&d->core);
    d->reg04 = 0;
    d->reg26 = 0;
    d->program_upload_count = 0;
    d->total_commands = 0;
    d->total_words = 0;
    d->data_writes = 0;
    d->starts = 0;
}

static uint16_t vl1_dspv_read16(Vl1DspV *d, uint32_t offset) {
    uint32_t off = offset & 0x7Eu;
    switch (off) {
        case 0x00: return vl_dspv_core_is_halted(&d->core) ? 1u : 0u;
        case 0x02: return vl_dspv_core_is_halted(&d->core) ? 0x2000u : 0x0000u;
        case 0x04: return d->reg04;
        case 0x08: return (uint16_t)vl_dspv_core_get_mode_reg(&d->core);
        case 0x26: return d->reg26;
        case 0x34: return 0u;
        case 0x38: return (uint16_t)vl_dspv_core_get_meter_high(&d->core);
        case 0x3A: return (uint16_t)vl_dspv_core_get_meter_low(&d->core);
        default:
            if (off >= 0x40u && off < 0x80u) {
                return (uint16_t)vl_dspv_core_get_staging_word(&d->core, (int)((off - 0x40u) >> 1));
            }
            return 0u;
    }
}

static void vl1_dspv_write16(Vl1DspV *d, uint32_t offset, uint16_t val) {
    uint32_t off = offset & 0x7Eu;
    switch (off) {
        case 0x04: d->reg04 = val; return;
        case 0x26: d->reg26 = val; return;
        case 0x06: {
            int slot = (int)(val >> 13);
            int count = (int)((val >> 8) & 31u);
            if (count == 0) count = 32;
            d->total_commands++;
            d->total_words += count;
            int final_slot = d->forward_plane_order ? 7 : 0;
            if (count == 32 && (val & 0xFFu) == 0xE0u && slot == final_slot) {
                d->program_upload_count++;
            }
            break;
        }
        case 0x24: d->data_writes++; break;
        case 0x32: if (val == 1u) d->starts++; break;
        default: break;
    }
    vl_dspv_core_write(&d->core, (int)off, val);
}

static uint8_t vl1_dspv_read8(Vl1DspV *d, uint32_t offset) {
    uint16_t w = vl1_dspv_read16(d, offset & ~1u);
    return (offset & 1u) == 0 ? (uint8_t)(w >> 8) : (uint8_t)(w & 0xFFu);
}

static void vl1_dspv_write8(Vl1DspV *d, uint32_t offset, uint8_t val) {
    uint32_t aligned = offset & ~1u;
    uint16_t cur = vl1_dspv_read16(d, aligned);
    uint16_t next = (offset & 1u) == 0
        ? (uint16_t)(((uint16_t)val << 8) | (cur & 0xFFu))
        : (uint16_t)((cur & 0xFF00u) | val);
    vl1_dspv_write16(d, aligned, next);
}

static float vl1_sanitize(float v) {
    if (!isfinite(v)) return 0.0f;
    return fabsf(v) < 1e-24f ? 0.0f : v;
}

static float vl1_soft_limit(float x) {
    float ax = fabsf(x);
    if (ax <= 0.9f) return x;
    float over = ax - 0.9f;
    float limited = 0.9f + 0.1f * (over / (0.1f + over));
    return x < 0.0f ? -limited : limited;
}

static bool vl1_audio_init(Vl1AudioChain *c) {
    memset(c, 0, sizeof(*c));
    c->fx_enabled = true;
    c->master_volume = 1.0f;
    return vl1_dspv_init(&c->slave1_dsp_a, VL_DSPV_MEMORY_32K, false)
        && vl1_dspv_init(&c->slave1_dsp_b, VL_DSPV_MEMORY_32K, false)
        && vl1_dspv_init(&c->slave2_dsp_a, VL_DSPV_MEMORY_32K, false)
        && vl1_dspv_init(&c->master_fx_dsp, VL_DSPV_MEMORY_128K, true);
}

static void vl1_audio_reset(Vl1AudioChain *c) {
    vl1_dspv_reset(&c->slave1_dsp_a);
    vl1_dspv_reset(&c->slave1_dsp_b);
    vl1_dspv_reset(&c->slave2_dsp_a);
    vl1_dspv_reset(&c->master_fx_dsp);
    c->dc_prev_in_l = c->dc_prev_out_l = 0.0f;
    c->dc_prev_in_r = c->dc_prev_out_r = 0.0f;
    c->peak_l = c->peak_r = 0.0f;
}

static void vl1_audio_step_sample(Vl1AudioChain *c, float *out_l_ptr, float *out_r_ptr) {
    VlDspVCore *s1a = &c->slave1_dsp_a.core;
    VlDspVCore *s2a = &c->slave2_dsp_a.core;
    VlDspVCore *s1b = &c->slave1_dsp_b.core;
    VlDspVCore *fx  = &c->master_fx_dsp.core;

    vl_dspv_core_sample(s1a);
    vl_dspv_core_sample(s2a);
    int32_t left1 = vl_dspv_core_get_t(s1a, 1);
    int32_t left2 = vl_dspv_core_get_t(s2a, 1);
    int32_t right1 = left1, right2 = left2;

    if (vl_dspv_core_is_running(s1b)) {
        vl_dspv_core_set_serial_input(s1b, 0, left1, right1);
        vl_dspv_core_set_serial_input(s1b, 1, left2, right2);
        vl_dspv_core_sample(s1b);
        left1  = vl_dspv_core_get_t(s1b, 1);
        left2  = vl_dspv_core_get_t(s1b, 2);
        right1 = vl_dspv_core_get_t(s1b, 3);
        right2 = vl_dspv_core_get_t(s1b, 5);
    }

    float outL, outR;
    if (c->fx_enabled && vl_dspv_core_is_running(fx)) {
        vl_dspv_core_set_serial_input(fx, 0, left1, right1);
        vl_dspv_core_set_serial_input(fx, 1, left2, right2);
        vl_dspv_core_sample(fx);
        outL = ldexpf((float)vl_dspv_core_get_r(fx, 60), -fx->frac);
        outR = ldexpf((float)vl_dspv_core_get_r(fx, 59), -fx->frac);
    } else {
        outL = ldexpf((float)left1 + (float)left2, -s1a->frac);
        outR = ldexpf((float)right1 + (float)right2, -s1a->frac);
    }

    outL = vl1_sanitize(outL);
    outR = vl1_sanitize(outR);

    float dcL = outL - c->dc_prev_in_l + VL1_DC_R * c->dc_prev_out_l;
    c->dc_prev_in_l = outL;
    c->dc_prev_out_l = vl1_sanitize(dcL);

    float dcR = outR - c->dc_prev_in_r + VL1_DC_R * c->dc_prev_out_r;
    c->dc_prev_in_r = outR;
    c->dc_prev_out_r = vl1_sanitize(dcR);

    float vol = c->master_volume;
    float finalL = vl1_soft_limit(c->dc_prev_out_l * vol);
    float finalR = vl1_soft_limit(c->dc_prev_out_r * vol);

    if (out_l_ptr) *out_l_ptr = finalL;
    if (out_r_ptr) *out_r_ptr = finalR;

    float aL = fabsf(finalL), aR = fabsf(finalR);
    if (aL > c->peak_l) c->peak_l = aL;
    if (aR > c->peak_r) c->peak_r = aR;
}

static uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static bool validate_vl1_rom(const uint8_t *rom, size_t len) {
    if (!rom || len != VL1_ROM_SIZE) return false;
    return read_be32(rom) == 0x0045FDACu && read_be32(rom + 4) == 0x00000C00u;
}

static uint8_t *interleave_pair(const uint8_t *hi, size_t hlen, const uint8_t *lo, size_t llen) {
    if (!hi || !lo || hlen != VL1_HALF_SIZE || llen != VL1_HALF_SIZE) return NULL;
    uint8_t *out = (uint8_t *)malloc(VL1_ROM_SIZE);
    if (!out) return NULL;
    for (size_t i = 0; i < VL1_HALF_SIZE; i++) {
        out[i * 2u] = hi[i];
        out[i * 2u + 1u] = lo[i];
    }
    if (!validate_vl1_rom(out, VL1_ROM_SIZE)) {
        free(out);
        return NULL;
    }
    return out;
}

static uint8_t *load_from_pair_paths(const char *hi_path, const char *lo_path) {
    size_t hlen = 0, llen = 0;
    uint8_t *hi = vl_read_file(hi_path, &hlen);
    if (!hi) return NULL;
    uint8_t *lo = vl_read_file(lo_path, &llen);
    if (!lo) { free(hi); return NULL; }
    uint8_t *out = interleave_pair(hi, hlen, lo, llen);
    free(hi);
    free(lo);
    return out;
}

static uint8_t *try_vl1_dir(const char *dir) {
    char p1[VL_ASSET_PATH_MAX + 32], p2[VL_ASSET_PATH_MAX + 32];

    snprintf(p1, sizeof(p1), "%s\\vl1v2.bin", dir);
    size_t flen = 0;
    uint8_t *raw = vl_read_file(p1, &flen);
    if (validate_vl1_rom(raw, flen)) {
        printf("Loaded VL1 ROM: %s\n", p1);
        return raw;
    }
    free(raw);

    snprintf(p1, sizeof(p1), "%s\\%s", dir, VL1_HIGH_NAME);
    snprintf(p2, sizeof(p2), "%s\\%s", dir, VL1_LOW_NAME);
    uint8_t *rom = load_from_pair_paths(p1, p2);
    if (rom) {
        printf("Loaded VL1 ROM: %s + %s\n", p1, p2);
        return rom;
    }
    return NULL;
}

bool vl1_load_rom(const char *explicit_path, uint8_t **out_rom) {
    if (explicit_path && explicit_path[0]) {
        uint8_t *rom = try_vl1_dir(explicit_path);
        if (!rom) {
            size_t len = 0;
            rom = vl_read_file(explicit_path, &len);
            if (!validate_vl1_rom(rom, len)) {
                free(rom);
                return false;
            }
            printf("Loaded VL1 ROM: %s\n", explicit_path);
        }
        *out_rom = rom;
        return true;
    }

    char dir[VL_ASSET_PATH_MAX];
    for (int i = 0; i < VL_ASSET_DIR_COUNT; i++) {
        if (!vl_asset_dir(i, "vl1", dir, sizeof(dir))) continue;
        uint8_t *rom = try_vl1_dir(dir);
        if (rom) {
            *out_rom = rom;
            return true;
        }
    }
    return false;
}

static uint8_t master_io_read8(Vl1Machine *m, uint32_t a) {
    switch (a & 0x00F000u) {
        case 0x4000u: return (uint8_t)vl1_panel_hw_read_sub_cpu_byte(&m->panel_hw);
        case 0x6000u: return (uint8_t)vl1_panel_hw_read_adc(&m->panel_hw);
        case 0x8000u: return vl1_dspv_read8(&m->audio.master_fx_dsp, a & 0x7Fu);
        case 0xA000u: return ((a & 2u) == 0) ? (uint8_t)vl_t6963c_read_data(&m->lcd)
                                             : (uint8_t)vl_t6963c_read_status(&m->lcd);
        case 0xB000u: {
            vl1_panel_lock(&m->panel_state);
            uint8_t v = vl_fdc_read8(&m->fdc, (int)(a & 7u));
            vl1_panel_unlock(&m->panel_state);
            return v;
        }
        default: return 0xFFu;
    }
}

static void master_io_write8(Vl1Machine *m, uint32_t a, uint8_t v) {
    switch (a & 0x00F000u) {
        case 0x0000u: vl1_panel_hw_write_led_latch(&m->panel_hw, v); break;
        case 0x8000u: vl1_dspv_write8(&m->audio.master_fx_dsp, a & 0x7Fu, v); break;
        case 0xA000u:
            if ((a & 2u) == 0) vl_t6963c_write_data(&m->lcd, v);
            else vl_t6963c_write_command(&m->lcd, v);
            break;
        case 0xB000u:
            vl1_panel_lock(&m->panel_state);
            vl_fdc_write8(&m->fdc, (int)(a & 7u), v);
            vl1_panel_unlock(&m->panel_state);
            break;
        default: break;
    }
}

static uint8_t master_read8(void *ctx, uint32_t addr) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    uint32_t a = addr & 0x00FFFFFFu;
    if (a < VL1_ROM_SIZE) return m->rom[a];
    if (a >= VL1_MAIN_RAM_BASE && a < VL1_MAIN_RAM_BASE + VL1_MAIN_RAM_SIZE) return m->main_ram[a - VL1_MAIN_RAM_BASE];
    if (a >= VL1_SLAVE1_RAM_BASE && a < VL1_SLAVE1_RAM_BASE + VL1_SLAVE_RAM_SIZE) return m->slave1_ram[a - VL1_SLAVE1_RAM_BASE];
    if (a >= VL1_SLAVE2_RAM_BASE && a < VL1_SLAVE2_RAM_BASE + VL1_SLAVE_RAM_SIZE) return m->slave2_ram[a - VL1_SLAVE2_RAM_BASE];
    if (a >= 0x800000u && a < 0x80C000u) return master_io_read8(m, a);
    if (vl_tmp68301_handles(a)) return (uint8_t)vl_tmp68301_read8(&m->master_periph, a);
    return 0xFFu;
}

static uint16_t master_read16(void *ctx, uint32_t addr) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    uint32_t a = addr & 0x00FFFFFEu;
    if (a < VL1_ROM_SIZE) return (uint16_t)(((uint16_t)m->rom[a] << 8) | m->rom[a + 1u]);
    if (a >= VL1_MAIN_RAM_BASE && a < VL1_MAIN_RAM_BASE + VL1_MAIN_RAM_SIZE) {
        uint32_t o = a - VL1_MAIN_RAM_BASE;
        return (uint16_t)(((uint16_t)m->main_ram[o] << 8) | m->main_ram[o + 1u]);
    }
    if (a >= VL1_SLAVE1_RAM_BASE && a < VL1_SLAVE1_RAM_BASE + VL1_SLAVE_RAM_SIZE) {
        uint32_t o = a - VL1_SLAVE1_RAM_BASE;
        return (uint16_t)(((uint16_t)m->slave1_ram[o] << 8) | m->slave1_ram[o + 1u]);
    }
    if (a >= VL1_SLAVE2_RAM_BASE && a < VL1_SLAVE2_RAM_BASE + VL1_SLAVE_RAM_SIZE) {
        uint32_t o = a - VL1_SLAVE2_RAM_BASE;
        return (uint16_t)(((uint16_t)m->slave2_ram[o] << 8) | m->slave2_ram[o + 1u]);
    }
    if (a >= 0x808000u && a < 0x808080u) return vl1_dspv_read16(&m->audio.master_fx_dsp, a & 0x7Eu);
    if (a >= 0x800000u && a < 0x80C000u) return (uint16_t)(((uint16_t)master_io_read8(m, a) << 8) | master_io_read8(m, a + 1u));
    if (vl_tmp68301_handles(a)) return (uint16_t)vl_tmp68301_read16(&m->master_periph, a);
    return 0xFFFFu;
}

static uint32_t master_read32(void *ctx, uint32_t addr) {
    return ((uint32_t)master_read16(ctx, addr) << 16) | master_read16(ctx, addr + 2u);
}

static void master_write8(void *ctx, uint32_t addr, uint8_t val) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    uint32_t a = addr & 0x00FFFFFFu;
    if (a >= VL1_MAIN_RAM_BASE && a < VL1_MAIN_RAM_BASE + VL1_MAIN_RAM_SIZE) { m->main_ram[a - VL1_MAIN_RAM_BASE] = val; return; }
    if (a >= VL1_SLAVE1_RAM_BASE && a < VL1_SLAVE1_RAM_BASE + VL1_SLAVE_RAM_SIZE) { m->slave1_ram[a - VL1_SLAVE1_RAM_BASE] = val; return; }
    if (a >= VL1_SLAVE2_RAM_BASE && a < VL1_SLAVE2_RAM_BASE + VL1_SLAVE_RAM_SIZE) { m->slave2_ram[a - VL1_SLAVE2_RAM_BASE] = val; return; }
    if (a >= 0x800000u && a < 0x80C000u) { master_io_write8(m, a, val); return; }
    if (vl_tmp68301_handles(a)) vl_tmp68301_write8(&m->master_periph, a, val);
}

static void master_write16(void *ctx, uint32_t addr, uint16_t val) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    uint32_t a = addr & 0x00FFFFFEu;
    if (a >= VL1_MAIN_RAM_BASE && a < VL1_MAIN_RAM_BASE + VL1_MAIN_RAM_SIZE) {
        uint32_t o = a - VL1_MAIN_RAM_BASE;
        m->main_ram[o] = (uint8_t)(val >> 8);
        m->main_ram[o + 1u] = (uint8_t)val;
        return;
    }
    if (a >= VL1_SLAVE1_RAM_BASE && a < VL1_SLAVE1_RAM_BASE + VL1_SLAVE_RAM_SIZE) {
        uint32_t o = a - VL1_SLAVE1_RAM_BASE;
        m->slave1_ram[o] = (uint8_t)(val >> 8);
        m->slave1_ram[o + 1u] = (uint8_t)val;
        return;
    }
    if (a >= VL1_SLAVE2_RAM_BASE && a < VL1_SLAVE2_RAM_BASE + VL1_SLAVE_RAM_SIZE) {
        uint32_t o = a - VL1_SLAVE2_RAM_BASE;
        m->slave2_ram[o] = (uint8_t)(val >> 8);
        m->slave2_ram[o + 1u] = (uint8_t)val;
        return;
    }
    if (a == 0x800000u) { vl1_panel_hw_write_led_latch(&m->panel_hw, val); return; }
    if (a >= 0x808000u && a < 0x808080u) { vl1_dspv_write16(&m->audio.master_fx_dsp, a & 0x7Eu, val); return; }
    if (a >= 0x800000u && a < 0x80C000u) {
        master_io_write8(m, a, (uint8_t)(val >> 8));
        master_io_write8(m, a + 1u, (uint8_t)(val & 0xFFu));
        return;
    }
    if (vl_tmp68301_handles(a)) vl_tmp68301_write16(&m->master_periph, a, val);
}

static void master_write32(void *ctx, uint32_t addr, uint32_t val) {
    master_write16(ctx, addr, (uint16_t)(val >> 16));
    master_write16(ctx, addr + 2u, (uint16_t)(val & 0xFFFFu));
}

static int master_irq_ack(void *ctx, int level) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    int vector = vl_tmp68301_ack_irq(&m->master_periph, level);
    vl_m68k_set_irq_level(&m->master_cpu, vl_tmp68301_get_irq_level(&m->master_periph));
    return vector;
}

typedef struct {
    uint8_t    *ram;
    VlTmp68301 *periph;
    Vl1DspV    *dsp_a;
    Vl1DspV    *dsp_b;
    VlM68000   *cpu;
} SlaveBusCtx;

static SlaveBusCtx g_s1_ctx, g_s2_ctx;

static uint8_t slave_read8(void *ctx, uint32_t addr) {
    SlaveBusCtx *s = (SlaveBusCtx *)ctx;
    uint32_t a = addr & 0x00FFFFFFu;
    if (a < VL1_SLAVE_RAM_SIZE) return s->ram[a];
    if (a >= 0x040000u && a < 0x040080u) return vl1_dspv_read8(s->dsp_a, a & 0x7Fu);
    if (a >= 0x050000u && a < 0x050080u) return s->dsp_b ? vl1_dspv_read8(s->dsp_b, a & 0x7Fu) : 0u;
    if (vl_tmp68301_handles(a)) return (uint8_t)vl_tmp68301_read8(s->periph, a);
    return 0xFFu;
}

static uint16_t slave_read16(void *ctx, uint32_t addr) {
    SlaveBusCtx *s = (SlaveBusCtx *)ctx;
    uint32_t a = addr & 0x00FFFFFEu;
    if (a < VL1_SLAVE_RAM_SIZE) return (uint16_t)(((uint16_t)s->ram[a] << 8) | s->ram[a + 1u]);
    if (a >= 0x040000u && a < 0x040080u) return vl1_dspv_read16(s->dsp_a, a & 0x7Eu);
    if (a >= 0x050000u && a < 0x050080u) return s->dsp_b ? vl1_dspv_read16(s->dsp_b, a & 0x7Eu) : 0u;
    if (vl_tmp68301_handles(a)) return (uint16_t)vl_tmp68301_read16(s->periph, a);
    return 0xFFFFu;
}

static uint32_t slave_read32(void *ctx, uint32_t addr) {
    return ((uint32_t)slave_read16(ctx, addr) << 16) | slave_read16(ctx, addr + 2u);
}

static void slave_write8(void *ctx, uint32_t addr, uint8_t val) {
    SlaveBusCtx *s = (SlaveBusCtx *)ctx;
    uint32_t a = addr & 0x00FFFFFFu;
    if (a < VL1_SLAVE_RAM_SIZE) { s->ram[a] = val; return; }
    if (a >= 0x040000u && a < 0x040080u) { vl1_dspv_write8(s->dsp_a, a & 0x7Fu, val); return; }
    if (a >= 0x050000u && a < 0x050080u) { if (s->dsp_b) vl1_dspv_write8(s->dsp_b, a & 0x7Fu, val); return; }
    if (vl_tmp68301_handles(a)) vl_tmp68301_write8(s->periph, a, val);
}

static void slave_write16(void *ctx, uint32_t addr, uint16_t val) {
    SlaveBusCtx *s = (SlaveBusCtx *)ctx;
    uint32_t a = addr & 0x00FFFFFEu;
    if (a < VL1_SLAVE_RAM_SIZE) { s->ram[a] = (uint8_t)(val >> 8); s->ram[a + 1u] = (uint8_t)val; return; }
    if (a >= 0x040000u && a < 0x040080u) { vl1_dspv_write16(s->dsp_a, a & 0x7Eu, val); return; }
    if (a >= 0x050000u && a < 0x050080u) { if (s->dsp_b) vl1_dspv_write16(s->dsp_b, a & 0x7Eu, val); return; }
    if (vl_tmp68301_handles(a)) vl_tmp68301_write16(s->periph, a, val);
}

static void slave_write32(void *ctx, uint32_t addr, uint32_t val) {
    slave_write16(ctx, addr, (uint16_t)(val >> 16));
    slave_write16(ctx, addr + 2u, (uint16_t)(val & 0xFFFFu));
}

static int slave_irq_ack(void *ctx, int level) {
    SlaveBusCtx *s = (SlaveBusCtx *)ctx;
    int vector = vl_tmp68301_ack_irq(s->periph, level);
    if (s->cpu) vl_m68k_set_irq_level(s->cpu, vl_tmp68301_get_irq_level(s->periph));
    return vector;
}

static uint16_t master_pio_in(void *ctx) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    return vl1_panel_hw_get_parallel_input(&m->panel_hw, vl_tmp68301_get_pio_out(&m->master_periph));
}

static void master_pio_out(void *ctx, uint16_t out) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    vl1_panel_hw_on_parallel_output(&m->panel_hw, out);

    bool s1_run = (out & 0x0100u) != 0;
    bool s2_run = (out & 0x0200u) != 0;
    bool prev_s1 = (m->last_master_pio_out & 0x0100u) != 0;
    bool prev_s2 = (m->last_master_pio_out & 0x0200u) != 0;
    m->last_master_pio_out = out;

    if (!s1_run) {
        m->slave1_released = false;
        vl_m68k_set_halted(&m->slave1_cpu, true);
    } else if (!prev_s1) {
        if (!m->slave1_ever_booted) {
            vl_tmp68301_reset(&m->slave1_periph);
            m->last_slave1_pio_out = 0x13u;
            vl_m68k_reset(&m->slave1_cpu);
            m->slave1_ever_booted = true;
        }
        vl_m68k_set_halted(&m->slave1_cpu, false);
        m->slave1_released = true;
    }

    if (!s2_run) {
        m->slave2_released = false;
        vl_m68k_set_halted(&m->slave2_cpu, true);
    } else if (!prev_s2) {
        if (!m->slave2_ever_booted) {
            vl_tmp68301_reset(&m->slave2_periph);
            m->last_slave2_pio_out = 0x13u;
            vl_m68k_reset(&m->slave2_cpu);
            m->slave2_ever_booted = true;
        }
        vl_m68k_set_halted(&m->slave2_cpu, false);
        m->slave2_released = true;
    }
}

static void master_sio2_tx(void *ctx, uint8_t b) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    /* /HALT only takes the bus away from a slave's CPU core; its SIO keeps receiving. */
    if (m->slave1_ever_booted) vl_tmp68301_receive_uart_byte(&m->slave1_periph, 2, b);
    if (m->slave2_ever_booted) vl_tmp68301_receive_uart_byte(&m->slave2_periph, 2, b);
}

static uint16_t slave_pio_in(void *ctx) { (void)ctx; return 0xFFFFu; }

static void slave1_pio_out(void *ctx, uint16_t out) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    if ((m->last_slave1_pio_out & 0x10u) != 0 && (out & 0x10u) == 0) vl_tmp68301_pulse_ext_irq(&m->master_periph, 2);
    if ((m->last_slave1_pio_out & 0x01u) != 0 && (out & 0x01u) == 0) vl1_dspv_reset(&m->audio.slave1_dsp_a);
    if ((m->last_slave1_pio_out & 0x02u) != 0 && (out & 0x02u) == 0) vl1_dspv_reset(&m->audio.slave1_dsp_b);
    m->last_slave1_pio_out = out;
}

static void slave2_pio_out(void *ctx, uint16_t out) {
    Vl1Machine *m = (Vl1Machine *)ctx;
    if ((m->last_slave2_pio_out & 0x10u) != 0 && (out & 0x10u) == 0) vl_tmp68301_pulse_ext_irq(&m->master_periph, 2);
    if ((m->last_slave2_pio_out & 0x01u) != 0 && (out & 0x01u) == 0) vl1_dspv_reset(&m->audio.slave2_dsp_a);
    m->last_slave2_pio_out = out;
}

static void trigger_master_int1(void *ctx) {
    vl_tmp68301_pulse_ext_irq(&((Vl1Machine *)ctx)->master_periph, 1);
}

bool vl1_machine_init(Vl1Machine *m, const char *rom_path) {
    memset(m, 0, sizeof(*m));
    vl_full_path("vl1-sram.bin", m->sram_path, sizeof(m->sram_path));

    if (!vl1_load_rom(rom_path, &m->rom)) {
        fprintf(stderr, "VL1 V2.00 ROM not found (%s).\n", rom_path && rom_path[0] ? rom_path : "roms\\vl1\\" VL1_HIGH_NAME " and " VL1_LOW_NAME);
        return false;
    }
    m->main_ram = (uint8_t *)calloc(1, VL1_MAIN_RAM_SIZE);
    m->slave1_ram = (uint8_t *)calloc(1, VL1_SLAVE_RAM_SIZE);
    m->slave2_ram = (uint8_t *)calloc(1, VL1_SLAVE_RAM_SIZE);
    if (!m->main_ram || !m->slave1_ram || !m->slave2_ram) {
        vl1_machine_free(m);
        return false;
    }

    size_t sram_len = 0;
    uint8_t *saved = vl_read_file(m->sram_path, &sram_len);
    if (saved && sram_len == VL1_SRAM_SAVE_SIZE) {
        memcpy(m->main_ram, saved, VL1_SRAM_SAVE_SIZE);
        m->fresh_boot = false;
    } else if (saved && sram_len == VL1_LEGACY_SRAM_SIZE) {
        memcpy(m->main_ram + (VL1_MAIN_RAM_SIZE - VL1_LEGACY_SRAM_SIZE), saved, VL1_LEGACY_SRAM_SIZE);
        m->fresh_boot = false;
    } else {
        m->fresh_boot = true;
    }
    free(saved);
    m->auto_select_phase = m->fresh_boot ? 0 : 2;

    vl_ringbuf_init(&m->midi_rb, m->midi_backing, sizeof(m->midi_backing));
    vl_tmp68301_init(&m->master_periph, "master");
    vl_tmp68301_init(&m->slave1_periph, "slave1");
    vl_tmp68301_init(&m->slave2_periph, "slave2");
    if (!vl1_audio_init(&m->audio)) {
        vl1_machine_free(m);
        return false;
    }
    vl_t6963c_init(&m->lcd);
    vl_fdc_init(&m->fdc);
    vl1_panel_state_init(&m->panel_state, &m->lcd, &m->fdc);
    vl1_panel_hw_init(&m->panel_hw, &m->panel_state, &m->lcd, &m->fdc);

    VlBus68k mbus = { m, master_read8, master_read16, master_read32, master_write8, master_write16, master_write32, master_irq_ack };
    g_s1_ctx.ram = m->slave1_ram; g_s1_ctx.periph = &m->slave1_periph; g_s1_ctx.dsp_a = &m->audio.slave1_dsp_a; g_s1_ctx.dsp_b = &m->audio.slave1_dsp_b; g_s1_ctx.cpu = &m->slave1_cpu;
    g_s2_ctx.ram = m->slave2_ram; g_s2_ctx.periph = &m->slave2_periph; g_s2_ctx.dsp_a = &m->audio.slave2_dsp_a; g_s2_ctx.dsp_b = NULL; g_s2_ctx.cpu = &m->slave2_cpu;
    VlBus68k s1bus = { &g_s1_ctx, slave_read8, slave_read16, slave_read32, slave_write8, slave_write16, slave_write32, slave_irq_ack };
    VlBus68k s2bus = { &g_s2_ctx, slave_read8, slave_read16, slave_read32, slave_write8, slave_write16, slave_write32, slave_irq_ack };

    vl_m68k_init(&m->master_cpu, mbus);
    vl_m68k_init(&m->slave1_cpu, s1bus);
    vl_m68k_init(&m->slave2_cpu, s2bus);

    vl_tmp68301_set_pio_callbacks(&m->master_periph, m, master_pio_in, master_pio_out);
    vl_tmp68301_set_uart_tx_cb(&m->master_periph, 2, m, master_sio2_tx);
    vl_tmp68301_set_pio_callbacks(&m->slave1_periph, m, slave_pio_in, slave1_pio_out);
    vl_tmp68301_set_pio_callbacks(&m->slave2_periph, m, slave_pio_in, slave2_pio_out);

    vl1_machine_reset(m);
    return true;
}

void vl1_machine_free(Vl1Machine *m) {
    if (!m) return;
    vl1_panel_state_destroy(&m->panel_state);
    vl_fdc_free(&m->fdc);
    vl_dspv_core_free(&m->audio.slave1_dsp_a.core);
    vl_dspv_core_free(&m->audio.slave1_dsp_b.core);
    vl_dspv_core_free(&m->audio.slave2_dsp_a.core);
    vl_dspv_core_free(&m->audio.master_fx_dsp.core);
    free(m->rom); m->rom = NULL;
    free(m->main_ram); m->main_ram = NULL;
    free(m->slave1_ram); m->slave1_ram = NULL;
    free(m->slave2_ram); m->slave2_ram = NULL;
}

void vl1_machine_reset(Vl1Machine *m) {
    memset(m->slave1_ram, 0, VL1_SLAVE_RAM_SIZE);
    memset(m->slave2_ram, 0, VL1_SLAVE_RAM_SIZE);
    vl_tmp68301_reset(&m->master_periph);
    vl_tmp68301_reset(&m->slave1_periph);
    vl_tmp68301_reset(&m->slave2_periph);
    vl1_audio_reset(&m->audio);
    vl_t6963c_reset(&m->lcd);
    vl_fdc_reset(&m->fdc);
    vl1_panel_hw_reset(&m->panel_hw);
    vl_ringbuf_clear(&m->midi_rb);

    m->last_master_pio_out = 0;
    m->last_slave1_pio_out = 0x13u;
    m->last_slave2_pio_out = 0x13u;
    m->slave1_released = false;
    m->slave2_released = false;
    m->slave1_ever_booted = false;
    m->slave2_ever_booted = false;

    vl_m68k_reset(&m->master_cpu);
    vl_m68k_reset(&m->slave1_cpu);
    vl_m68k_set_halted(&m->slave1_cpu, true);
    vl_m68k_reset(&m->slave2_cpu);
    vl_m68k_set_halted(&m->slave2_cpu, true);

    m->cycle_accum = 0;
    m->next_midi_cycle = 0;
    m->total_samples = 0;
}

bool vl1_machine_save_sram(const Vl1Machine *m) {
    if (!m || !m->main_ram) return false;
    FILE *f = fopen(m->sram_path, "wb");
    if (!f) return false;
    size_t w = fwrite(m->main_ram + VL1_SRAM_SAVE_OFFSET, 1, VL1_SRAM_SAVE_SIZE, f);
    fclose(f);
    return w == VL1_SRAM_SAVE_SIZE;
}

void vl1_machine_queue_midi(Vl1Machine *m, const uint8_t *msg, int len) {
    if (!m || !msg || len <= 0) return;
    vl1_panel_notify_midi_activity(&m->panel_state);
    for (int i = 0; i < len; i++) {
        vl_ringbuf_offer(&m->midi_rb, msg[i]);
    }
}

static void vl1_step_slice(Vl1Machine *m, int cycles) {
    uint64_t now = vl_m68k_get_cycles(&m->master_cpu);
    if (now >= m->next_midi_cycle && vl_ringbuf_size(&m->midi_rb) > 0) {
        int b = vl_ringbuf_poll(&m->midi_rb);
        if (b >= 0) {
            vl_tmp68301_receive_uart_byte(&m->master_periph, 0, (uint8_t)b);
            m->next_midi_cycle = now + (VL1_CPU_CLOCK_HZ / 3125);
        }
    }
    vl1_panel_hw_poll_sub_cpu_irq(&m->panel_hw, trigger_master_int1, m);

    vl_tmp68301_step_cycles(&m->master_periph, cycles);
    vl_m68k_set_irq_level(&m->master_cpu, vl_tmp68301_get_irq_level(&m->master_periph));
    vl_m68k_run_cycles(&m->master_cpu, cycles);

    /* Once booted, slave timers keep counting while master holds /HALT; only the CPU core stops. */
    if (m->slave1_ever_booted) {
        vl_tmp68301_step_cycles(&m->slave1_periph, cycles);
        if (!vl_m68k_is_halted(&m->slave1_cpu)) {
            vl_m68k_set_irq_level(&m->slave1_cpu, vl_tmp68301_get_irq_level(&m->slave1_periph));
            vl_m68k_run_cycles(&m->slave1_cpu, cycles);
        }
    }
    if (m->slave2_ever_booted) {
        vl_tmp68301_step_cycles(&m->slave2_periph, cycles);
        if (!vl_m68k_is_halted(&m->slave2_cpu)) {
            vl_m68k_set_irq_level(&m->slave2_cpu, vl_tmp68301_get_irq_level(&m->slave2_periph));
            vl_m68k_run_cycles(&m->slave2_cpu, cycles);
        }
    }
}

void vl1_machine_step_sample(Vl1Machine *m, float *out_l, float *out_r) {
    m->audio.fx_enabled = vl1_panel_is_fx_enabled(&m->panel_state);
    m->audio.master_volume = vl1_panel_get_master_volume(&m->panel_state);

    m->cycle_accum += VL1_CPU_CLOCK_HZ;
    int cycles_to_run = (int)(m->cycle_accum / VL1_SAMPLE_RATE);
    m->cycle_accum %= VL1_SAMPLE_RATE;

    while (cycles_to_run > 0) {
        int slice = cycles_to_run < VL1_SLICE_CYCLES ? cycles_to_run : VL1_SLICE_CYCLES;
        vl1_step_slice(m, slice);
        cycles_to_run -= slice;
    }

    if (m->auto_select_phase < 2) {
        uint64_t now = m->total_samples;
        if (m->auto_select_phase == 0 && now > (uint64_t)VL1_SAMPLE_RATE * 17u
                && vl1_panel_is_play_led(&m->panel_state)) {
            vl1_panel_press_button(&m->panel_state, VL1_BTN_VOICE_2);
            m->auto_select_target = now + (VL1_SAMPLE_RATE / 10);
            m->auto_select_phase = 1;
        } else if (m->auto_select_phase == 1 && now >= m->auto_select_target) {
            vl1_panel_release_button(&m->panel_state, VL1_BTN_VOICE_2);
            m->auto_select_phase = 2;
        }
    }

    vl1_audio_step_sample(&m->audio, out_l, out_r);
    vl1_panel_set_audio_peaks(&m->panel_state, m->audio.peak_l, m->audio.peak_r);
    m->audio.peak_l = m->audio.peak_r = 0.0f;
    m->total_samples++;
}

void vl1_machine_run_samples(Vl1Machine *m, int count) {
    float l, r;
    for (int i = 0; i < count; i++) {
        vl1_machine_step_sample(m, &l, &r);
    }
}
