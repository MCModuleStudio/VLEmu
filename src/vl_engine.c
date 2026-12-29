#include "vl_engine.h"
#include "vl_machine_vl70.h"
#include "vl_machine_vl1.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include <mmsystem.h>

#define ENGINE_BLOCK_FRAMES 512
#define ENGINE_NUM_BUFS     8
#define ENGINE_BOOT_VL70    5
#define ENGINE_BOOT_VL1     23
#define SYSEX_NUM_BUFS      4
#define SYSEX_BUF_SIZE      1024

struct VlEngine {
    VlModel     model;
    int         sample_rate;
    Vl70Machine vl70;
    Vl1Machine  vl1;

    HWAVEOUT    wave_out;
    WAVEHDR     hdrs[ENGINE_NUM_BUFS];
    int16_t     pcm_bufs[ENGINE_NUM_BUFS][ENGINE_BLOCK_FRAMES * 2];
    HANDLE      audio_thread;
    HANDLE      audio_event;
    volatile bool running;

    HMIDIIN     midi_in;
    int         midi_in_index;
    volatile bool midi_in_closing;
    MIDIHDR     sysex_hdrs[SYSEX_NUM_BUFS];
    char        sysex_bufs[SYSEX_NUM_BUFS][SYSEX_BUF_SIZE];

    CRITICAL_SECTION midi_lock; /* Serialises writers of the machine's MIDI queue */
    CRITICAL_SECTION smf_lock;  /* Guards smf against replacement while it plays */

    VlSmfPlayer smf;
    bool        smf_loaded;
    volatile bool smf_paused;
    uint64_t    smf_boot_samples;
    char        smf_name[256];

    char        status[256];
    bool        initialized;
};

static void smf_emit_cb(void *ctx, const uint8_t *msg, int len) {
    vl_engine_send_midi_bytes((VlEngine *)ctx, msg, len);
}

static void CALLBACK midi_in_proc(HMIDIIN hMidiIn, UINT wMsg, DWORD_PTR dwInstance,
                                  DWORD_PTR dwParam1, DWORD_PTR dwParam2) {
    (void)dwParam2;
    VlEngine *eng = (VlEngine *)dwInstance;
    if (!eng) return;

    if (wMsg == MIM_DATA) {
        uint8_t msg[3];
        msg[0] = (uint8_t)(dwParam1 & 0xFFu);
        msg[1] = (uint8_t)((dwParam1 >> 8) & 0xFFu);
        msg[2] = (uint8_t)((dwParam1 >> 16) & 0xFFu);
        uint8_t hi = msg[0] & 0xF0u;
        int len = 3;
        if (hi == 0xC0u || hi == 0xD0u) len = 2;
        else if (msg[0] >= 0xF8u) len = 1;
        else if (msg[0] == 0xF1u || msg[0] == 0xF3u) len = 2;
        else if (msg[0] == 0xF2u) len = 3;
        else if (msg[0] >= 0xF0u) len = 1;
        vl_engine_send_midi_bytes(eng, msg, len);
    } else if ((wMsg == MIM_LONGDATA || wMsg == MIM_LONGERROR) && dwParam1) {
        MIDIHDR *hdr = (MIDIHDR *)dwParam1;
        if (wMsg == MIM_LONGDATA && hdr->dwBytesRecorded > 0) {
            vl_engine_send_midi_bytes(eng, (const uint8_t *)hdr->lpData, (int)hdr->dwBytesRecorded);
        }
        if (!eng->midi_in_closing) midiInAddBuffer(hMidiIn, hdr, sizeof(*hdr));
    }
}

static void engine_step_one(VlEngine *eng, float *l, float *r) {
    bool vl70 = eng->model == VL_MODEL_VL70M;
    uint64_t now = vl70 ? eng->vl70.samples : eng->vl1.total_samples;
    if (eng->smf_loaded && !eng->smf_paused && now >= eng->smf_boot_samples) {
        EnterCriticalSection(&eng->smf_lock);
        vl_smf_advance(&eng->smf, 1.0 / (double)eng->sample_rate, smf_emit_cb, eng);
        LeaveCriticalSection(&eng->smf_lock);
    }
    if (vl70) vl70_machine_step_sample(&eng->vl70, l, r);
    else vl1_machine_step_sample(&eng->vl1, l, r);
}

