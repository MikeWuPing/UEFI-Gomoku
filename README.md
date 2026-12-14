# 五子棋 for UEFI / Gomoku for UEFI

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Platform: UEFI x64](https://img.shields.io/badge/Platform-UEFI%20x64-blue.svg)](#简体中文)
[![Language: C](https://img.shields.io/badge/Language-C99-lightgrey.svg)](#简体中文)

[简体中文](#简体中文) | [English](#english)

---

<a id="简体中文"></a>
## 简体中文

### 演示

**在 UEFI Shell 里真实对弈的一局**（专家级 AI，48 手白方胜，终局有五连金环高亮）：

![游戏演示 GIF](assets/wuziqi_pve.gif)

*点此观看 [1280×800 原分辨率版 GIF](assets/wuziqi_pve_1280x800.gif)（6 MB）*

| 标题画面 | 对局画面 |
|---|---|
| ![标题画面](assets/screenshot_title.png) | ![对局画面](assets/screenshot_board.png) |

### 这是什么

一个 **直接运行在 BIOS/UEFI 固件环境下** 的五子棋游戏。没有操作系统、没有显卡驱动、没有任何运行时依赖——开机进 UEFI Shell，敲一个文件名，就能玩。

- **纯固件环境**：x64 UEFI Shell 应用，图形走 GOP（Graphics Output Protocol），双缓冲渲染不闪烁
- **完整键鼠支持**：键盘方向键 + 回车落子；鼠标（AbsolutePointer / SimplePointer）带软件光标、准星吸附交叉点、半透明预览子
- **可与 AI 对练**：四档难度（婴儿 → 初级 → 中级 → 专家）。专家级在 α-β 搜索（深度 2）之上叠加 **VCF 连续冲四必杀搜索**（识别跳三/跳四、冲四威胁链），并采用"最强方向 + 0.45×次强"的评估防止冲四刷分
- **现代游戏观感**：程序化多层噪声木纹棋盘、斜面木框、玻璃质感棋子（镜面高光 + 边缘透光）、标题页粒子流光与呼吸光晕、半透明 HUD 信息侧栏
- **完整对局功能**：比分跨局累计、落子历史、悔棋、重开确认、获胜五连金环高亮、结果面板

### 快速开始

前置条件：EDK2 源码（放在本项目的上一级目录）、Visual Studio 2019、Python 3、QEMU（含 OVMF）。

```bat
:: 1. 先构建一次 EmulatorPkg，得到 UEFI Shell（EDK2 工作区内）
build -p EmulatorPkg/EmulatorPkg.dsc -a X64 -t VS2019

:: 2. 构建 WuziQi.efi 并打包 FAT 磁盘镜像
powershell -File tools\Build-WuziQi.ps1

:: 3. 启动 QEMU（带窗口，直接玩）
powershell -File tools\Run-WuziQiQemu.ps1 -Interactive
```

启动后即进入标题画面：`←/→` 选择难度，`回车` 开始对弈。`H` 帮助、`A` 关于、`U` 悔棋、`N` 重开、`ESC` 回菜单。

`firmware/` 目录已附带 OVMF 固件（来自 EDK2，见 LICENSE 中的第三方声明），克隆即可直接跑 QEMU，无需另找固件。

### 目录结构

```
WuziQiPkg/            EDK2 包（DSC/DEC + 应用源码）
  Application/WuziQi/ 应用本体：Main / Game / Ai / Input / Render / 字体
  Library/            自定义 DebugPrintErrorLevel 库
tests/                宿主端单元测试（797 + 436 项检查）
tools/                构建/运行/截图/录像脚本，字体生成器
firmware/             预构建 OVMF 固件（QEMU 用）
assets/               README 用的演示 GIF 与截图
```

### 开发与测试

宿主端单元测试不需要 UEFI 环境：

```bat
build_host_tests.bat
build\test_game.exe   &   build\test_ai.exe
```

`tools/` 里的脚本构成一条完整闭环：`Build-WuziQi.ps1`（版本号自动递增 + 编译 + FAT 镜像）→ `Run-WuziQiQemu.ps1`（QEMU + QMP 驱动）→ `Check-Version.ps1`（串口版本断言）→ QMP screendump 截图取证。`tools/play_gomoku_gif.py` 能通过注入键盘指令让脚本自己下一盘完整的棋并合成 GIF。

### 关于这个项目的开发方式

本项目的全部代码由一个 **本地部署的大语言模型** 编写：**Qwen4 35B A3B（Q4 量化版）**——没有云端 API，模型就跑在开发者自己的机器上。从 EDK2 包结构、GOP 双缓冲渲染、字体点阵生成、α-β + VCF 棋力搜索，到 QMP 自动化测试与本文档，均在人机协作下由该模型完成。这也是本项目的一个隐藏卖点：**一台普通的本地机器 + 一个开源权重模型，就能写出完整的 UEFI 应用。**

### 许可

[MIT](LICENSE)。`firmware/` 中的预构建 OVMF 固件属于 EDK2 项目（BSD 许可），`tools/font8x8_basic.h` 为公有领域 8×8 字库。

---

<a id="english"></a>
## English

### Demo

**A real game played inside the UEFI Shell** (expert-level AI, white wins in 48 moves, winning five highlighted with gold rings):

![Gameplay GIF](assets/wuziqi_pve.gif)

*See also the [1280×800 full-resolution GIF](assets/wuziqi_pve_1280x800.gif) (6 MB).*

| Title screen | In game |
|---|---|
| ![Title screen](assets/screenshot_title.png) | ![In game](assets/screenshot_board.png) |

### What is this

A Gomoku (five-in-a-row) game that **runs directly in your BIOS/UEFI firmware environment**. No OS, no GPU driver, no runtime dependencies — boot into the UEFI Shell, type one filename, and play.

- **Pure firmware**: an x64 UEFI Shell application. Graphics via GOP (Graphics Output Protocol) with double buffering — zero flicker.
- **Full keyboard & mouse**: arrow keys + Enter to place stones; mouse (AbsolutePointer / SimplePointer) with a software cursor, a crosshair snapped to board intersections, and a translucent ghost-stone preview.
- **Play against the AI**: four difficulty levels (Baby → Novice → Intermediate → Expert). Expert adds a **VCF (continuous-four forced-win) search** on top of alpha-beta (depth 2), recognizing broken threes/fours and forced-move chains, scored by "best direction + 0.45 × second-best" to avoid four-spam inflation.
- **A modern look**: procedural multi-octave wood-grain board with a bevelled frame, glass-like stones (specular highlight + rim light), a particle-field title screen with a breathing halo, and a translucent HUD sidebar.
- **Full match features**: cross-round score tally, move history, undo, restart confirmation, gold rings on the winning five, and a docked result panel.

### Quick start

Prerequisites: EDK2 source tree (one directory above this project), Visual Studio 2019, Python 3, and QEMU.

```bat
:: 1. Build EmulatorPkg once to get the UEFI Shell binary (inside the EDK2 workspace)
build -p EmulatorPkg/EmulatorPkg.dsc -a X64 -t VS2019

:: 2. Build WuziQi.efi and pack the FAT disk image
powershell -File tools\Build-WuziQi.ps1

:: 3. Launch QEMU with a window and play
powershell -File tools\Run-WuziQiQemu.ps1 -Interactive
```

On the title screen: `←/→` to pick a difficulty, `Enter` to start. `H` help, `A` about, `U` undo, `N` restart, `ESC` menu.

The `firmware/` directory ships prebuilt OVMF firmware (from EDK2, see the third-party notice in `LICENSE`), so a fresh clone runs QEMU out of the box.

### Repository layout

```
WuziQiPkg/            EDK2 package (DSC/DEC + application sources)
  Application/WuziQi/ The app: Main / Game / Ai / Input / Render / fonts
  Library/            Custom DebugPrintErrorLevel library
tests/                Host-side unit tests (797 + 436 checks)
tools/                Build/run/capture scripts and font generators
firmware/             Prebuilt OVMF firmware for QEMU
assets/               Demo GIF and screenshots used by this README
```

### Development & testing

Host-side unit tests run without any UEFI environment:

```bat
build_host_tests.bat
build\test_game.exe   &   build\test_ai.exe
```

The scripts in `tools/` form a full closed loop: `Build-WuziQi.ps1` (auto version bump + compile + FAT image) → `Run-WuziQiQemu.ps1` (QEMU + QMP driving) → `Check-Version.ps1` (serial-log version assertion) → QMP screendumps as evidence. `tools/play_gomoku_gif.py` can inject keystrokes to play a complete game by itself and assemble it into a GIF.

### How this project was written

All of the code in this repository was written by a **locally deployed large language model**: **Qwen4 35B A3B (Q4 quantized)** — no cloud APIs; the model runs on the developer's own machine. The EDK2 package layout, the GOP double-buffered renderer, the font-table generators, the alpha-beta + VCF search, the QMP automation loop, and this very document were all produced in human-AI collaboration with that model. That is the hidden selling point of this repo: **an ordinary local machine plus an open-weights model is enough to ship a complete UEFI application.**

### License

[MIT](LICENSE). The prebuilt OVMF firmware under `firmware/` belongs to the EDK2 project (BSD-licensed); `tools/font8x8_basic.h` is a public-domain 8×8 font table.
