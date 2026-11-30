# PCem V17 CPU 解释器 —— ARM Cortex-M4 交叉编译体积评估

- 日期：2026-11-30
- 实验目录：`G:\PJ2\pcem-m4\experiments\arm-probe\`
- 主机原型目录：`G:\PJ2\pcem-m4\experiments\host-proto\`
- 目标：STM32F429（Cortex-M4F，180 MHz，1 MB Flash，192 KB SRAM，8 MB SDRAM），MI 386DX + OPTi 495SX + CGA，1 MB 内存，无 FPU/声音/磁盘，使用 PCem V17 的 exec386 解释器（不用 dynarec）
- 约束：不改 `G:\PJ2\PCemV17Win\src` 原始源码，不改 `G:\PJ2\pcem-m4` 已有文件；所有产物只落在 `experiments\` 与本文件

---

## 0. 结论摘要

1. PCem V17 的 9 个 CPU 核心 `*.c`（`386.c`、`386_common.c`、`x86seg.c`、`cpu.c`、`808x.c`、`x87.c`、`x87_timings.c`、`386_dynarec.c`、`386_dynarec_ops.c`）用 `arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O2` **全部可以单独编译通过，零改动、零桩头**（newlib 自带头文件即可）。
2. 纯解释器的 opcode 函数 + 表生成单元（`probe_ops_table.c`，等价于 `386_dynarec.c` 中 `#include "386_ops.h"` 那一段）：**`.text` = 365,124 B（356.5 KB），表 `.data` = 79,360 B（77.5 KB）**。
3. 未裁剪的"解释器核心"（386.c + 386_common.c + x86seg.c + cpu.c + x87.c + x87_timings.c + 808x.c + op 表单元）：**`.text` ≈ 475.3 KB，Flash 静态占用 ≈ 581.9 KB，`.bss` ≈ 128.2 KB**（其中 808x.c 的 `znptable16[65536]` 占 128 KB）。
4. 纯解释器裁剪链接实测（去掉 dynarec 表引用、286/Pentium/WinChip 表、FPU 表，`--gc-sections`）：**`.text` = 314.3 KB，`.rodata` = 6.3 KB，`.data` = 20.1 KB → Flash ≈ 340.6 KB**；补回 `cpu.c`（12.2 KB）与 808x 共享全局（≈1.5 KB）后 **≈ 354 KB Flash**。
5. `x86_flags.h` **不需要为 ARM 修改**：V17 版本是纯 C 实现（`switch (cpu_state.flags_op)`），没有任何内联汇编或 x86 专用宏。真正含 x86 内联汇编的是 `x87_ops.h`，它的 `asm` 块被 `#if defined i386 || __i386__ || WIN32 || _WIN32 || __amd64__` 包住，Cortex-M4 裸机构建不满足条件，自动走纯 C 分支（已实测编译通过）。
6. `codegen.c` / codegen backend **不必链接**：`386.c` 只 include `codegen.h`（纯声明），函数体内 0 处 codegen 调用；`386_dynarec.c` 才有 15 处。纯解释器路线只需给 `codegen_set_rounding_mode()` 一个空桩（x87 op 里调它），或裁剪 FPU 表后连这个都不需要。
7. `ibm.h` / `x86.h` 里大量旧式 tentative definition（`uint8_t *ram;`、`cpu_state`、`pic`、`pit`…）。GCC 10+ 默认 `-fno-common`，两个 TU 一链接就报 **37 个 multiple definition**；必须 `-fcommon`（或在移植副本里把这些改成 `extern` + 单一定义）。
8. 未裁剪核心把 `cpu.c` 一起链接时需要外部提供 **109 个符号**（39 个 dynarec 表、13 个 codegen/timing、21 个 mem/io、9 个 timer/pic/nmi、14 个 808x 共享全局等）；纯解释器裁剪后可降到约 70 个左右。
9. MSVC 2019 x64 主机原型**成功**：编译 `386.c`、`386_common.c`、`x86seg.c`、`x87.c`、`x87_timings.c`、`cpu.c`、`cpu_tables.c` + 桩，链接后打印 `hello from PCem V17 CPU core (MSVC x64)` 与 CPU 表第一项 `cpus_i386DX[0]: name="i386DX/16" id=4 speed=0`。障碍仅 2 处：`808x.c` 缺 `unistd.h`；`386_dynarec.c` 因 `x87_ops.h` 的 GNU `asm` 语法在 MSVC 下失败（`_WIN32` 被定义）。