bool vl_engine_prepare(VlEngine *eng) {
    if (!eng) return false;
    if (eng->model != VL_MODEL_VL70M || eng->vl70.initialized) return true;
    snprintf(eng->status, sizeof(eng->status), "VL70-m Factory Set...");
    bool ok = vl70_machine_factory_set(&eng->vl70);
    /* The factory set ends with a reset, so the firmware boots once more from here. */
    eng->smf_boot_samples = eng->vl70.samples + (uint64_t)VL70_SAMPLE_RATE * ENGINE_BOOT_VL70;
    return ok;
}

double vl_engine_get_boot_sec(const VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL70M) ? ENGINE_BOOT_VL70 : ENGINE_BOOT_VL1;
}

static int16_t to_s16(float x) {
    if (!isfinite(x)) return 0;
    if (x > 1.0f) x = 1.0f;
    if (x < -1.0f) x = -1.0f;
    return (int16_t)lrintf(x * 32767.0f);
}

static DWORD WINAPI audio_thread_proc(LPVOID arg) {
    VlEngine *eng = (VlEngine *)arg;

    if (!vl_engine_prepare(eng) && eng->running) {
        fprintf(stderr, "VL70-m Factory Set failed.\n");
    }
    eng->initialized = true;

    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = (DWORD)eng->sample_rate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * 4u;

    eng->audio_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    MMRESULT mr = waveOutOpen(&eng->wave_out, WAVE_MAPPER, &wfx,
                              (DWORD_PTR)eng->audio_event, 0, CALLBACK_EVENT);
    bool has_audio = (mr == MMSYSERR_NOERROR && eng->wave_out != NULL);

    if (has_audio) {
        for (int i = 0; i < ENGINE_NUM_BUFS; i++) {
            memset(&eng->hdrs[i], 0, sizeof(WAVEHDR));
            eng->hdrs[i].lpData = (LPSTR)eng->pcm_bufs[i];
            eng->hdrs[i].dwBufferLength = ENGINE_BLOCK_FRAMES * 4u;
            waveOutPrepareHeader(eng->wave_out, &eng->hdrs[i], sizeof(WAVEHDR));
            eng->hdrs[i].dwFlags |= WHDR_DONE;
        }
        snprintf(eng->status, sizeof(eng->status),
                 eng->model == VL_MODEL_VL70M ? "VL70-m running (44.1 kHz stereo)"
                                              : "VL1 V2.00 running (48.0 kHz stereo)");
    } else {
        snprintf(eng->status, sizeof(eng->status), "No audio device");
    }

    int cur_buf = 0;
    DWORD start_tick = GetTickCount();
    uint64_t rendered = 0;

    while (eng->running) {
        if (has_audio) {
            WAVEHDR *h = &eng->hdrs[cur_buf];
            while (eng->running && !(h->dwFlags & WHDR_DONE)) {
                WaitForSingleObject(eng->audio_event, 20);
            }
            if (!eng->running) break;
            for (int i = 0; i < ENGINE_BLOCK_FRAMES; i++) {
                float l, r;
                engine_step_one(eng, &l, &r);
                eng->pcm_bufs[cur_buf][i * 2] = to_s16(l);
                eng->pcm_bufs[cur_buf][i * 2 + 1] = to_s16(r);
            }
            waveOutWrite(eng->wave_out, h, sizeof(WAVEHDR));
            cur_buf = (cur_buf + 1) % ENGINE_NUM_BUFS;
        } else {
            for (int i = 0; i < ENGINE_BLOCK_FRAMES; i++) {
                float l, r;
                engine_step_one(eng, &l, &r);
            }
            rendered += ENGINE_BLOCK_FRAMES;
            DWORD target_ms = (DWORD)((rendered * 1000u) / (uint64_t)eng->sample_rate);
            DWORD elapsed_ms = GetTickCount() - start_tick;
            if (target_ms > elapsed_ms) {
                Sleep(target_ms - elapsed_ms);
            }
        }
    }

    if (has_audio) {
        waveOutReset(eng->wave_out);
        for (int i = 0; i < ENGINE_NUM_BUFS; i++) {
            waveOutUnprepareHeader(eng->wave_out, &eng->hdrs[i], sizeof(WAVEHDR));
        }
        waveOutClose(eng->wave_out);
        eng->wave_out = NULL;
    }
    if (eng->audio_event) {
        CloseHandle(eng->audio_event);
        eng->audio_event = NULL;
    }
    return 0;
}

