#include "vl_machine_vl70.h"
#include "vl_assets.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define VL70_DSP_BASE            0x400000u
#define VL70_MEG_BASE            0x600000u
#define VL70_MEG_LAST            0x60001Fu
#define VL70_MIDI_IN_CH          1
#define VL70_STEPS_PER_MIDI_BYTE (VL70_STEPS_PER_SECOND / 3125)

static uint32_t vl70_read_external(void *ctx, uint32_t address, int width, uint32_t value) {
    Vl70Machine *m = (Vl70Machine *)ctx;
    uint32_t a = address & VL_H8_MASK;
    if (width == 2 && (a & ~127u) == VL70_DSP_BASE) {
        return (uint32_t)vl_dspv70_read16(&m->dsp, a & 127u);
    }
    if (width == 1 && a >= VL70_MEG_BASE && a <= VL70_MEG_LAST) {
        return m->meg ? (uint32_t)vl_meg_read_reg(m->meg, a - VL70_MEG_BASE) : 0u;
    }
    return value;
}

static void vl70_write_external(void *ctx, uint32_t address, int width, uint32_t value) {
    Vl70Machine *m = (Vl70Machine *)ctx;
    uint32_t a = address & VL_H8_MASK;
    if (width == 1 && a >= VL70_MEG_BASE && a <= VL70_MEG_LAST) {
        if (m->meg) {
            vl_meg_write_reg(m->meg, a - VL70_MEG_BASE, (uint8_t)value);
        }
    }
    if (width == 2 && (a & ~127u) == VL70_DSP_BASE) {
        vl_dspv70_write16(&m->dsp, a & 127u, (uint16_t)value);
    }
}

static void vl70_write_pre(void *ctx, uint32_t address, int width, uint32_t value) {
    Vl70Machine *m = (Vl70Machine *)ctx;
    if (width == 1) {
        vl_vl70_panel_write(&m->panel, address, (uint8_t)value);
    }
}

static bool vl70_read_override(void *ctx, uint32_t address, int width, uint32_t *out_value) {
    Vl70Machine *m = (Vl70Machine *)ctx;
    uint32_t a = address & VL_H8_MASK;

    if (width == 1 && (a == 0xFFFFCBu || a == 0xFFFFD6u || a == 0xFFFFD7u
            || a == 0xFFFFC9u || a == 0xFFFFD5u)) {
        uint8_t base = (uint8_t)vl_h8_read_base(&m->cpu, address, width);
        *out_value = (uint32_t)vl_vl70_panel_port_value(&m->panel, address, base);
        return true;
    }
    if (width == 1 && a == 0xFFFFD3u && (m->cpu.mem[0xFFFFCBu] & 3u) == 3u) {
        *out_value = 0u;
        return true;
    }
    if (a == 0x600002u || a == 0x600010u || a == 0x600011u) {
        *out_value = m->meg ? (uint32_t)vl_meg_read_reg(m->meg, a - VL70_MEG_BASE) : 0u;
        return true;
    }
    if (a == 0xFFFFE8u) {
        *out_value = (uint32_t)(m->cpu.mem[0xFFFFE8u] | 0x80u);
        return true;
    }
    if (a == 0xFFFFE0u && (m->cpu.mem[0xFFFFE8u] & 4u) != 0u) {
        *out_value = (width == 2) ? 0x8000u : 0x80u;
        return true;
    }
    return false;
}