---

## 1. 环境与工具链

| 项目 | 值 |
|---|---|
| PCem 源码 | `G:\PJ2\PCemV17Win\src`（扁平目录，662 个文件） |
| ARM 工具链 | `G:\pj\.tools\arm-gnu-toolchain-14.3.rel1-mingw-w64-i686-arm-none-eabi`（gcc 14.3.1，newlib） |
| 编译参数 | `-mcpu=cortex-m4 -mthumb -O2 -ffunction-sections -fdata-sections -fcommon -std=gnu11 -c` |
| 链接参数 | `-nostartfiles -Wl,--gc-sections -Wl,-e,main --specs=nosys.specs -lm` |
| MSVC | VS2019 BuildTools 14.29.30133，`vcvars64.bat`，`cl /c /W0` |
| 体积工具 | `arm-none-eabi-size -A`、`arm-none-eabi-nm -S` |

---

## 2. 文件闭包（递归 `#include "..."`）

从 9 个根 `.c` 出发递归解析，共得到 **82 个文件**（全部在 PCem 源码目录内，无缺失），已复制到 `experiments\arm-probe\src\`（注意：这是**副本**，原目录未动）：

根文件（9 个）：
```
386.c 386_common.c x86seg.c cpu.c 808x.c x87.c x87_timings.c 386_dynarec.c 386_dynarec_ops.c
```

头文件闭包：
```
386_ops.h 386_common.h 8087.h codegen.h codegen_backend.h codegen_backend_{arm,arm64,x86,x86-64}(_defs).h
config.h cpu.h fdc.h i440bx.h ibm.h io.h keyboard.h mem.h model.h nmi.h paths.h pci.h pic.h
timer.h x86.h x86_flags.h x86_ops.h x87.h x87_ops.h x87_ops_arith.h x87_ops_loadstore.h x87_ops_misc.h
x87_timings.h 以及全部 x86_ops_*.h（36 个）
```

复现脚本：`experiments\arm-probe\tools\measure.ps1`（汇总各 `.o` 段大小到 `results\sizes.csv`）。

---

## 3. 逐文件编译结果与体积

编译命令（每个文件独立）：

```powershell
arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O2 -ffunction-sections -fdata-sections `
  -fcommon -std=gnu11 -c -I src -Isrc -o build\probe_<name>.o src\<name>.c
```

结果：**9/9 全部编译成功**，无一个需要额外桩头才能编译。

| 文件 | .o 大小 | .text | .rodata | .data | .bss | 编译 | 未定义符号 | 备注 |
|---|---:|---:|---:|---:|---:|:--:|---:|---|
| `386.c` | 8.3 KB | 3,724 | 226 | 0 | 0 | OK | 36 | exec386 主循环，很紧凑 |
| `386_common.c` | 9.8 KB | 3,524 | 87 | 4 | 10 | OK | 14 | 公共状态/中断入口 |
| `x86seg.c` | 55.3 KB | 30,860 | 4,674 | 4 | 12 | OK | 62 | 段加载/任务切换/异常，最大头之一 |
| `cpu.c` | 31.3 KB | 12,132 | 91 | 8 | 63 | OK | 110 | cpu_set 引用全部 dynarec 表 |
| `808x.c` | 204.6 KB | 70,528 | 1,417 | 20,996 | **131,170** | OK | 87 | 8086 解释器；386 机型只需其共享全局 |
| `x87.c` | 4.0 KB | 788 | 392 | 0 | 0 | OK | 2 | 仅 tag/调试辅助 |
| `x87_timings.c` | 3.2 KB | 0 | 1,152 | 0 | 0 | OK | 0 | 4 张 288 B 时序表 |
| `386_dynarec.c` | 997 KB | 415,332 | 805 | 79,360 | 24 | OK | 201 | **含 op 实现 + dynarec 主逻辑**；纯解释器用不上 dynarec 部分 |
| `386_dynarec_ops.c` | 761.6 KB | 232,464 | 763 | 79,360 | 0 | OK | 157 | dynarec 表生成，解释器路线不需要 |
| **`probe_ops_table.c`**（实验文件，等效 `386_dynarec.c` 的 `#include "386_ops.h"` 段） | 927.6 KB | **365,124** | 763 | 79,360 | 0 | OK | 167 | **纯解释器 op 函数 + 4 张 1024 项主表 + FPU 表** |