VlEngine *vl_engine_create(VlModel model, const char *rom_path) {
    VlEngine *eng = (VlEngine *)calloc(1, sizeof(VlEngine));
    if (!eng) return NULL;
    eng->model = model;
    eng->midi_in_index = -1;
    if (model == VL_MODEL_VL70M) {
        eng->sample_rate = VL70_SAMPLE_RATE;
        eng->smf_boot_samples = (uint64_t)VL70_SAMPLE_RATE * ENGINE_BOOT_VL70;
        if (!vl70_machine_init(&eng->vl70, rom_path)) { free(eng); return NULL; }
        snprintf(eng->status, sizeof(eng->status), "VL70-m ready (44.1 kHz stereo)");
    } else {
        eng->sample_rate = VL1_SAMPLE_RATE;
        eng->smf_boot_samples = (uint64_t)VL1_SAMPLE_RATE * ENGINE_BOOT_VL1;
        if (!vl1_machine_init(&eng->vl1, rom_path)) { free(eng); return NULL; }
        snprintf(eng->status, sizeof(eng->status), "VL1 V2.00 ready (48.0 kHz stereo)");
    }
    InitializeCriticalSection(&eng->midi_lock);
    InitializeCriticalSection(&eng->smf_lock);
    return eng;
}

void vl_engine_destroy(VlEngine *eng) {
    if (!eng) return;
    vl_engine_stop_and_save(eng);
    if (eng->smf_loaded) vl_smf_free(&eng->smf);
    if (eng->model == VL_MODEL_VL70M) vl70_machine_free(&eng->vl70);
    else vl1_machine_free(&eng->vl1);
    DeleteCriticalSection(&eng->midi_lock);
    DeleteCriticalSection(&eng->smf_lock);
    free(eng);
}

VlModel vl_engine_get_model(const VlEngine *eng) { return eng ? eng->model : VL_MODEL_VL70M; }
int vl_engine_get_sample_rate(const VlEngine *eng) { return eng ? eng->sample_rate : 48000; }

bool vl_engine_start_audio(VlEngine *eng) {
    if (!eng || eng->running) return false;
    eng->vl70.abort = false;
    eng->running = true;
    eng->audio_thread = CreateThread(NULL, 0, audio_thread_proc, eng, 0, NULL);
    if (!eng->audio_thread) { eng->running = false; return false; }
    SetThreadPriority(eng->audio_thread, THREAD_PRIORITY_TIME_CRITICAL);
    return true;
}

void vl_engine_stop_and_save(VlEngine *eng) {
    if (!eng) return;
    vl_engine_select_midi_input(eng, -1);
    if (eng->running) {
        eng->running = false;
        eng->vl70.abort = true;
        if (eng->audio_thread) {
            WaitForSingleObject(eng->audio_thread, INFINITE);
            CloseHandle(eng->audio_thread);
            eng->audio_thread = NULL;
        }
    }
    if (eng->initialized) {
        /* RAM that the firmware has not finished setting up must not pass for a valid save. */
        bool ok = true;
        if (eng->model == VL_MODEL_VL70M) {
            if (eng->vl70.initialized) ok = vl70_machine_save_ram(&eng->vl70);
        } else if (eng->vl1.auto_select_phase == 2) {
            ok = vl1_machine_save_sram(&eng->vl1);
        }
        if (!ok) fprintf(stderr, "Could not write the battery RAM file.\n");
        eng->initialized = false;
    }
    snprintf(eng->status, sizeof(eng->status), "Stopped");
}