bool vl70_machine_init(Vl70Machine *m, const char *rom_path) {
    if (!m) return false;
    memset(m, 0, sizeof(*m));
    m->meg_enabled = true;
    m->auto_breath = true;
    m->volume = 1.0f;
    vl_full_path("VL70-m-ram.bin", m->ram_path, sizeof(m->ram_path));

    char rom_file[VL_ASSET_PATH_MAX];
    if (!rom_path || !rom_path[0]) {
        rom_path = vl_asset_find("vl70", "VL70-m.bin", rom_file, sizeof(rom_file)) ? rom_file : NULL;
    }
    size_t rom_len = 0;
    if (rom_path) m->rom = vl_read_file(rom_path, &rom_len);
    if (!m->rom) {
        fprintf(stderr, "VL70-m ROM (%s) not found.\n", rom_path ? rom_path : "roms\\vl70\\VL70-m.bin");
        return false;
    }
    if (rom_len < 65536u || rom_len > VL70_RAM_BASE) {
        fprintf(stderr, "%s is not a VL70-m ROM (%zu bytes).\n", rom_path, rom_len);
        vl70_machine_free(m);
        return false;
    }
    m->rom_size = (uint32_t)rom_len;
    printf("Loaded VL70-m ROM: %s\n", rom_path);

    char cg_path[VL_ASSET_PATH_MAX];
    if (vl_asset_find("vl70", "hd44780u_b04.bin", cg_path, sizeof(cg_path))) {
        m->has_cgrom = vl_vl70_load_cgrom(cg_path, m->cgrom);
        if (m->has_cgrom) printf("Loaded VL70-m CGROM: %s\n", cg_path);
    }
    if (!m->has_cgrom) fprintf(stderr, "hd44780u_b04.bin not found: using the built-in LCD font.\n");

    char svg_path[VL_ASSET_PATH_MAX];
    if (vl_asset_find("vl70", "mulcd.svg", svg_path, sizeof(svg_path))) {
        m->has_svg = vl_vl70_svg_load(&m->svg, svg_path);
        if (m->has_svg) printf("Loaded VL70-m LCD SVG: %s\n", svg_path);
    }
    if (!m->has_svg) fprintf(stderr, "mulcd.svg not found: using the simplified LCD without icons.\n");

    vl_ringbuf_init(&m->midi_rb, m->midi_backing, sizeof(m->midi_backing));
    if (!vl_dspv70_init(&m->dsp)) {
        fprintf(stderr, "VL70-m DSPV70 initialization failed.\n");
        vl70_machine_free(m);
        return false;
    }
    m->meg = vl_meg_create();
    if (!m->meg) {
        fprintf(stderr, "VL70-m MEG allocation failed.\n");
        vl70_machine_free(m);
        return false;
    }
    vl_vl70_lcd_init(&m->lcd);
    vl_vl70_panel_init(&m->panel, &m->lcd);

    VlH8Bus bus;
    memset(&bus, 0, sizeof(bus));
    bus.ctx = m;
    bus.read_external = vl70_read_external;
    bus.write_external = vl70_write_external;
    bus.read_override = vl70_read_override;
    bus.write_pre = vl70_write_pre;

    if (!vl_h8_init(&m->cpu, m->rom, m->rom_size, bus)) {
        fprintf(stderr, "VL70-m H8/3002 initialization failed.\n");
        vl70_machine_free(m);
        return false;
    }

    /* Battery-backed SRAM lives directly in the H8 16 MB address space at 0x200000 */
    m->ram = m->cpu.mem + VL70_RAM_BASE;

    size_t ram_len = 0;
    uint8_t *saved = vl_read_file(m->ram_path, &ram_len);
    if (saved && ram_len == VL70_RAM_SIZE) {
        memcpy(m->ram, saved, VL70_RAM_SIZE);
        m->blank_ram = false;
        m->initialized = true;
    } else {
        m->blank_ram = true;
        m->initialized = false;
    }
    free(saved);

    vl70_machine_reset(m);
    return true;
}

void vl70_machine_free(Vl70Machine *m) {
    if (!m) return;
    vl_vl70_svg_free(&m->svg);
    m->has_svg = false;
    vl_dspv70_free(&m->dsp);
    if (m->meg) {
        vl_meg_destroy(m->meg);
        m->meg = NULL;
    }
    vl_h8_free(&m->cpu);
    /* m->ram points inside m->cpu.mem; do not free it separately. */
    m->ram = NULL;
    free(m->rom);
    m->rom = NULL;
    m->rom_size = 0;
}

void vl70_machine_reset(Vl70Machine *m) {
    if (!m) return;
    vl_dspv70_reset(&m->dsp);
    if (m->meg) {
        vl_meg_reset(m->meg);
    }
    vl_vl70_lcd_reset(&m->lcd);
    vl_ringbuf_clear(&m->midi_rb);
    vl_h8_reset(&m->cpu);
    m->samples = (vl_h8_get_steps(&m->cpu) * VL70_SAMPLE_RATE) / VL70_STEPS_PER_SECOND;
    m->next_midi_step = vl_h8_get_steps(&m->cpu);
    m->peak_l = 0.0f;
    m->peak_r = 0.0f;
}

