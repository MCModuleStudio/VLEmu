#include "vl_engine.h"
#include "vl_gui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <windows.h>

#define MAX_SECONDS 20000

static volatile bool g_stop_requested = false;
static HANDLE g_finished;

static BOOL WINAPI ctrl_handler(DWORD ctrl_type) {
    g_stop_requested = true;
    /* Windows ends the process when this returns, except after Ctrl+C and Ctrl+Break. */
    if (ctrl_type != CTRL_C_EVENT && ctrl_type != CTRL_BREAK_EVENT) WaitForSingleObject(g_finished, 5000);
    return TRUE;
}

static void print_usage(void) {
    printf("vlemu - Native Yamaha VL70-m / VL1 Virtual Acoustic Synthesizer Emulator\n"
           "\n"
           "Usage: vlemu [options]\n"
           "  -vl70m, --vl70m, -vl70        Launch Yamaha VL70-m (44.1 kHz, H8/3002 + DSP-V + MEG)\n"
           "  -vl1,   --vl1,   -vl1m        Launch Yamaha VL1 (48.0 kHz, 3x TMP68301 + 4x DSP-V)\n"
           "  -headless, --headless         Run without GUI window (offline WAV or live console)\n"
           "  --rom=<path>                  ROM file (VL70-m.bin, vl1v2.bin) or VL1 ROM folder\n"
           "  --midi=<file.mid|idx|name>    SMF MIDI file to play OR WinMM MIDI IN device\n"
           "  --wav=<out.wav>               Render a stereo 16-bit WAV offline (needs --headless)\n"
           "  --seconds=<N>                 Seconds to run (--headless) or to render after boot (--wav)\n"
           "  --screenshot=<out.png>        Capture GUI window PNG and exit\n"
           "  --screenshot-sec=<N>          Delay before screenshot (default: 3.0s)\n"
           "  --list-midi                   List WinMM MIDI input devices and exit\n"
           "  -h, --help                    Show this help message\n");
}

static bool is_digits(const char *s) {
    if (!s || !*s) return false;
    for (; *s; s++) if (!isdigit((unsigned char)*s)) return false;
    return true;
}

static bool file_exists(const char *path) {
    if (!path || !*path) return false;
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static bool write_wav_header(FILE *f, uint32_t frames, uint32_t sr) {
    uint32_t data_bytes = frames * 4u;
    uint32_t riff_bytes = 36u + data_bytes;
    uint32_t fmt_len = 16u, byte_rate = sr * 4u;
    uint16_t audio_fmt = 1u, channels = 2u, block_align = 4u, bps = 16u;

    fwrite("RIFF", 1, 4, f); fwrite(&riff_bytes, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt_len, 4, 1, f);
    fwrite(&audio_fmt, 2, 1, f); fwrite(&channels, 2, 1, f);
    fwrite(&sr, 4, 1, f); fwrite(&byte_rate, 4, 1, f);
    fwrite(&block_align, 2, 1, f); fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
    return !ferror(f);
}

static bool render_wav(VlEngine *eng, const char *path, uint32_t frames) {
    enum { BLOCK = 4096 };
    static float lr[BLOCK * 2];
    static int16_t pcm[BLOCK * 2];

    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = write_wav_header(f, frames, (uint32_t)vl_engine_get_sample_rate(eng));
    while (ok && frames > 0) {
        int n = frames < BLOCK ? (int)frames : BLOCK;
        vl_engine_render_stereo(eng, lr, n);
        for (int i = 0; i < n * 2; i++) {
            float x = isfinite(lr[i]) ? lr[i] : 0.0f;
            x = x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x);
            pcm[i] = (int16_t)lrintf(x * 32767.0f);
        }
        ok = fwrite(pcm, 4, (size_t)n, f) == (size_t)n;
        frames -= (uint32_t)n;
    }
    return fclose(f) == 0 && ok;
}