> 说明：`386_dynarec.c` 的 `.text` 415 KB ≈ 365 KB（op 实现）+ 约 50 KB（dynarec/recompiler 主逻辑）；`386_dynarec_ops.c` 是同一批 op 的"IR 生成版"，与解释器无关。

### 3.1 op 函数分类（`probe_ops_table.o`，`nm -S` 符号统计，1,286 个函数共 365,296 B；与 `.text` 段 365,124 B 的差异来自符号对齐/局部辅助符号）

| 类别 | 字节 | 占比 |
|---|---:|---:|
| 整数/系统指令（386 主表 + 0F 表主体） | 259,164 | 71.0% |
| FPU 指令（D8–DF 表 + FSAVE/FSTENV 等） | 66,988 | 18.3% |
| MMX 指令 | 29,524 | 8.1% |
| 其他/辅助 | 9,620 | 2.6% |

> 386DX 无 FPU 时 D8–DF 表可全部指向 `ops_nofpu_*`，FPU op 函数可被链接器 GC 掉（约 65 KB 潜在节省）；MMX 同理。

---

## 4. 无法单独编译的文件 / 需要的桩

结论：**未裁剪的 PCem 源码在 ARM 上不存在"编译不过"的问题**；所有困难都发生在**链接期**。

| 现象 | 影响文件 | 原因 | 处理 |
|---|---|---|---|
| 链接 37 个 `multiple definition` | 所有 include `ibm.h`/`x86.h` 的 TU | 头文件里是旧式 tentative definition（`uint8_t *ram;`、`cpu_state`、`write/readlookup2`、`pic`、`pit`、`dma`、`cyrix` …） | 用 `-fcommon`；移植副本建议改 `extern` + 单一定义文件 |
| 未定义符号 109 个 | 全核心 | mem/io/timer/pic/nmi/model/pci/codegen/808x 共享全局在 core 之外 | 见 §8 桩清单；本实验 `stub\stub_impl.c` 已全部实现（空实现/零存储） |
| 需要 `unistd.h` | `808x.c` | 源码 `#include <unistd.h>` | newlib 有该头，ARM 编译 OK；MSVC 无，是主机原型障碍 |
| 需要 `math.h`/`fenv.h` | `x87.c`、`x87_ops.h` | 纯 C 浮点 | newlib 提供，链接需 `-lm` |
| 需要 `codegen.h`/`codegen_backend.h` | `386_dynarec.c` | 平台后端选择头 | 编译可过（纯声明）；解释器路线不链接 codegen 实现 |
| 编译期无桩 | —— | newlib 头文件足够 | 9/9 通过 |

`stub\stub_impl.c` 提供（全部空实现）：`pclog/fatal/dumpregs/put_backslash`、`setpitclock`、`picint/picinterrupt`、`io_sethandler/io_removehandler`、`inb/outb/inw/outw/inl/outl`、`readmem*/writemem*`、`getpccache/flushmmucache*/mmu_invalidate`、`softresetx86`、`codegen_set_rounding_mode`、`smram_enable/smram_disable`、`models[]/model`、`AT`，以及 808x 侧共享全局 `easeg/mod1add/mod1seg/znptable8/tempc/ins/insc/is8086/oldcpl/oldss/x86_was_reset/timing_*/CPUID/logs_path` 等；`PROBE_TRIMMED` 宏可省掉 39 个 dynarec 表和 9 个 codegen_timing 描述符。

