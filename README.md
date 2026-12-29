# VLEmu

[中文说明](README.zh-CN.md)

VLEmu emulates the Yamaha VL1 and VL70-m physical modeling synthesizers on Windows. It runs the original firmware on emulated CPUs and sound chips.

You can play either instrument from its on-screen keyboard or a MIDI controller, send SysEx messages, play Standard MIDI Files, and render them to stereo WAV files offline.

| Model | CPU | Sound chips | Sample rate |
| --- | --- | --- | --- |
| VL70-m | H8/3002 | DSP-V + MEG effects | 44.1 kHz |
| VL1 | 3 × TMP68301 (68000 core) | 4 × DSP-V | 48 kHz |

## Quick start

You need the firmware for the model you want to use. ROMs and LCD artwork are not included. If you only have the source code, [build VLEmu](#build) first.

1. Create a `roms` folder next to `vlemu.exe`. Place the uncompressed ROM files from your own instrument in the matching subfolder shown below.
2. Double-click `VL1.bat` or `VL70-m.bat` to open the corresponding panel. Running `vlemu.exe` directly opens the VL1.
3. Once the firmware has booted, play a note on the on-screen keyboard. To play a MIDI file, drop a `.mid` or `.midi` file onto either launcher.

**No sound?** Many voices need breath control (MIDI CC 2). Enable `AUTO BC` for the on-screen keyboard. When using a MIDI controller or file, make sure it sends CC 2.

### ROM files

```
roms/
  vl70/
    VL70-m.bin          firmware, required
    hd44780u_b04.bin    LCD character ROM (4096 bytes), optional
    mulcd.svg           LCD artwork, optional
  vl1/
    vl1v2h.ic26         firmware V2.00, even bytes, required
    vl1v2l.ic67         firmware V2.00, odd bytes, required
```

- **VL1** accepts a single interleaved `vl1v2.bin` in place of the two ROM files.
- **VL70-m** uses a built-in ASCII font if `hd44780u_b04.bin` is missing. Without `mulcd.svg`, the LCD displays text only.

### Custom ROM paths

VLEmu looks for the model subfolder (`vl1` or `vl70`) in these locations, in order.

1. The directory specified by `VLEMU_ROM_PATH`, if set
2. `roms` in the current working directory
3. `roms` next to `vlemu.exe`

Use `--rom=<path>` to specify a firmware file directly. For the VL1, you can also specify the directory containing both ROM files.

## Usage

### Command line

Open PowerShell in the folder containing `vlemu.exe`.

```powershell
.\vlemu.exe --vl70m                      # VL70-m panel
.\vlemu.exe --vl1                        # VL1 panel (the default)
.\vlemu.exe --vl1 --midi=song.mid        # play a MIDI file once the firmware has booted
.\vlemu.exe --list-midi                  # list MIDI inputs
.\vlemu.exe --vl70m --midi=0             # use MIDI input 0; part of its name works too
.\vlemu.exe --vl1 --headless --midi=song.mid                  # play without a window
.\vlemu.exe --vl1 --headless --midi=song.mid --wav=song.wav   # render to a 16-bit WAV
.\vlemu.exe --vl70m --screenshot=panel.png --screenshot-sec=6
```

Use `--seconds=N` to limit a headless session to N seconds. When rendering a WAV file, the timer starts after the firmware boots. Run `.\vlemu.exe --help` for all options.

### Saving settings and voices

VLEmu saves battery-backed RAM to `VL70-m-ram.bin` or `vl1-sram.bin` in the current working directory on exit. It restores that file at startup or uses factory settings if the file is missing. To quit, close the window. The panel power button leaves VLEmu running.

### Keyboard shortcuts

| VL70-m | Key |
| --- | --- |
| PLAY / EDIT / UTIL / EFFECT / MODE / BREATH | Space / E / U / F / M / B |
| MIDI/WX | I |
| PART + / − | P / Shift+P |
| SELECT − / + | Left / Right |
| VALUE − / + | Down / Up |
| ENTER / EXIT | Enter / Esc |

| VL1 | Key |
| --- | --- |
| F1–F8 | F1–F8 |
| PLAY / EDIT / UTILITY / COPY / STORE | P / E / U / C / S |
| Cursor | Arrow keys |
| DEC / INC | − or [ / + or ] |
| Data dial | Page Up / Page Down |
| ENTER / EXIT | Enter or Space / Esc |

## Limitations

- Windows only.
- The VL70-m stores its MEG effects programs in an internal mask ROM that has yet to be dumped. VLEmu models the effects using register values and coefficients written by the firmware. The results may differ from the hardware.
- VL1 floppy images are read-only.

## Build

VLEmu is written in C11 and uses the Windows API and the C runtime. You need CMake 3.20 or later and one of the following toolchains.

### Visual Studio (MSVC)

Install the C++ desktop development tools with a version of MSVC that supports C11 atomics. Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release
```

The executable is `build-msvc/Release/vlemu.exe`. To include the launchers, run `cmake --install build-msvc --config Release --prefix dist`.

### MinGW-w64

Use GCC or Clang with Ninja. The following example uses GCC in the [MSYS2](https://www.msys2.org/) UCRT64 shell.

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
cmake -S . -B build -G Ninja
cmake --build build
cmake --install build --prefix dist
```

This builds `build/vlemu.exe` and copies it to `dist` with both launchers. Once the GCC toolchain is installed, you can also run `build.bat` to build and install in one step.

## Tests

```powershell
# MSVC
ctest --test-dir build-msvc -C Release --output-on-failure

# MinGW-w64
ctest --test-dir build -j 4 --output-on-failure
```

Tests that need ROMs look in `roms` in the source directory. To change it, pass `-DVLEMU_TEST_ROM_DIR=<dir>` when configuring. The three machine tests are reported as skipped when their ROM is missing. `peripherals` and `io_util` skip only the parts that need a file, and say so in their output.

## How the emulator works

The original firmware runs on emulated CPUs and uploads microcode to the DSP-V. Both models share the same DSP-V interpreter.

We studied the firmware, service manuals, and chip datasheets to reproduce CPU behavior. We reverse-engineered the DSP-V instruction set and microcode by examining the original firmware and corresponding software algorithms, then compared the output with recordings of the hardware. Gaps in the available documentation leave some differences between the emulation and the original instruments.

## Source layout

| Files | Contents |
| --- | --- |
| `vl_h83002`, `vl_m68000`, `vl_tmp68301` | CPU cores and on-chip peripherals |
| `vl_dspv_core`, `vl_dspv70`, `vl_meg` | DSP-V interpreter, its VL70-m host interface, MEG effects |
| `vl_vl70_hw`, `vl_vl1_panel_hw`, `vl_t6963c`, `vl_fdc` | Panels, LCDs, floppy controller |
| `vl_machine_vl70`, `vl_machine_vl1` | Memory map and scheduling of each machine |
| `vl_engine` | Audio output, MIDI input, MIDI file playback |
| `vl_gfx`, `vl_gui_vl70`, `vl_gui_vl1` | Drawing and panel windows |
| `vl_assets`, `vl_smf`, `vl_ringbuf` | File lookup, MIDI file reader, MIDI queue |

## Project history

The first version was written in Java. We started with the VL70-m and later added the VL1. Before the open-source release, we simplified the code and ported the emulator from Java to C. This repository contains only the C version.

## Contributors

| Contributor | Work |
| --- | --- |
| mckuhei | Project founder, H8/3002 core, interrupts, serial interface and LCD |
| NplusXD (ne3i) | DSP-V research |

## Credits

The DSP-V host interface is based in part on [MAME's dspv.cpp](https://github.com/mamedev/mame/blob/master/src/devices/sound/dspv.cpp) by Olivier Galibert (BSD-3-Clause).

## License

VLEmu is distributed under the [BSD 3-Clause License](LICENSE). Please keep ROM images out of the repository and release packages.

Yamaha, VL1, and VL70-m are trademarks of Yamaha Corporation and are used here to identify the emulated instruments. This project is independent of Yamaha and has no official endorsement from the company.