bool vl_engine_is_running(const VlEngine *eng) { return eng && eng->running; }

void vl_engine_run_samples(VlEngine *eng, int count) {
    float l, r;
    for (int i = 0; i < count; i++) engine_step_one(eng, &l, &r);
}

void vl_engine_render_stereo(VlEngine *eng, float *interleaved_lr, int frames) {
    for (int i = 0; i < frames; i++) {
        engine_step_one(eng, &interleaved_lr[i * 2], &interleaved_lr[i * 2 + 1]);
    }
}

int vl_engine_list_midi_inputs(char names[][128], int max_count) {
    UINT n = midiInGetNumDevs();
    int out = 0;
    for (UINT i = 0; i < n && out < max_count; i++) {
        MIDIINCAPSA caps;
        if (midiInGetDevCapsA(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            snprintf(names[out], 128, "%s", caps.szPname);
            out++;
        }
    }
    return out;
}

bool vl_engine_select_midi_input(VlEngine *eng, int index) {
    if (!eng) return false;
    if (eng->midi_in) {
        eng->midi_in_closing = true;
        midiInStop(eng->midi_in);
        midiInReset(eng->midi_in);
        for (int i = 0; i < SYSEX_NUM_BUFS; i++) {
            midiInUnprepareHeader(eng->midi_in, &eng->sysex_hdrs[i], sizeof(MIDIHDR));
        }
        midiInClose(eng->midi_in);
        eng->midi_in = NULL;
    }
    eng->midi_in_index = -1;
    if (index < 0) return true;
    MMRESULT mr = midiInOpen(&eng->midi_in, (UINT)index, (DWORD_PTR)midi_in_proc,
                             (DWORD_PTR)eng, CALLBACK_FUNCTION);
    if (mr != MMSYSERR_NOERROR) { eng->midi_in = NULL; return false; }
    eng->midi_in_closing = false;
    memset(eng->sysex_hdrs, 0, sizeof(eng->sysex_hdrs));
    for (int i = 0; i < SYSEX_NUM_BUFS; i++) {
        MIDIHDR *hdr = &eng->sysex_hdrs[i];
        hdr->lpData = eng->sysex_bufs[i];
        hdr->dwBufferLength = SYSEX_BUF_SIZE;
        midiInPrepareHeader(eng->midi_in, hdr, sizeof(*hdr));
        midiInAddBuffer(eng->midi_in, hdr, sizeof(*hdr));
    }
    midiInStart(eng->midi_in);
    eng->midi_in_index = index;
    return true;
}

bool vl_engine_select_midi_input_by_name(VlEngine *eng, const char *substr) {
    if (!eng || !substr || !substr[0]) return false;
    char names[32][128];
    int n = vl_engine_list_midi_inputs(names, 32);
    for (int i = 0; i < n; i++) {
        const char *h = names[i];
        size_t nl = strlen(substr);
        for (const char *p = h; *p; p++) {
            if (_strnicmp(p, substr, nl) == 0) {
                return vl_engine_select_midi_input(eng, i);
            }
        }
    }
    return false;
}

int vl_engine_get_selected_midi_input(const VlEngine *eng) { return eng ? eng->midi_in_index : -1; }

void vl_engine_send_midi_bytes(VlEngine *eng, const uint8_t *msg, int len) {
    if (!eng || !msg || len <= 0) return;
    EnterCriticalSection(&eng->midi_lock);
    if (eng->model == VL_MODEL_VL70M) vl70_machine_queue_midi(&eng->vl70, msg, len);
    else vl1_machine_queue_midi(&eng->vl1, msg, len);
    LeaveCriticalSection(&eng->midi_lock);
}

void vl_engine_send_midi_note(VlEngine *eng, int note, int vel, bool on) {
    if (!eng) return;
    int n = note < 0 ? 0 : (note > 127 ? 127 : note);
    int v = vel < 0 ? 0 : (vel > 127 ? 127 : vel);
    if (on && v > 0) {
        if (vl_engine_is_auto_breath(eng)) {
            int bc = 56 + (v >> 1);
            if (bc < 72) bc = 72;
            if (bc > 120) bc = 120;
            vl_engine_send_midi_cc(eng, 2, bc);
        }
        if (eng->model == VL_MODEL_VL70M) eng->vl70.active_notes++;
        else eng->vl1.active_notes++;
        uint8_t msg[3] = { 0x90u, (uint8_t)n, (uint8_t)v };
        vl_engine_send_midi_bytes(eng, msg, 3);
    } else {
        int left;
        if (eng->model == VL_MODEL_VL70M) {
            if (eng->vl70.active_notes > 0) eng->vl70.active_notes--;
            left = eng->vl70.active_notes;
        } else {
            if (eng->vl1.active_notes > 0) eng->vl1.active_notes--;
            left = eng->vl1.active_notes;
        }
        uint8_t msg[3] = { 0x80u, (uint8_t)n, 0u };
        vl_engine_send_midi_bytes(eng, msg, 3);
        if (left == 0 && vl_engine_is_auto_breath(eng)) {
            vl_engine_send_midi_cc(eng, 2, 0);
        }
    }
}

void vl_engine_send_midi_cc(VlEngine *eng, int cc, int val) {
    if (!eng) return;
    int c = cc < 0 ? 0 : (cc > 127 ? 127 : cc);
    int v = val < 0 ? 0 : (val > 127 ? 127 : val);
    if (eng->model == VL_MODEL_VL1 && c == 2) {
        vl1_panel_set_breath(&eng->vl1.panel_state, v);
    }
    uint8_t msg[3] = { 0xB0u, (uint8_t)c, (uint8_t)v };
    vl_engine_send_midi_bytes(eng, msg, 3);
}

void vl_engine_send_midi_pitch_bend(VlEngine *eng, int val0to127) {
    if (!eng) return;
    int msb = val0to127 < 0 ? 0 : (val0to127 > 127 ? 127 : val0to127);
    uint8_t msg[3] = { 0xE0u, 0u, (uint8_t)msb };
    vl_engine_send_midi_bytes(eng, msg, 3);
}

bool vl_engine_load_smf(VlEngine *eng, const char *path) {
    if (!eng || !path) return false;
    VlSmfPlayer next;
    if (vl_smf_load(&next, path) != 0) return false;
    EnterCriticalSection(&eng->smf_lock);
    if (eng->smf_loaded) vl_smf_free(&eng->smf);
    eng->smf = next;
    eng->smf_paused = false;
    eng->smf_loaded = true;
    LeaveCriticalSection(&eng->smf_lock);
    const char *base = strrchr(path, '\\');
    const char *base2 = strrchr(path, '/');
    if (base2 && (!base || base2 > base)) base = base2;
    snprintf(eng->smf_name, sizeof(eng->smf_name), "%s", base ? base + 1 : path);
    return true;
}

void vl_engine_smf_set_paused(VlEngine *eng, bool paused) { if (eng) eng->smf_paused = paused; }
bool vl_engine_smf_is_paused(const VlEngine *eng) { return eng && eng->smf_paused; }
void vl_engine_smf_restart(VlEngine *eng) {
    if (!eng || !eng->smf_loaded) return;
    EnterCriticalSection(&eng->smf_lock);
    vl_smf_reset(&eng->smf);
    eng->smf_paused = false;
    LeaveCriticalSection(&eng->smf_lock);
}
bool vl_engine_smf_is_active(const VlEngine *eng) { return eng && eng->smf_loaded; }
bool vl_engine_smf_is_finished(const VlEngine *eng) { return eng && eng->smf_loaded && vl_smf_is_finished(&eng->smf); }
double vl_engine_smf_get_position_sec(const VlEngine *eng) { return (eng && eng->smf_loaded) ? vl_smf_get_position_sec(&eng->smf) : 0.0; }
double vl_engine_smf_get_duration_sec(const VlEngine *eng) { return (eng && eng->smf_loaded) ? vl_smf_get_duration_sec(&eng->smf) : 0.0; }
const char *vl_engine_smf_get_name(const VlEngine *eng) { return (eng && eng->smf_loaded) ? eng->smf_name : ""; }

void vl_engine_set_volume(VlEngine *eng, float vol) {
    if (!eng) return;
    if (vol < 0.0f) vol = 0.0f;
    if (vol > VL_ENGINE_MAX_VOLUME) vol = VL_ENGINE_MAX_VOLUME;
    if (eng->model == VL_MODEL_VL70M) eng->vl70.volume = vol;
    else vl1_panel_set_master_volume(&eng->vl1.panel_state, vol);
}

float vl_engine_get_volume(const VlEngine *eng) {
    if (!eng) return 1.0f;
    return eng->model == VL_MODEL_VL70M ? eng->vl70.volume
                                        : vl1_panel_get_master_volume(&((VlEngine *)eng)->vl1.panel_state);
}

void vl_engine_set_fx_enabled(VlEngine *eng, bool enabled) {
    if (!eng) return;
    if (eng->model == VL_MODEL_VL70M) eng->vl70.meg_enabled = enabled;
    else vl1_panel_set_fx_enabled(&eng->vl1.panel_state, enabled);
}

bool vl_engine_is_fx_enabled(const VlEngine *eng) {
    if (!eng) return true;
    return eng->model == VL_MODEL_VL70M ? eng->vl70.meg_enabled
                                        : vl1_panel_is_fx_enabled(&((VlEngine *)eng)->vl1.panel_state);
}

void vl_engine_set_auto_breath(VlEngine *eng, bool enabled) {
    if (!eng) return;
    if (eng->model == VL_MODEL_VL70M) eng->vl70.auto_breath = enabled;
    else vl1_panel_set_auto_breath(&eng->vl1.panel_state, enabled);
}

bool vl_engine_is_auto_breath(const VlEngine *eng) {
    if (!eng) return true;
    return eng->model == VL_MODEL_VL70M ? eng->vl70.auto_breath
                                        : vl1_panel_is_auto_breath(&((VlEngine *)eng)->vl1.panel_state);
}

float vl_engine_get_peak_left(VlEngine *eng) {
    if (!eng) return 0.0f;
    if (eng->model == VL_MODEL_VL70M) { float p = eng->vl70.peak_l; eng->vl70.peak_l = 0.0f; return p; }
    return vl1_panel_take_peak_left(&eng->vl1.panel_state);
}

float vl_engine_get_peak_right(VlEngine *eng) {
    if (!eng) return 0.0f;
    if (eng->model == VL_MODEL_VL70M) { float p = eng->vl70.peak_r; eng->vl70.peak_r = 0.0f; return p; }
    return vl1_panel_take_peak_right(&eng->vl1.panel_state);
}

bool vl_engine_is_midi_activity(const VlEngine *eng) {
    if (!eng) return false;
    if (eng->model == VL_MODEL_VL70M) return (int32_t)(eng->vl70.midi_led_until_ms - GetTickCount()) > 0;
    return vl1_panel_is_midi_activity(&((VlEngine *)eng)->vl1.panel_state);
}

const char *vl_engine_get_status(const VlEngine *eng) { return eng ? eng->status : ""; }

Vl1PanelState *vl_engine_get_vl1_panel_state(VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL1) ? &eng->vl1.panel_state : NULL;
}
Vl70Panel *vl_engine_get_vl70_panel(VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL70M) ? &eng->vl70.panel : NULL;
}
Vl70MuLcd *vl_engine_get_vl70_lcd(VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL70M) ? &eng->vl70.lcd : NULL;
}
const Vl70MuLcdSvg *vl_engine_get_vl70_svg(const VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL70M && eng->vl70.has_svg) ? &eng->vl70.svg : NULL;
}
const uint8_t *vl_engine_get_vl70_cgrom(const VlEngine *eng) {
    return (eng && eng->model == VL_MODEL_VL70M && eng->vl70.has_cgrom) ? eng->vl70.cgrom : NULL;
}