---

## 5. CPU 解释器核心总大小估算

### 5.1 未裁剪（原样文件，纯解释器仍带 808x.c 与 cpu.c）

| 项 | 字节 | KB |
|---|---:|---:|
| `.text` | 486,680 | 475.3 |
| `.rodata` | 8,802 | 8.6 |
| `.data`（含 77.5 KB op 表 + 808x 20.5 KB 表） | 100,372 | 98.0 |
| **Flash 合计**（text+rodata+data） | **595,854** | **581.9** |
| `.bss`（`znptable16` 128 KB + 杂项） | 131,255 | 128.2 |

> 1 MB Flash 仍放得下（+64 KB BIOS ROM + 外设），但 **192 KB SRAM 放不下** `.data`+`.bss`（226 KB），必须把表放 Flash（`const` 化/链接脚本定位）并裁剪 `znptable16`。

### 5.2 纯解释器裁剪链接实测（推荐路线）

链接集合：`386.o + 386_common.o + x86seg.o + x87.o + x87_timings.o + probe_ops_table.o + 桩`，
`-Wl,--gc-sections` 丢弃 CPU 不用表项后：

| 段 | 字节 | KB | 说明 |
|---|---:|---:|---|
| `.text` | 321,792 | 314.3 | 386 用到的全部 op 函数 + exec386/段加载/公共代码 |
| `.rodata` | 6,420 | 6.3 | 含 x87 时序表、错误字符串等 |
| `.data` | 20,612 | 20.1 | op 主表 8 KB + REPE/REPNE 8 KB + nofpu 2 KB + 杂项 |
| `.bss` | 9,880 | 9.6 | 桩/全局，不含模拟 RAM（放 SDRAM） |
| **Flash 合计** | **348,824** | **340.6** | |
| **估算补 `cpu.c`** | +12,231 | +11.9 | cpu_set/CPUID/MSR，裁剪后 |
| **估算补 808x 共享全局** | +≈1,500 | +1.5 | 仅变量 + `makeznptable()`（448 B） |
| **解释器核心估算** | **≈362,500** | **≈354** | 不含 BIOS ROM、CGA、mem/io/timer/pic、调试串口 |

### 5.3 与 1 MB Flash 预算

| 组件 | 估算 |
|---|---|
| CPU 解释器核心（裁剪后） | ≈ 354 KB |
| BIOS ROM 镜像（opt495sx.ami，嵌入 Flash） | 64 KB |
| CGA + 视频输出（SPI/LTDC 或 UART） | 20–40 KB |
| mem / io / timer / PIC / RTC / 启动与日志 | 20–30 KB |
| newlib printf/字符串等 | 10–20 KB |
| **合计** | **≈ 470–510 KB**（1 MB Flash 余量充足） |

SRAM：裁剪版 `.data` 20.6 KB + `.bss` 9.6 KB + 栈/堆 ≈ 40 KB；1 MB 模拟内存、CGA 帧缓冲（16 KB）、op 表常量化后的大表均放 **8 MB SDRAM** 或 Flash 即可，192 KB SRAM 足够。

---

## 6. `x86_flags.h` 与内联汇编

### 6.1 `x86_flags.h`：不需要修改

- 全文 21,447 B，**只有 2 个 `#define`（宏），无任何 `#if`/`#ifdef`/`asm`/`__asm`**。
- 实现方式：`cpu_state.flags_op` 枚举 + 惰性标志计算（`ZF_SET()`/`CF_SET()` 等 `switch`，`setadd8/16/32`、`setsub*`、`setadc*`、`setsbc*` 等 setter 写 `flags_op1/op2/res/op`）。
- 结尾只有 `extern void cpu_386_flags_extract(); extern void cpu_386_flags_rebuild();`（V17 中这两个函数未实现/无调用，链接期不需要）。
- ARM GCC 实测编译无警告、无错误 → **无需改**。唯一注意点：`tempc`、`cpu_state`、`flags_rebuild_c()` 等都依赖调用方已包含 `386_common.h`/`x86.h`（原本的 include 顺序就是如此）。