int main(int argc, char **argv) {
    VlModel model = VL_MODEL_VL1;
    const char *rom_path = NULL;
    const char *midi_arg = NULL;
    const char *wav_path = NULL;
    const char *shot_path = NULL;
    double seconds = 0.0;
    double shot_sec = 3.0;
    bool list_midi = false;
    bool headless = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            print_usage();
            return 0;
        } else if (strcmp(a, "--list-midi") == 0) {
            list_midi = true;
        } else if (strcmp(a, "-headless") == 0 || strcmp(a, "--headless") == 0) {
            headless = true;
        } else if (strcmp(a, "-vl70m") == 0 || strcmp(a, "--vl70m") == 0 || strcmp(a, "-vl70") == 0) {
            model = VL_MODEL_VL70M;
        } else if (strcmp(a, "-vl1") == 0 || strcmp(a, "--vl1") == 0 || strcmp(a, "-vl1m") == 0) {
            model = VL_MODEL_VL1;
        } else if (strncmp(a, "--rom=", 6) == 0) {
            rom_path = a + 6;
        } else if (strcmp(a, "--rom") == 0 && i + 1 < argc) {
            rom_path = argv[++i];
        } else if (strncmp(a, "--midi=", 7) == 0) {
            midi_arg = a + 7;
        } else if (strcmp(a, "--midi") == 0 && i + 1 < argc) {
            midi_arg = argv[++i];
        } else if (strncmp(a, "--wav=", 6) == 0) {
            wav_path = a + 6;
        } else if (strcmp(a, "--wav") == 0 && i + 1 < argc) {
            wav_path = argv[++i];
        } else if (strncmp(a, "--seconds=", 10) == 0) {
            seconds = atof(a + 10);
        } else if (strcmp(a, "--seconds") == 0 && i + 1 < argc) {
            seconds = atof(argv[++i]);
        } else if (strncmp(a, "--screenshot=", 13) == 0) {
            shot_path = a + 13;
        } else if (strcmp(a, "--screenshot") == 0 && i + 1 < argc) {
            shot_path = argv[++i];
        } else if (strncmp(a, "--screenshot-sec=", 17) == 0) {
            shot_sec = atof(a + 17);
        } else {
            fprintf(stderr, "Unknown option: %s (use --help)\n", a);
            return 1;
        }
    }

    if (list_midi) {
        char names[32][128];
        int n = vl_engine_list_midi_inputs(names, 32);
        printf("WinMM MIDI input devices (%d):\n", n);
        for (int i = 0; i < n; i++) printf("  [%d] %s\n", i, names[i]);
        return 0;
    }

    if (wav_path && !headless) {
        fprintf(stderr, "--wav needs --headless\n");
        return 1;
    }
    if (!(seconds >= 0.0 && seconds <= MAX_SECONDS)) {
        fprintf(stderr, "--seconds must be between 0 and %d\n", MAX_SECONDS);
        return 1;
    }

    VlEngine *eng = vl_engine_create(model, rom_path);
    if (!eng) {
        fprintf(stderr, "Failed to initialize %s engine.\n",
                model == VL_MODEL_VL70M ? "VL70-m" : "VL1");
        return 1;
    }

    if (midi_arg && midi_arg[0]) {
        if (file_exists(midi_arg)) {
            if (!vl_engine_load_smf(eng, midi_arg)) {
                fprintf(stderr, "Failed to load MIDI file: %s\n", midi_arg);
                vl_engine_destroy(eng);
                return 1;
            }
            printf("Loaded SMF MIDI file: %s (%.2fs)\n", midi_arg, vl_engine_smf_get_duration_sec(eng));
        } else if (is_digits(midi_arg)) {
            if (!vl_engine_select_midi_input(eng, atoi(midi_arg))) {
                fprintf(stderr, "Failed to open MIDI input #%s\n", midi_arg);
            }
        } else {
            if (!vl_engine_select_midi_input_by_name(eng, midi_arg)) {
                fprintf(stderr, "No MIDI input matching '%s'\n", midi_arg);
            }
        }
    }

    if (headless) {
        if (wav_path && wav_path[0]) {
            if (!vl_engine_prepare(eng)) {
                fprintf(stderr, "VL70-m Factory Set failed.\n");
                vl_engine_destroy(eng);
                return 1;
            }
            int sr = vl_engine_get_sample_rate(eng);
            double boot_sec = vl_engine_get_boot_sec(eng);
            double play_sec = seconds > 0.0 ? seconds
                            : (vl_engine_smf_is_active(eng) ? vl_engine_smf_get_duration_sec(eng) + 3.0 : 5.0);
            if (play_sec > MAX_SECONDS) play_sec = MAX_SECONDS;
            uint32_t frames = (uint32_t)ceil((boot_sec + play_sec) * sr);
            printf("Rendering %.1f s of boot and %.1f s of audio to %s at %d Hz...\n",
                   boot_sec, play_sec, wav_path, sr);
            bool ok = render_wav(eng, wav_path, frames);
            vl_engine_destroy(eng);
            if (!ok) { fprintf(stderr, "Failed to write WAV: %s\n", wav_path); return 1; }
            printf("Wrote %s\n", wav_path);
            return 0;
        }

        g_finished = CreateEventA(NULL, TRUE, FALSE, NULL);
        SetConsoleCtrlHandler(ctrl_handler, TRUE);
        printf("Running %s headless (Ctrl+C to stop)...\n",
               model == VL_MODEL_VL70M ? "VL70-m" : "VL1");
        if (!vl_engine_start_audio(eng)) {
            fprintf(stderr, "Could not start the audio thread.\n");
            vl_engine_destroy(eng);
            return 1;
        }
        DWORD start_ms = GetTickCount();
        DWORD tail_start_ms = 0;
        while (!g_stop_requested) {
            Sleep(50);
            DWORD elapsed_ms = GetTickCount() - start_ms;
            if (seconds > 0.0 && elapsed_ms >= (DWORD)(seconds * 1000.0)) break;
            if (vl_engine_smf_is_active(eng) && vl_engine_smf_is_finished(eng)) {
                if (tail_start_ms == 0) tail_start_ms = GetTickCount();
                else if (GetTickCount() - tail_start_ms >= 3000u) break;
            }
        }
        vl_engine_destroy(eng);
        SetEvent(g_finished);
        return 0;
    }

    if (!vl_engine_start_audio(eng)) {
        fprintf(stderr, "Could not start the audio thread.\n");
        vl_engine_destroy(eng);
        return 1;
    }
    int rc = vl_gui_run(eng, shot_path, shot_sec);
    vl_engine_destroy(eng);
    return rc;
}
