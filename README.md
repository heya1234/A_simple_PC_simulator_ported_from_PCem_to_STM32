# PCem-M4：从 PCem 移植到 STM32 的简易 PC 模拟器

**简体中文 | [English](README.en.md)**

在野火挑战者 V1 开发板（STM32F429IGT6，Cortex-M4F，180MHz）上，用**裸机**方式运行
[PCem](https://pcem-emulator.co.uk/) V17 的 x86 解释器与 PC 设备模型，**只模拟一种机型**——
AMI 386DX + OPTi 495 SX 主板 / Intel i386DX/16 / CGA / 1MB 内存 / 无 FPU / 无声音 / 无 IDE 硬盘。

**当前状态：BIOS 完整 POST、AMI SETUP 可交互；MS-DOS 6.22 从固化在 SPI Flash 的 1.44MB
软盘镜像自动引导到 `A:\>`，复位即可运行，全程无需按键。**

> 仓库：
> <https://gitcode.com/2401_87097737/A_simple_PC_simulator_ported_from_PCem_to_STM32>
> <https://github.com/heya1234/A_simple_PC_simulator_ported_from_PCem_to_STM32>

---

## 功能一览

| 子系统 | 实现 |
|---|---|
| CPU | PCem V17 解释器 `exec386()`（实模式/保护模式/分页/异常），i386DX/16，无 FPU |
| 主板 | AMI 386DX + OPTi 82C495 SX 芯片组（`opt495sx.ami` BIOS） |
| 内存 | 1MB 模拟 RAM（SDRAM）+ 64KB BIOS ROM 映射 + CGA 显存 |
| 显示 | CGA 文本 80×25 → ANSI 终端（串口 115200）；CGA 图形模式不渲染 |
| 键盘 | 串口按键 → AT 扫描码 → 8042 → IRQ1（PuTTY 可用；支持 xterm/VT100/Linux 序列） |
| 软盘 | PCem `fdc.c`（8272A）+ `fdd.c` + `disc_sector.c`；A: 1.44MB 镜像固化在 SPI Flash |
| 其余设备 | PIC(8259×2)、PIT(8254)、DMA(8237×2)、RTC/CMOS(146818)；IDE/LPT/串口/手柄/喇叭桩化 |

### 实测：MS-DOS 6.22 自动启动

```
=== PCem-M4 ===
SYSCLK : 180000000 Hz
SDRAM  : init=0 test=0
SPI NOR: JEDEC id ef4018 (W25Q128 16MB)
SPI image: loaded 1474560 bytes into SDRAM
IMAGE  : using SPI flash image (no upload wait)
PCem-M4: floppy image 1474560 bytes attached (A:)
PCem   : running

AMIBIOS (C)1992 American Megatrends Inc.,
OPTI-495SX (471WB) BIOS VER 1.0
000064 KB OK ... 000640 KB OK
WAIT......
AMIBIOS System Configuration
  Main Processor     : 80386DX      Base Memory Size : 640 KB
  Numeric Processor  : None         Ext. Memory Size : 0 KB
  Floppy Drive A:    : 1.44 MB, 3?" Display Type     : Color 80x25
64KB CACHE MEMORY
Starting MS-DOS...
MS-DOS 6.22 Chinese Version ? Chinese System Kernel
Chinese System Kernel is installed successfully!
A:\>
```

速度：约 4 万条 x86 指令/秒（180MHz M4 解释执行 + SDRAM 访存）；完整 POST + DOS 启动约 8 分钟。
BIOS POST 期间按 `Del` 可进 AMI SETUP（方向键/回车/ESC/F10 可用）。

## 硬件平台

野火 F429 挑战者 V1 开发板（核心板即可，无底板、无屏幕）：

| 资源 | 说明 |
|---|---|
| MCU | STM32F429IGT6，Cortex-M4F，1MB Flash / 192KB SRAM / 64KB CCM |
| SDRAM | IS42S16400J-7TLI，8MB，FMC bank2 @ `0xD0000000` |
| SPI NOR | W25Q128FVSG，16MB（SPI5，PF6-9）——存放固化软盘镜像 |
| 串口 | USART1 PA9/PA10 → CH340 → PC `COM6`，115200 8N1（唯一人机界面） |
| 调试 | fireDAP（CMSIS-DAP），pyOCD 烧写 |
| 工具链 | arm-none-eabi-gcc（Arm GNU Toolchain 14.3） |

### 内存布局

**SDRAM 8MB**：

| 地址 | 大小 | 用途 |
|---|---|---|
| `0xD0000000` | 512KB | PCem 大对象（opcode 表、808x 查询表，链接段） |
| `0xD0100000` | 1MB | 模拟 RAM |
| `0xD0200000` | 64KB | `page_t` 数组 |
| `0xD0300000` | 64KB | 预留 |
| `0xD0400000` | 1.5MB | 帧缓冲 800×480×4 |
| `0xD0580000` | 512KB | newlib 堆 |
| `0xD0600000` | 1.44MB | 软盘镜像（上电从 SPI Flash 载入，CRC 校验） |

**MCU Flash 1MB**：代码约 690KB + 64KB BIOS ROM（`.rom_image` 段），实测占用约 772KB。
**SRAM 192KB**：`.data`/`.bss` 约 110KB + 主栈约 95KB。
**SPI Flash 16MB**：`0x000000` 一个 4KB 扇区存 16 字节头（magic/长度/CRC32），
`0x001000` 起存 1.44MB 镜像（360 个 4KB 扇区）。

## 架构

```
┌──────────────────────────────────────────────────────────────┐
│ src/main.c   启动 → SDRAM 段搬运 → SPI 镜像载入 → 主循环      │
├──────────────────────────────────────────────────────────────┤
│ src/emu/     PCem 适配层                                      │
│   pcem_mem.c        1MB 内存映射/TLB/分页（mem.c 精简重写）    │
│   pcem_io.c         IO 端口区间表                              │
│   pcem_model.c      机型表 + at_opti495_init 初始化链          │
│   pcem_nvr.c        CMOS/RTC（端口 0x70/0x71）                 │
│   pcem_nvr_default.c  CMOS 默认值（配置数据）                  │
│   pcem_disc.c       软盘镜像层（镜像在 SDRAM，零拷贝注册磁道） │
│   pcem_imgstore.c   SPI Flash 镜像存储（头+数据+CRC）          │
│   pcem_video.c      BITMAP/调色板/CGA 接口                    │
│   pcem_keyboard.c   串口按键 → AT 扫描码（含 #k 调试回显）      │
│   pcem_platform.c   日志/配置/路径/线程/喇叭/系统调用桩        │
│   pcem_stubs.c      无盘设备桩 + dynarec 空表                  │
│   pcem_386*.c       386.c / 386_dynarec.c 副本（TLB 边界检查） │
├──────────────────────────────────────────────────────────────┤
│ third_party/pcem/src  PCem V17 源码子集（GPL v2）              │
│   CPU 核心、设备（pic/pit/dma/rtc/fdc/fdd/vid_cga/opti495…）   │
├──────────────────────────────────────────────────────────────┤
│ src/          STM32F429 平台层                                │
│   startup/sys_clock/uart/fmc_sdram/spi_nor/cga_console/main   │
└──────────────────────────────────────────────────────────────┘
```

关键移植手段：
- 解释器 opcode 表来自 `386_dynarec.c` 展开的 `386_ops.h`（PCem 即使不用 dynarec 也需要该编译单元）；
  大表通过链接脚本放入 SDRAM。
- TLB 从 4MB×2 缩到 272 项（覆盖 1MB+ROM 虚拟空间），`fetch_ea` 快路径加了地址范围检查。
- 内存映射表 0x40000 项 → 68 项；IO 端口表 65536 项 → 64 项区间表。
- 软盘镜像层零拷贝（当前磁道直接指向 SDRAM 镜像），SPI Flash 上电载入 + CRC 校验。

## 构建

### 1. 放置 ROM（不随仓库分发）

把下列文件放入 `rom/`（详见 [rom/README.md](rom/README.md)）：

| 文件 | 说明 |
|---|---|
| `opt495sx.ami`（64KB） | AMI 386DX + OPTi 495SX BIOS（PCem roms/ami386dx/opt495sx.ami） |
| `mda.rom`（8KB） | CGA 8×8 字模来源（PCem roms/mda.rom） |

`mda.rom` 会在构建时由 `tools/make_font.py` 提取成 `src/emu/pcem_font_data.c`（不进仓库）。

### 2. 编译 / 烧写

```powershell
# 编译（需要 arm-none-eabi-gcc 在 PATH 或指定 -GccHome）
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1

# 编译 + pyOCD 烧写
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Flash

# 复位运行
python -m pyocd reset -u <UID> -t stm32f429xi
```

默认工具链路径 `G:\pj\.tools\arm-gnu-toolchain-...`，可用 `-GccHome` 覆盖；
烧写默认探针 UID 可用 `-ProbeUid` 覆盖。

### 3. 串口终端

- COM6、115200、8N1、**无流控**
- PuTTY：`Connection → Serial → Flow control = None`；
  `Terminal → Keyboard → Local line editing = Force off`、`Local echo = Force off`
- **键盘自检**：串口输入 `#k` 开关键盘回显（默认关闭）。开启后按键会打印
  `[k] rx xx`（收到字节）与 `[k] tap xx`（扫描码），可确认终端按键编码。
- 备用输入：`python tools/send_key.py f1|del|enter|"text \"dir\""`

### 4. 首次固化软盘镜像（SPI Flash 为空时才需要）

```powershell
# 复位后 15 秒内运行（脚本发送 'I' + 长度 + 数据 + CRC32）
python tools/send_image.py <镜像路径> COM6
```

写入 SPI Flash 并回读校验，之后每次上电自动载入，约 3 分钟（含串口传输 1.44MB）。

> 若 SPI Flash 中已有有效镜像，启动不等待上传，直接引导。
> 要替换镜像需先擦除 SPI Flash 头部（例如用 pyOCD 写 0x000000 扇区）。

## 许可与 ROM 说明

- 本项目包含 **PCem V17 源码子集**（`third_party/pcem/`，GPL v2.0），
  以及由它派生的解释器副本（`src/emu/pcem_386*.c`、`src/emu/pcem_overrides/`）。
  本项目整体以 **GPL v2.0** 发布，见 [LICENSE](LICENSE)。
- 本项目是独立移植工作，不向 PCem 上游提交任何代码；PCem 上游的 "AI-free" 政策
  只约束其上游仓库，与本项目无关。
- **BIOS ROM（`opt495sx.ami`）、CGA 字模 ROM（`mda.rom`）、MS-DOS 启动盘镜像均不随仓库分发**，
  请自行合法获取。`src/emu/pcem_font_data.c` 由本地 ROM 生成，`.gitignore` 已排除。
- CMSIS 头文件来自 ARM/ST（`third_party/CMSIS`，保留其 `LICENSE.txt` / `License.md`）。

## 目录结构

```
pcem-m4/
├── build.ps1              构建/烧写脚本（GCC + pyOCD）
├── ld/stm32f429.ld        链接脚本（Flash 1MB / SRAM 192KB / SDRAM 段）
├── include/               board.h、uart.h、fmc_sdram.h、spi_nor.h、cga_console.h
├── src/                   平台层：startup/sys_clock/uart/fmc_sdram/spi_nor/cga_console/main
│   └── emu/               PCem 适配层（见架构）
├── third_party/pcem/src   PCem V17 源码子集（GPL v2）
├── third_party/CMSIS/     CMSIS 头文件（ARM/ST 许可）
├── rom/                   ROM 放置目录（内容不随仓库分发，见 rom/README.md）
├── docs/                  移植分析（依赖清单、设备清单、ARM 体积评估）
├── tools/                 make_font.py / make_overrides.py / make_386_overrides.py /
│                          send_image.py（镜像上传）/ send_key.py（按键）
└── build/                 构建产物（.gitignore 排除）
```

## 已知限制

- **速度**：约 4 万 x86 指令/秒，POST + DOS 启动约 8 分钟，无法实时运行 16MHz 386。
- **无 IDE/光驱**：与 `PC.cfg` 一致；DOS 里 `MSCD000` 驱动报 `No drives found` 属预期。
- **CGA 图形模式**不渲染（只支持 80×25 文本）。
- **CMOS 不持久**：SETUP 中修改的 CMOS 只存在 RAM，复位后恢复内嵌默认值。
- **镜像更新**：固化后启动不等待上传；要换镜像需先清 SPI Flash 头部。

## 开发环境与 AI

本项目的设计、编码、烧写与全部实测调试由 AI 智能体在上述硬件上从零完成：

| 项 | 说明 |
|---|---|
| AI 模型 | **DeepSeek V4.1 Flash 1017**（`deepseek-flash`） |
| AI 运行环境 | **DeepSeek Harness（DSH）** 智能体环境 |
| 对话记录 | [`chat/session.v4.jsonl.zstd`](chat/session.v4.jsonl.zstd)（完整的开发过程会话，3336 行 JSONL，zstd 压缩；已脱敏 Windows 用户名与调试器 UID；`zstd -d chat/session.v4.jsonl.zstd` 解压查看） |

实测工作链：arm-none-eabi-gcc 14.3、pyOCD 0.46 + fireDAP、STM32F429IGT6 挑战者 V1 核心板、
CH340 串口（COM6）、W25Q128 SPI Flash、MS-DOS 6.22 软盘镜像。

## 参考

- PCem：<https://pcem-emulator.co.uk/>（GPL v2）
- 目标机型配置：PCem `ami386dx`（AMI 386DX clone + OPTi 82C495 SX）