### 6.2 真正需要平台分支的是 `x87_ops.h`

- 两处 GNU 内联汇编（`fldl/fcompp/fnstsw` 直接比较 double）被包在：
  ```c
  #if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || \
      defined WIN32 || defined _WIN32 || defined __amd64__
  ```
- Cortex-M4 裸机构建不定义以上任何宏（**注意：构建时不能误加 `-D__i386__`/`-DWIN32`**），因此走 `#else` 的纯 C 分支 → 编译通过。
- 实测：`probe_ops_table.c`（会实例化全部 FPU op，含这两段）在 `arm-none-eabi-gcc` 下编译成功。
- 结论：ARM 移植中 `x86_flags.h` 零改动；`x87_ops.h` 也零改动，只要保证平台宏干净。若将来用 `-D_WIN32` 之类模拟 Windows 头文件，会误入 asm 分支。

---

## 7. `386.c` / `386_dynarec.c` 的 include 关系与 codegen 必要性

```
386.c (285 行, 12 KB)
 ├─ include ibm.h x86.h x87.h mem.h cpu.h fdc.h pic.h timer.h nmi.h
 ├─ include 386_common.h        （inline 取指/取 EA 辅助）
 ├─ include codegen.h           （仅声明；386.c 内 0 处 codegen_* 调用）
 └─ include x86_ops.h           （OpFn 表声明，不含 op 函数实现）
     → 运行时通过 extern 指针表 x86_opcodes[...](fetchdat) 分派（386.c 第 189 行）
     → 表的实体由 386_dynarec.c 中 #include "386_ops.h" 生成
```

- `386_ops.h`（254 KB，1,224 行）没有 include 自身依赖，而是**被两个 TU 用不同 `OP_TABLE()` 宏各实例化一次**：
  - `386_dynarec.c`：`#define OP_TABLE(name) ops_##name` → 生成解释器表 `ops_386/ops_386_0f/ops_286/ops_REPE/ops_REPNE/...`，且同时包含 `exec_interpreter()`、dynarec 主逻辑和 15 处 `codegen_*` 调用（**解释器路线需裁掉 dynarec 部分**）。
  - `386_dynarec_ops.c`：`#define OP_TABLE(name) dynarec_ops_##name` → 生成 39 个 dynarec 表（解释器完全不用）。
- `386.c` 生成的 `.o` 只有 3,724 B —— 主循环与 `exec386()` 很小，真正的解释器体积全在 `386_ops.h` 实例化出来的 op 函数里。
- **`codegen.c` / `codegen_reg.c` / `codegen_ir.c` / backend 均不是解释器的链接依赖**：本实验的裁剪链接未包含任何 codegen 实现文件即成功。仅当保留 `386_dynarec.c` 的 dynarec 半边时才需要。
- 另一个隐藏依赖：`386.c` / `x86_flags.h` 需要的共享全局 `easeg`、`mod1add[2][8]`、`mod1seg[8]`、`tempc`、`znptable8[256]`、`is8086` 等定义在 **`808x.c`**（`:329`、`:333`、`:428`、`:34`、`:41`），所以原样链接 386 路线必须带上 `808x.o`（或复制这几个变量 + `makeznptable()` 的精简版）。

---

## 8. 未裁剪核心缺失符号清单（109 个）

（链接集合 = 前面 7 个解释器 `.o` + `cpu.o`，以 `ld -r` 合并后 `nm -u` 统计；在 `experiments\arm-probe\build\core_combined.o`。）

