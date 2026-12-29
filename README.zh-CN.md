# VLEmu

[English](README.md)

VLEmu 可在 Windows 上模拟 Yamaha VL1 和 VL70-m 两款物理建模合成器。它在模拟的 CPU 上运行原机固件，由固件驱动模拟的音源芯片。

你可以用屏幕键盘或外接 MIDI 控制器演奏，发送 SysEx 消息，也可以播放标准 MIDI 文件，或将其离线渲染为立体声 WAV 文件。

| 机型 | CPU | 音源 | 采样率 |
| --- | --- | --- | --- |
| VL70-m | H8/3002 | DSP-V + MEG 效果器 | 44.1 kHz |
| VL1 | 3 × TMP68301（68000 核心） | 4 × DSP-V | 48 kHz |

## 快速开始

只需准备要使用的机型对应的固件。项目不附带 ROM 或 LCD 图形文件。如果你下载的是源码，请先[编译程序](#编译)。

1. 在 `vlemu.exe` 所在目录新建 `roms` 文件夹。按下方目录结构放入从自有设备中提取的 ROM 文件。压缩包请先解压。
2. 双击 `VL1.bat` 或 `VL70-m.bat` 打开对应机型的面板。直接运行 `vlemu.exe` 默认启动 VL1。
3. 等固件启动后，点击屏幕键盘试奏。要播放 MIDI 文件，也可以直接把 `.mid` 或 `.midi` 文件拖到对应的启动脚本上。

**按键后没有声音？** 许多音色需要呼吸控制信号（MIDI CC 2）才能发声。使用屏幕键盘时，请打开 `AUTO BC`。如果使用外接 MIDI 控制器或播放 MIDI 文件，请确认控制器或文件本身会发送 CC 2。

### ROM 文件

```
roms/
  vl70/
    VL70-m.bin          固件，必需
    hd44780u_b04.bin    LCD 字库 ROM（4096 字节），可选
    mulcd.svg           LCD 图形，可选
  vl1/
    vl1v2h.ic26         V2.00 固件，偶数字节，必需
    vl1v2l.ic67         V2.00 固件，奇数字节，必需
```

- **VL1** 也支持单个 `vl1v2.bin` 文件，其中包含按奇偶字节交织合并的两份固件数据。
- **VL70-m** 缺少 `hd44780u_b04.bin` 时会使用内置 ASCII 字体。缺少 `mulcd.svg` 时，LCD 只显示文字，不显示图标。

### 自定义 ROM 路径

VLEmu 依次在以下位置查找机型子目录（`vl1` 或 `vl70`）。

1. 环境变量 `VLEMU_ROM_PATH` 指定的目录（如已设置）
2. 当前工作目录下的 `roms`
3. `vlemu.exe` 所在目录下的 `roms`

也可以用 `--rom=<路径>` 直接指定固件文件。对于 VL1，还可以指定存放两份固件的目录。

## 使用说明

### 命令行

在 `vlemu.exe` 所在目录打开 PowerShell，按需运行以下命令。

```powershell
.\vlemu.exe --vl70m                      # VL70-m 面板
.\vlemu.exe --vl1                        # VL1 面板（默认）
.\vlemu.exe --vl1 --midi=song.mid        # 固件启动后播放 MIDI 文件
.\vlemu.exe --list-midi                  # 列出 MIDI 输入设备
.\vlemu.exe --vl70m --midi=0             # 使用 0 号 MIDI 输入，也可以写设备名的一部分
.\vlemu.exe --vl1 --headless --midi=song.mid                  # 无窗口播放
.\vlemu.exe --vl1 --headless --midi=song.mid --wav=song.wav   # 渲染为 16 位 WAV
.\vlemu.exe --vl70m --screenshot=panel.png --screenshot-sec=6
```

无窗口运行时，`--seconds=N` 将运行时间限制为 N 秒。导出 WAV 时，计时从固件启动完成后开始。运行 `.\vlemu.exe --help` 可查看全部选项。

### 保存设置和音色

退出时，VLEmu 会将原机由电池供电的 RAM 内容保存到当前工作目录下的 `VL70-m-ram.bin` 或 `vl1-sram.bin`。下次启动时，程序会读取对应文件。如果文件不存在，则使用出厂设置。

要退出程序，请关闭窗口。面板上的电源键不会关闭模拟器。

### 键盘快捷键

| VL70-m | 按键 |
| --- | --- |
| PLAY / EDIT / UTIL / EFFECT / MODE / BREATH | 空格 / E / U / F / M / B |
| MIDI/WX | I |
| PART + / − | P / Shift+P |
| SELECT − / + | 左 / 右 |
| VALUE − / + | 下 / 上 |
| ENTER / EXIT | 回车 / Esc |

| VL1 | 按键 |
| --- | --- |
| F1–F8 | F1–F8 |
| PLAY / EDIT / UTILITY / COPY / STORE | P / E / U / C / S |
| 光标 | 方向键 |
| DEC / INC | − 或 [ / + 或 ] |
| 数据转盘 | Page Up / Page Down |
| ENTER / EXIT | 回车或空格 / Esc |

## 已知限制

- 仅支持 Windows。
- VL70-m 的 MEG 效果器程序存储在芯片内部的掩膜 ROM 中，目前尚未提取。VLEmu 根据固件写入的寄存器值和系数模拟效果器，实际听感可能与原机有所不同。
- VL1 软盘镜像只读。

## 编译

VLEmu 使用 C11 编写，依赖 Windows API 和 C 运行库。请安装 CMake 3.20 或更高版本，并任选以下一种工具链。

### Visual Studio（MSVC）

在 Visual Studio 安装程序中选择“使用 C++ 的桌面开发”，确保 MSVC 支持 C11 原子操作。然后在项目根目录打开 PowerShell，执行以下命令。

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release
```

生成的程序位于 `build-msvc/Release/vlemu.exe`。运行 `cmake --install build-msvc --config Release --prefix dist` 可将程序和启动脚本一起复制到 `dist` 目录。

### MinGW-w64

可使用 GCC 或 Clang 配合 Ninja 编译。以下示例使用 GCC，请在 [MSYS2](https://www.msys2.org/) 的 UCRT64 终端中执行。

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja
cmake -S . -B build -G Ninja
cmake --build build
cmake --install build --prefix dist
```

编译生成的 `build/vlemu.exe` 会和两个启动脚本一起复制到 `dist` 目录。安装好 GCC 工具链后，也可以直接双击 `build.bat` 完成编译和安装。

## 测试

```powershell
# MSVC
ctest --test-dir build-msvc -C Release --output-on-failure

# MinGW-w64
ctest --test-dir build -j 4 --output-on-failure
```

需要 ROM 的测试默认在源码目录的 `roms` 中查找，配置时可用 `-DVLEMU_TEST_ROM_DIR=<目录>` 更改。缺少对应固件时，CTest 会跳过相应的整机测试。`peripherals` 和 `io_util` 只跳过需要文件的部分，并在输出中说明。

## 模拟原理

原机固件在模拟的 CPU 上运行，并将微码加载到 DSP-V 中执行。VL70-m 和 VL1 共用同一个 DSP-V 解释器。

我们结合固件、维修手册和芯片数据手册分析 CPU 的行为，并参考原始固件和对应的软件算法，逆向分析 DSP-V 的指令和微码。为了验证模拟效果，我们将模拟器的输出与实机录音进行了对比。由于部分技术资料缺失，模拟结果与实机仍有差异。

## 源码结构

| 文件 | 内容 |
| --- | --- |
| `vl_h83002`、`vl_m68000`、`vl_tmp68301` | CPU 核心与片上外设 |
| `vl_dspv_core`、`vl_dspv70`、`vl_meg` | DSP-V 解释器、VL70-m 侧主机接口、MEG 效果器 |
| `vl_vl70_hw`、`vl_vl1_panel_hw`、`vl_t6963c`、`vl_fdc` | 面板、LCD、软盘控制器 |
| `vl_machine_vl70`、`vl_machine_vl1` | 各机型的内存映射与调度 |
| `vl_engine` | 音频输出、MIDI 输入、MIDI 文件播放 |
| `vl_gfx`、`vl_gui_vl70`、`vl_gui_vl1` | 绘图与面板窗口 |
| `vl_assets`、`vl_smf`、`vl_ringbuf` | 文件查找、MIDI 文件解析、MIDI 队列 |

## 项目沿革

项目最初用 Java 编写，先实现了 VL70-m，随后加入 VL1。开源前，我们简化了代码，并将模拟器从 Java 移植到 C。本仓库仅包含 C 版本。

## 贡献者

| 贡献者 | 内容 |
| --- | --- |
| mckuhei | 项目发起人，负责 H8/3002 核心、中断、串口与 LCD |
| NplusXD (ne3i) | DSP-V 研究 |

## 致谢

DSP-V 主机接口的部分实现参考了 Olivier Galibert 编写的 [MAME dspv.cpp](https://github.com/mamedev/mame/blob/master/src/devices/sound/dspv.cpp)（BSD-3-Clause）。

## 许可证

VLEmu 采用 [BSD 3-Clause 许可证](LICENSE)。请勿将 ROM 镜像提交到仓库或打包到发布版本中。

Yamaha、VL1 和 VL70-m 均为 Yamaha Corporation 的商标，在此仅用于标明模拟的机型。本项目独立开发，与 Yamaha 无隶属关系，也未获其官方认可。