static void vl70_tap(Vl70Machine *m, int key) {
    vl_vl70_panel_press(&m->panel, key);
    vl70_machine_run_samples(m, VL70_SAMPLE_RATE / 10);
    vl_vl70_panel_release(&m->panel, key);
    vl70_machine_run_samples(m, (VL70_SAMPLE_RATE * 6) / 10);
}

bool vl70_machine_factory_set(Vl70Machine *m) {
    if (!m || !m->ram) return false;
    static const int seq[5] = {
        VL70_BTN_UTILITY, VL70_BTN_SELECT_PLUS, VL70_BTN_SELECT_PLUS,
        VL70_BTN_ENTER, VL70_BTN_ENTER
    };
    vl70_machine_reset(m);
    vl70_machine_run_samples(m, VL70_SAMPLE_RATE * 5);
    for (int i = 0; i < 5; i++) {
        vl70_tap(m, seq[i]);
    }
    if (m->abort) return false;
    char txt[256];
    vl_vl70_lcd_get_text(&m->lcd, txt, sizeof(txt));
    if (!strstr(txt, "Factory Set")) {
        return false;
    }
    vl70_tap(m, VL70_BTN_ENTER);
    vl70_machine_run_samples(m, VL70_SAMPLE_RATE * 2);
    vl70_tap(m, VL70_BTN_PLAY);
    if (m->abort) return false;
    vl_ringbuf_clear(&m->midi_rb);
    m->blank_ram = false;
    m->initialized = true;
    vl70_machine_save_ram(m);
    vl70_machine_reset(m);
    return true;
}

bool vl70_machine_save_ram(const Vl70Machine *m) {
    if (!m || !m->ram) return false;
    FILE *f = fopen(m->ram_path, "wb");
    if (!f) return false;
    size_t written = fwrite(m->ram, 1, VL70_RAM_SIZE, f);
    fclose(f);
    return written == VL70_RAM_SIZE;
}

void vl70_machine_queue_midi(Vl70Machine *m, const uint8_t *msg, int len) {
    if (!m || !msg || len <= 0) return;
    m->midi_led_until_ms = GetTickCount() + 120u;
    for (int i = 0; i < len; i++) {
        vl_ringbuf_offer(&m->midi_rb, msg[i]);
    }
}

static bool vl70_sci_rx_empty(const Vl70Machine *m) {
    const VlH8SciRing *r = &m->cpu.sci_rx_buf[VL70_MIDI_IN_CH];
    uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);
    return head == tail;
}

static void vl70_step_to_next_sample(Vl70Machine *m) {
    uint64_t target = (++m->samples * VL70_STEPS_PER_SECOND) / VL70_SAMPLE_RATE;
    while (vl_h8_get_steps(&m->cpu) < target) {
        uint64_t now = vl_h8_get_steps(&m->cpu);
        if (now >= m->next_midi_step && vl_ringbuf_size(&m->midi_rb) > 0 && vl70_sci_rx_empty(m)) {
            int b = vl_ringbuf_poll(&m->midi_rb);
            if (b >= 0) {
                vl_h8_sci_write_byte(&m->cpu, VL70_MIDI_IN_CH, (uint8_t)b);
                m->next_midi_step = now + VL70_STEPS_PER_MIDI_BYTE;
            }
        }
        vl_h8_step(&m->cpu);
    }
}

static float vl70_clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

void vl70_machine_step_sample(Vl70Machine *m, float *out_l, float *out_r) {
    vl70_step_to_next_sample(m);
    float dry = vl_dspv70_sample(&m->dsp);
    float l, r;
    if (m->meg_enabled && m->meg) {
        vl_meg_process(m->meg, dry, &l, &r);
    } else {
        l = dry;
        r = dry;
    }
    float g = m->volume;
    l = vl70_clampf(isfinite(l) ? (l * g) : 0.0f, -1.0f, 1.0f);
    r = vl70_clampf(isfinite(r) ? (r * g) : 0.0f, -1.0f, 1.0f);
    float al = fabsf(l);
    float ar = fabsf(r);
    if (al > m->peak_l) m->peak_l = al;
    if (ar > m->peak_r) m->peak_r = ar;
    if (out_l) *out_l = l;
    if (out_r) *out_r = r;
}

void vl70_machine_run_samples(Vl70Machine *m, int count) {
    float l = 0.0f, r = 0.0f;
    for (int i = 0; i < count && !m->abort; i++) {
        vl70_machine_step_sample(m, &l, &r);
    }
}