| 类别 | 数量 | 符号 |
|---|---:|---|
| dynarec opcode 表 | 39 | `dynarec_ops_286/286_0f/386/386_0f/REPE/REPNE/3DNOW`、`dynarec_ops_winchip*_0f`、`dynarec_ops_pentium*_0f`、`dynarec_ops_c6x86*_0f`、`dynarec_ops_fpu_d8..df_(a16/a32)`、`dynarec_ops_fpu_686_*`、`dynarec_ops_nofpu_*` |
| codegen/timing | 13 | `codegen_flags_changed`、`codegen_flat_ds/ss`、`codegen_set_rounding_mode`、`codegen_timing_set`、`codegen_timing_{486,686,pentium,winchip,winchip2,cyrixiii,k6,p6}` |
| mem / IO | 21 | `readmemb/w/l/q`、`writememb/w/l/q`、`inb/inw/inl/outb/outw/outl`、`io_sethandler/io_removehandler`、`getpccache`、`flushmmucache`、`flushmmucache_cr3`、`mmu_invalidate`、`mmu_perm` |
| timer / PIC / NMI | 9 | `timer_process`、`timer_target`、`picint`、`picinterrupt`、`pic_intpending`、`setpitclock`、`nmi`、`nmi_auto_clear`、`nmi_mask` |
| model | 2 | `model`、`models[]` |
| 日志/路径 | 4 | `pclog`、`fatal`、`dumpregs`、`put_backslash` |
| 808x 共享全局 | 14 | `easeg`、`mod1add`、`mod1seg`、`znptable8`、`tempc`、`ins`、`insc`、`is8086`、`oldcpl`、`oldss`、`x86_was_reset`、`output`、`timetolive`、`AT` |
| 其他 | 7 | `cpu_CPUID`、`cpu_update_waitstates`、`CPUID`、`cpu_set_edx`、`smram_enable`、`smram_disable`、`softresetx86` |

裁剪为纯解释器后：39 个 dynarec 表、13 个 codegen/timing 中的大部分、808x 的 8086 专用表都可去掉；剩余必须由移植层提供的内存/IO/定时/PIC/日志/模型桩约 60–70 个。

---

## 9. 裁剪链接实验（`--gc-sections`）

- 输入：`386.o 386_common.o x86seg.o x87.o x87_timings.o probe_ops_table.o stub_impl.o trim_init.o`
- 链接：`arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -nostartfiles -Wl,--gc-sections -Wl,-e,main ... --specs=nosys.specs -lm`
- 结果 ELF：`experiments\arm-probe\build\trim_core.elf`、map `build\trim_core.map`
- 结果：`.text` 321,792 B / `.rodata` 6,420 B / `.data` 20,612 B / `.bss` 9,880 B
- 链接**成功**且不含 `cpu.c`、`codegen.c`、`386_dynarec.c`、`386_dynarec_ops.c`，说明：
  1. 纯解释器不需要 dynarec 与 codegen 任何实现；
  2. 裁剪掉非 386 的 opcode 表后，链接器可安全丢弃 286/Pentium/WinChip 表及其独占的 op 函数，节省约 44 KB `.text` + 59 KB 表；
  3. 剩余必须实现的桩就是 §8 中除 dynarec/codegen 之外的那批。

---

## 10. 主机原型（MSVC 2019 x64）——可行

### 10.1 结果

```
hello from PCem V17 CPU core (MSVC x64)
cpus_i386DX[0]: name="i386DX/16" id=4 speed=0
```

链接集合（全部未修改的 PCem 源码）：`386.obj 386_common.obj x86seg.obj x87.obj x87_timings.obj cpu_tables.obj`
+ 实验桩 `stub_proto.c` + `main_proto.c`，`link /OUT:pcem_core_proto.exe`。
产物：`experiments\host-proto\build\pcem_core_proto.exe`。

### 10.2 MSVC 逐文件编译结果

| 文件 | 结果 | 说明 |
|---|---|---|
| `386.c`、`386_common.c`、`x86seg.c`、`cpu.c`、`x87.c`、`x87_timings.c`、`cpu_tables.c` | ✅ 全部编译通过 | `/W0`，无错误 |
| `808x.c` | ❌ C1083 | `unistd.h` 不存在（MSVC 不提供） |
| `386_dynarec.c` | ❌ C2143 ×4 | `x87_ops.h(:219,:227,:253,:261)` 的 GNU `asm volatile(...)` / `asm(...)` 语法，MSVC 不支持；因为 MSVC 定义了 `_WIN32`，条件编译进入 asm 分支 |

### 10.3 障碍清单（主机原型）

