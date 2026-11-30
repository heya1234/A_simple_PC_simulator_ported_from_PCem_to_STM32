# PCem-M4: A Simple PC Emulator Ported from PCem to STM32

**English | [简体中文](README.md)**

Bare-metal port of [PCem](https://pcem-emulator.co.uk/) V17's x86 interpreter and PC device
models to the Wildfire Challenger V1 board (STM32F429IGT6, Cortex-M4F, 180 MHz), simulating
**exactly one machine**: AMI 386DX + OPTi 495 SX / Intel i386DX/16 / CGA / 1 MB RAM /
no FPU / no sound / no IDE disk.

**Status: full BIOS POST, interactive AMI SETUP; MS-DOS 6.22 boots automatically from a
1.44 MB floppy image stored in SPI Flash to `A:\>` after reset — no keypress required.**

> Repositories:
> <https://gitcode.com/2401_87097737/A_simple_PC_simulator_ported_from_PCem_to_STM32>
> <https://github.com/heya1234/A_simple_PC_simulator_ported_from_PCem_to_STM32>

---

## Features

| Subsystem | Implementation |
|---|---|
| CPU | PCem V17 interpreter `exec386()` (real mode / protected mode / paging / exceptions), i386DX/16, no FPU |
| Motherboard | AMI 386DX + OPTi 82C495 SX chipset (`opt495sx.ami` BIOS) |
| Memory | 1 MB emulated RAM (SDRAM) + 64 KB BIOS ROM mapping + CGA video RAM |
| Display | CGA text 80×25 → ANSI terminal over serial 115200; CGA graphics modes are not rendered |
| Keyboard | serial keys → AT scancodes → 8042 → IRQ1 (works with PuTTY; xterm / VT100 / Linux sequences supported) |
| Floppy | PCem `fdc.c` (8272A) + `fdd.c` + `disc_sector.c`; A: image (1.44 MB) stored in SPI Flash |
| Other devices | PIC (8259×2), PIT (8254), DMA (8237×2), RTC/CMOS (146818); IDE/LPT/serial/gameport/speaker stubbed |

### Actual boot: MS-DOS 6.22 auto-start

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
  Floppy Drive A:    : 1.44 MB, 3.5" Display Type   : Color 80x25
64KB CACHE MEMORY
Starting MS-DOS...
MS-DOS 6.22 Chinese Version ? Chinese System Kernel
Chinese System Kernel is installed successfully!
A:\>
```

Speed: roughly 40,000 x86 instructions per second (interpreted on a 180 MHz M4 with SDRAM
accesses); a full POST + DOS boot takes about 8 minutes. Press `Del` during POST to enter
AMI SETUP (arrow keys / Enter / ESC / F10 work).

## Hardware

Wildfire F429 Challenger V1 board (core board only; no baseboard, no display):

| Resource | Detail |
|---|---|
| MCU | STM32F429IGT6, Cortex-M4F, 1 MB Flash / 192 KB SRAM / 64 KB CCM |
| SDRAM | IS42S16400J-7TLI, 8 MB, FMC bank2 @ `0xD0000000` |
| SPI NOR | W25Q128FVSG, 16 MB (SPI5, PF6-9) — stores the persistent floppy image |
| Serial | USART1 PA9/PA10 → CH340 → PC `COM6`, 115200 8N1 (the only human interface) |
| Debug | fireDAP (CMSIS-DAP), flashing via pyOCD |
| Toolchain | arm-none-eabi-gcc (Arm GNU Toolchain 14.3) |

### Memory layout

**SDRAM 8 MB:**

| Address | Size | Purpose |
|---|---|---|
| `0xD0000000` | 512 KB | large PCem objects (opcode tables, 808x lookup tables, linker section) |
| `0xD0100000` | 1 MB | emulated RAM |
| `0xD0200000` | 64 KB | `page_t` array |
| `0xD0300000` | 64 KB | reserved |
| `0xD0400000` | 1.5 MB | frame buffer 800×480×4 |
| `0xD0580000` | 512 KB | newlib heap |
| `0xD0600000` | 1.44 MB | floppy image (loaded from SPI Flash at boot, CRC-checked) |

**MCU Flash 1 MB**: ~690 KB code + 64 KB BIOS ROM (`.rom_image` section); measured ~772 KB used.
**SRAM 192 KB**: `.data`/`.bss` ~110 KB + main stack ~95 KB.
**SPI Flash 16 MB**: one 4 KB sector at `0x000000` holds a 16-byte header (magic / length /
CRC32); the 1.44 MB image starts at `0x001000` (360 × 4 KB sectors).

## Architecture

```
┌──────────────────────────────────────────────────────────────┐
│ src/main.c   boot → SDRAM section init → SPI image load → loop│
├──────────────────────────────────────────────────────────────┤
│ src/emu/     PCem adaptation layer                            │
│   pcem_mem.c        1 MB memory mapping/TLB/paging (mem.c)    │
│   pcem_io.c         IO port range table                       │
│   pcem_model.c      model table + at_opti495_init chain       │
│   pcem_nvr.c        CMOS/RTC (ports 0x70/0x71)                │
│   pcem_nvr_default.c  CMOS defaults (configuration data)      │
│   pcem_disc.c       floppy image layer (zero-copy from SDRAM) │
│   pcem_imgstore.c   SPI Flash image store (header + data)     │
│   pcem_video.c      BITMAP/palette/CGA interface              │
│   pcem_keyboard.c   serial keys → AT scancodes (#k debug echo)│
│   pcem_platform.c   logging/config/paths/threads/stubs        │
│   pcem_stubs.c      diskless device stubs + dynarec tables    │
│   pcem_386*.c       386.c / 386_dynarec.c copies (TLB bounds) │
├──────────────────────────────────────────────────────────────┤
│ third_party/pcem/src  PCem V17 source subset (GPL v2)         │
│   CPU core and devices (pic/pit/dma/rtc/fdc/fdd/vid_cga/...)  │
├──────────────────────────────────────────────────────────────┤
│ src/          STM32F429 platform layer                        │
│   startup/sys_clock/uart/fmc_sdram/spi_nor/cga_console/main   │
└──────────────────────────────────────────────────────────────┘
```

Key porting techniques:
- Interpreter opcode tables come from `386_dynarec.c` (which expands `386_ops.h`; PCem needs
  this compilation unit even without dynarec); the large tables are placed in SDRAM by the linker script.
- The TLB is shrunk from 4 MB × 2 to 272 entries (covering the 1 MB + ROM virtual space);
  the `fetch_ea` fast path gained a range check.
- Memory mapping table 0x40000 entries → 68; IO port table 65536 entries → 64 ranges.
- Zero-copy floppy layer (the current track directly references the SDRAM image); SPI Flash
  image is loaded and CRC-checked at boot.

## Building

### 1. Provide ROM files (not distributed with this repository)

Put these files into `rom/` (see [rom/README.md](rom/README.md)):

| File | Detail |
|---|---|
| `opt495sx.ami` (64 KB) | AMI 386DX + OPTi 495SX BIOS (PCem roms/ami386dx/opt495sx.ami) |
| `mda.rom` (8 KB) | CGA 8×8 font source (PCem roms/mda.rom) |

At build time `tools/make_font.py` extracts the font into `src/emu/pcem_font_data.c`
(generated, not committed).

### 2. Compile / flash

```powershell
# build (arm-none-eabi-gcc on PATH, or pass -GccHome)
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1

# build + flash via pyOCD
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Flash

# reset and run
python -m pyocd reset -u <UID> -t stm32f429xi
```

The default toolchain path is `G:\pj\.tools\arm-gnu-toolchain-...`, override with `-GccHome`.
The default probe UID in `build.ps1` can be overridden with `-ProbeUid`.

### 3. Serial terminal

- COM6, 115200, 8N1, **no flow control**
- PuTTY: `Connection → Serial → Flow control = None`;
  `Terminal → Keyboard → Local line editing = Force off`, `Local echo = Force off`
- **Keyboard self-test**: type `#k` on the serial console to toggle keyboard echo (off by
  default). It prints `[k] rx xx` (received byte) and `[k] tap xx` (scancode) so you can check
  how your terminal encodes keys.
- Fallback input: `python tools/send_key.py f1|del|enter|"text \"dir\""`

### 4. First-time floppy image provisioning (only when SPI Flash is empty)

```powershell
# run within 15 s after reset ('I' + length + data + CRC32)
python tools/send_image.py <image> COM6
```

The image is written to SPI Flash and verified by read-back, then loaded automatically at
every power-up (~3 minutes including the 1.44 MB serial transfer).

> If SPI Flash already holds a valid image, boot does not wait for an upload.
> To replace the image, erase the SPI Flash header first (e.g. write the 0x000000 sector via pyOCD).

## License and ROM notice

- This project contains a **PCem V17 source subset** (`third_party/pcem/`, GPL v2.0) and
  derived interpreter copies (`src/emu/pcem_386*.c`, `src/emu/pcem_overrides/`).
  The project as a whole is released under **GPL v2.0**, see [LICENSE](LICENSE).
- This is an independent port; no code is submitted to the PCem upstream. PCem upstream's
  "AI-free" policy applies only to its own repository, not to this project.
- **The BIOS ROM (`opt495sx.ami`), the CGA font ROM (`mda.rom`) and the MS-DOS boot image are
  not distributed with this repository** — obtain them legally yourself.
  `src/emu/pcem_font_data.c` is generated locally and excluded by `.gitignore`.
- CMSIS headers come from ARM/ST (`third_party/CMSIS`, its license files are kept).

## Directory layout

```
pcem-m4/
├── build.ps1              build / flash script (GCC + pyOCD)
├── ld/stm32f429.ld        linker script (Flash 1 MB / SRAM 192 KB / SDRAM sections)
├── include/               board.h, uart.h, fmc_sdram.h, spi_nor.h, cga_console.h
├── src/                   platform layer: startup/sys_clock/uart/fmc_sdram/spi_nor/cga_console/main
│   └── emu/               PCem adaptation layer (see Architecture)
├── third_party/pcem/src   PCem V17 source subset (GPL v2)
├── third_party/CMSIS/     CMSIS headers (ARM/ST license)
├── rom/                   ROM drop-in directory (contents not distributed, see rom/README.md)
├── docs/                  porting analyses (dependencies, devices, code-size estimate)
├── tools/                 make_font.py / make_overrides.py / make_386_overrides.py /
│                          send_image.py (image upload) / send_key.py (keystrokes)
└── build/                 build artifacts (.gitignore)
```

## Known limitations

- **Speed**: ~40k x86 instructions/s; POST + DOS boot ~8 minutes; not real-time for a 16 MHz 386.
- **No IDE/CD-ROM**: consistent with `PC.cfg`; the DOS `MSCD000` driver reporting
  `No drives found` is expected.
- **CGA graphics modes** are not rendered (80×25 text only).
- **CMOS is volatile**: SETUP changes live in RAM only and revert to the built-in defaults on reset.
- **Image updates**: after provisioning, boot no longer waits for upload; replacing the image
  requires clearing the SPI Flash header.

## Development environment & AI

Design, coding, flashing and all on-hardware debugging of this project were done from scratch
by an AI agent:

| Item | Detail |
|---|---|
| AI model | **DeepSeek V4.1 Flash 1017** (`deepseek-flash`) |
| AI runtime | **DeepSeek Harness (DSH)** agent environment |
| Conversation log | [`chat/session.v4.jsonl.zstd`](chat/session.v4.jsonl.zstd) (full development session, 3336 JSONL lines, zstd; Windows username and debugger UID redacted; decompress with `zstd -d chat/session.v4.jsonl.zstd`) |

Toolchain used on real hardware: arm-none-eabi-gcc 14.3, pyOCD 0.46 + fireDAP,
STM32F429IGT6 Challenger V1 core board, CH340 serial (COM6), W25Q128 SPI Flash,
MS-DOS 6.22 floppy image.

## References

- PCem: <https://pcem-emulator.co.uk/> (GPL v2)
- Target machine: PCem `ami386dx` (AMI 386DX clone + OPTi 82C495 SX)