1. `808x.c` 依赖 `<unistd.h>` → 需要改源码或提供替代头（MSVC 侧）。
2. `386_dynarec.c` / 任何实例化 `386_ops.h` 的 TU 会包含 `x87_ops.h` 的 GNU 内联汇编；MSVC 下需要 `/U_WIN32`（会波及其他 Windows 头）或改条件宏/改源码。
3. `cpu.c` 无条件引用 39 个 `dynarec_ops_*` 表和 9 个 `codegen_timing_*` 描述符 → 不链接 `386_dynarec_ops.c` 时链接失败；纯解释器主机原型应裁剪 `cpu.c` 的这些引用（或用空表桩）。
4. `ibm.h` 的 tentative definition 在 MSVC 下可作为 common symbol 合并（本原型链接无冲突）；但如果出现 `/Zc:` 严格模式或重复强定义需注意。
5. 其余 CPU 核心文件在 MSVC 下**无 wx / DirectX / 汇编阻塞**，`cpu_tables.c` 的 CPU 表可直接取用（`cpus_i386DX[0]` 即 "i386DX/16"）。

---

## 11. 复现步骤

```powershell
# 1) 体积统计（读 build\probe_*.o，输出 results\sizes.csv）
powershell -NoProfile -ExecutionPolicy Bypass -File `
  G:\PJ2\pcem-m4\experiments\arm-probe\tools\measure.ps1

# 2) 单文件编译（示例）
& 'G:\pj\.tools\arm-gnu-toolchain-14.3.rel1-mingw-w64-i686-arm-none-eabi\bin\arm-none-eabi-gcc.exe' `
  -mcpu=cortex-m4 -mthumb -O2 -ffunction-sections -fdata-sections -fcommon -std=gnu11 `
  -c -I src -Isrc -o build\probe_386.o src\386.c

# 3) 裁剪链接（解释器核心）
& '...\arm-none-eabi-gcc.exe' -mcpu=cortex-m4 -mthumb -O2 -nostartfiles `
  -Wl,--gc-sections -Wl,-e,main -Wl,-Map=build\trim_core.map -o build\trim_core.elf `
  build\probe_386.o build\probe_386_common.o build\probe_x86seg.o build\probe_x87.o `
  build\probe_x87_timings.o build\probe_ops_table.o build\stub_impl.o build\trim_init.o `
  --specs=nosys.specs -lm

# 4) MSVC 主机原型
#    在 vcvars64.bat 环境里：
#    cl /c /W0 /I G:\PJ2\PCemV17Win\src <各.c> ; link 各.obj -> pcem_core_proto.exe
```

实验文件：
- `arm-probe\src\` —— 82 个 PCem 源码副本（未修改）
- `arm-probe\stub\probe_ops_table.c` —— 解释器 op 表实例化单元
- `arm-probe\stub\stub_impl.c` —— 109 个外部符号的空桩（`-DPROBE_TRIMMED` 可裁剪）
- `arm-probe\stub\trim_init.c` —— 裁剪版 CPU 表初始化 + `main`
- `arm-probe\build\` —— 所有 `.o`、`trim_core.elf/map`、`link.log`
- `arm-probe\results\sizes.csv` —— 逐文件段大小
- `host-proto\` —— `main_proto.c`、`stub_proto.c`、`build\pcem_core_proto.exe`、`log\`

---

## 12. 限制与说明

- 体积为 `-O2` 下的静态链接估算，未做 `-Os`（`-Os` 通常可再降 10–20 %，但 op 函数多为表驱动跳转，收益需实测）。
- 未实现真实内存模型/定时器/PIC；`.bss` 与链接体积不含 1 MB 模拟 RAM（计划放 SDRAM）与 CGA 帧缓冲。
- 表（`ops_*`）在 PCem 中是非 `const` 数组，若放 Flash（推荐）需改 `const` 或链接脚本把 `.data` 留在 Flash 后只读使用（C 层面只读访问是安全的）。
- 808x 的 `znptable16[65536]`（128 KB）只在 8086 机型使用，386 机型应在移植副本中裁掉。
- 本实验仅用于本地体积/可行性评估；PCem 源码为 GPL v2，副本与产物不对外发布。
