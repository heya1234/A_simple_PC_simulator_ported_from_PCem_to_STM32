# PCem V17 → STM32F429 裸机最小子集：源码依赖分析

- 分析对象：`G:\PJ2\PCemV17Win\src`（PCem V17 for Windows，扁平目录）
- 目标配置：model = `ami386dx`（AMI 386DX + OPTi 82C495），CPU = Intel i386DX/16，
  显卡 CGA，内存 1024KB，`fpu=none`，`cpu_use_dynarec=0`（只用解释器 `exec386`），
  无声卡、无 IDE、无软盘、无光盘
- 所有行号均指本文所读源码文件的实际行号（`read` 工具行号 / `Select-String` 行号），
  引用格式 `src/文件名:行号`
- 本文只做只读分析，未修改任何 PCem 源文件

---

## 0. 关键结论（先看这一节）

1. **解释器的 opcode 表不在 `386.c` 里。** `386.c` 只包含 `exec386()` 主循环、
   `fetch_ea_16/32_long()` 与宏定义（`src/386.c:148`）。`ops_386[1024]`、
   `ops_386_0f[1024]`、`ops_nofpu_a16/a32`、`ops_REPE/REPNE` 等**解释器表**
   全部由 `386_dynarec.c` 编译产生：该文件 `src/386_dynarec.c:231` 定义
   `#define OP_TABLE(name) ops_ ## name`，`src/386_dynarec.c:235`
   `#include "386_ops.h"`。**因此禁用 dynarec 也不能删掉 `386_dynarec.c`**，
   除非把 `386_ops.h` 的 include 抽成独立编译单元。

2. **`386_dynarec_ops.c` 编译出 `dynarec_ops_*` 表**（`src/386_dynarec_ops.c:53`
   `#define OP_TABLE(name) dynarec_ops_ ## name`，`:58` include）。`exec386` 不直接
   使用它，但 `cpu.c:246` 的 `x86_setopcodes(ops_386, ops_386_0f,
   dynarec_ops_386, dynarec_ops_386_0f)` 需要这些符号存在。可直接提供空表或
   改调用点（本文只给事实，方案见 §2.6）。

3. **`808x.c` 在 386 机型上不可删。** 它提供 386 路径实际调用的
   `resetx86()`（`src/808x.c:600`）、`softresetx86()`（`:648`）、
   `dumpregs()`（`:479`）、`refreshread()`（`:74`）、`makemod1table()`（`:338`）、
   `makeznptable()`（`:431`），以及被 386 路径直接引用的全局：
   `x86_was_reset`（`:599`）、`nmi`（`:29`）、`nmi_auto_clear`（`:30`）、
   `oldcpl`（`:32`）、`output`（`:37`）、`timetolive`（`:38`）、`ins`（`:39`）、
   `tempc`（`:34`，被 `x86_flags.h` 的 ADC/SBC 使用）、`easeg`（`:329`）。
   其中 `exec386` 在双/三重大故障路径上直接调用 `softresetx86()`
   （`src/386.c:211`），`x86seg.c` 的段加载读写 `oldcpl`。

4. **解释器对 codegen 模块只有 10 个符号的依赖**（含 2 个 int、1 个 uint32_t、
   1 个结构体），全部可用空桩替代：
   `codegen_flush()`（`src/mem.c:132`）、`codegen_in_recompile`（`src/mem.c:939/963/1002`）、
   `recomp_page`（`src/mem.c:417`，定义在 `src/codegen_block.c:31`）、
   `codegen_reset()`（`src/808x.c:643`）、`codegen_flat_ds/codegen_flat_ss`
   （`src/x86seg.c:460/462/472/474`）、`codegen_set_rounding_mode()`
   （`src/x87_ops_misc.h:65/120/129/310/716/724/761/775` 共 9 处）、
   `cpu_block_end`（`src/386_dynarec.c:19/25`、`src/386_common.c:86/133/162`）、
   `codegen_timing_set()/codegen_timing_486`（`src/cpu.c:292`）。
   详见 §2.4。

5. **`fpu=none` 并不省掉 x87 代码。** `386_ops.h:1461` 无条件
   `#include "x87_ops.h"`，后者 `:306-308` 再 include `x87_ops_arith.h /
   x87_ops_misc.h / x87_ops_loadstore.h`，整份 x87 解释器都会被编译。
   `fpu=none` 只改变运行期绑定：`cpu.c:315-330` 把 `x86_opcodes_d8_a16..df_a32`
   全部指向 `ops_nofpu_a16/a32`（定义 `src/x87_ops.h:310-335`）。
   在 `cr0 & 0xc == 0`（无 FPU、TS/EM 均清）时 `op_nofpu_*` 只做
   `fetch_ea_16/32(fetchdat)` 后返回 0，相当于把 x87 指令当 **NOP（但仍消耗 EA 字节）**；
   `cr0 & 0xc != 0` 时触发 `x86_int(7)`（Device Not Available）。

6. **内存查找表在 32 位 ARM 上是 12MB，超过 8MB SDRAM。**
   `src/mem.c:1421-1423`：`readlookup2` 与 `writelookup2` 各
   `1024*1024*sizeof(uintptr_t)`，`page_lookup` 为 `(1<<20)*sizeof(page_t*)`。
   32 位目标上 `sizeof(uintptr_t)=4`，即 4MB + 4MB + 4MB = 12MB。
   必须替换为小表或直接函数调用（§4.7）。

7. **1MB 内存时 A0000-FFFFF 仍会注册为 internal RAM mapping**
   （`src/mem.c:1487-1488`，`mem_size > 768` 分支），但
   `mem_alloc()` 已先把该区间状态设为 `MEM_READ_EXTERNAL|MEM_WRITE_EXTERNAL`
   （`src/mem.c:1471`），因此 internal 的 `ram_mid_mapping` 不会占据
   `read_mapping[]/write_mapping[]`，CGA（external）与 BIOS（external|ROM）可正常覆盖。

8. **ROM 只需 64KB，且 `biosmask = 0xFFFF`。** `src/mem_bios.c:67` 设
   `biosmask = 0xffff`；`AMI386DX_OPTI495` 分支（`src/mem_bios.c:328-333`）只
   `romfread(rom, 65536, 1, f)` 读 64KB。`mem_add_bios()`（`src/mem.c:1345-1369`）
   里 8 个 16KB 段的 `exec` 参数写作 `rom + (0x30000 & biosmask)` 等，
   `0x30000 & 0xFFFF = 0`，即 **F0000 段取指指针 = `rom+0`**，F4000→`rom+0x4000`，…，
   F C000→`rom+0xC000`，正好 64KB 顺序映射。

9. **初始化链**：`model_init()`（`src/model.c:870`）→ 查表得
   `at_opti495_init`（`src/model.c:656`）→ `at_init()`（`src/model.c:482`）→
   `common_init()`（`src/model.c:327`）。该链**不调用** `nmi_init()`
   （AT 的 NMI 掩码由 RTC 端口 0x70 bit7 控制：`src/nvr.c:242`），也不调用
   `pic_init_elcrx()`。

10. **宿主依赖集中在三类**：日志（`pclog/fatal`，`src/pc.c:90/112`）、
    文件加载（`romfopen`/`loadbios`/`loadnvr`/NVR 保存/`dumpregs` 的 dump）、
    以及显示与输入平台层（`video.c`、`keyboard_poll_host` 等在 `wx-*.c`）。
    CPU+内存+IO+定时器路径本身**没有** SDL/wx/线程依赖；
    `timer.c` 是纯软件的 CPU 周期定时器（`src/timer.c` 全文无宿主调用）。

11. **构建坑**：`x86.h:62-124` 直接定义 `cpu_state`，`ibm.h:23-32` 直接定义
    `ram/rammask/readlookup*`，`x87.h:6-7` 直接定义 `x87_pc_off` 等，
    多个编译单元重复定义，依赖 GCC 的 `-fcommon`（老版本默认）合并。
    arm-none-eabi-gcc 14 默认 `-fno-common`，会链接报 multiple definition
    （详见附录 B）。

---

## 1. 最小文件集清单

> 说明：
> - 「必须」= 跑通「解释器 + 1MB 内存 + 端口 IO + 386 段/保护模式 + 异常/中断」所必需，
>   去掉后编译失败或运行期必然异常。
> - 「可桩」= 头文件/接口被引用，但可用几行桩函数替代原实现。
> - 「可裁」= 本配置下逻辑不可达，可整文件排除。
> - 所有路径相对 `G:\PJ2\PCemV17Win\src`。

### 1.1 CPU 解释器核心（A 组）

| 文件 | 必须性 | 作用 | 可裁剪部分 |
|---|---|---|---|
| `386.c` | 必须 | `exec386()` 主循环（`:148-306`）、`fetch_ea_16/32_long()`（`:20-128`）、`getbytef/getwordf` 等宏（`:135-138`） | `:184-187` 的 `output==3` 巨型 `pclog`（含 `pic/pic2/ram` 引用，建议整段删除）；`:17-18` 已把 `CPU_BLOCK_END()` 置空，保留即可 |
| `386_common.c` | 必须 | 段寄存器/CR/DR/`use32`/`stack32`/`trap`/`rmdat`/`eal_r`/`eal_w`/`nmi_enable`/`cpl_override`/`cpu_cur_status`/`pccache` 定义（`:7-34`）；`x86_int`（`:36`）、`x86_int_sw`（`:89`）、`x86_int_sw_rm`（`:136`）、`x86illegal`（`:167`）、`checkio`（`:179`）、`divl/idivl`（`:203/223`） | 无（全部会被链接/调用）。`flags_extract/rebuild` 包装（`:245-252`）为 cpu.c 需要的符号 |
| `386_common.h` | 必须 | `readmemb/w/l/q`、`writememb/w/l/q` 宏（`:4-12`）→ 映射到 `readlookup2/writelookup2`；`check_io_perm`（`:16-28`）；`SEG_CHECK_*`、`CHECK_READ/WRITE`（`:30-69`）；`NOTRM`（`:72-76`）；`fastreadb/w/l`（`:81-135`）；`get_ram_ptr`（`:137`）；`getbyte/getword/getlong/getquad`（`:148-170`）；`geteab/w/l/q`、`seteab/w/l`（`:174-233`） | 无（模板化被全部 opcode 使用） |
| `386_dynarec.c` | **必须**（见 §0.1） | ① 定义解释器表 `ops_386/ops_386_0f/ops_286*/ops_fpu*/ops_nofpu*/ops_REPE/REPNE/3DNOW`（`:231-235` include `386_ops.h`）；② `cpu_block_end`（`:25`）、`inrecomp`、`cpu_recomp_*` 计数；③ `exec_interpreter()`（`:244`）、`exec_recompiler()`（`:304`）、`exec386_dynarec()`（`:570`） | `exec_recompiler()`（`:304-566`）与 `exec386_dynarec()`（`:570-653`）本配置永不调用，可 `#if 0` 裁掉（但 `:19` 的 `CPU_BLOCK_END()`、`:21-25` 的全局与 `:231-235` 的 include 必须保留）。`codegen_backend.h`（`:10`）只在 recompiler 路径用，裁掉后也可去 include |
| `386_dynarec_ops.c` | 可桩（建议保留原样，仅 58 行） | 用 `OP_TABLE=dynarec_ops_` 再编译一遍 `386_ops.h`（`:53/58`），生成 `dynarec_ops_*` 全表 | 若不链接 codegen，可改 `cpu.c:246` 改传 `ops_386/ops_386_0f`（或 NULL）并排除本文件；但 `x86_ops.h:8-76` 的 extern 声明要求符号存在，需自备定义 |
| `386_ops.h` | 必须 | 解释器全部 opcode 实现（`PUSH_W/POP_W` 等 helper `:15-105`、`ILLEGAL` `:107-114`）＋ 38 个 `x86_ops_*.h` include（`:116-152`）＋ 各 opcode 表（`ops_386` 在 `:1188`、`ops_386_0f` 在 `:278`、`ops_REPE` `:1279`、`ops_REPNE` `:1370`）＋ `x87_ops.h` include（`:1461`） | 本配置不动它；若要裁 486+/MMX 只需把表项换成 `ILLEGAL`（表尺寸固定 1024/256，不能改小）；`x86_ops_3dnow.h`、`x86_ops_mmx*.h` 的函数体可 `#if 0`（表项用 `ILLEGAL`），但工作量大于保留 |
| `x86_ops.h` | 必须 | `OpFn` 类型与全部表 extern 声明（`:4/6/100-146`） | 无 |
| `x86_ops_*.h`（38 个） | 必须（按 include 链全部参与编译） | 各类指令实现；IO 相关在 `x86_ops_io.h`（`IN/OUT` 全部 `check_io_perm` + `inb/outb`）、保护模式在 `x86_ops_pmode.h`、段装载在 `x86_ops_mov_seg.h`、中断在 `x86_ops_int.h`、前缀在 `x86_ops_prefix.h` | MMX/3DNow/Cyrix/MSR 在 i386DX 上不可达（对应表项为 `ILLEGAL` 或 CPU 特性位为 0），但**参与编译**；可 `#if 0` 其函数体并保留表项名（需自备同名 stub），或原样保留 |
| `x86_flags.h` | 必须 | 标志位惰性求值：`ZF/NF/PF/VF/AF/CF_SET()`（`:56-416`）、`flags_rebuild()`（`:425`）、`flags_extract()`（`:441`）、`flags_rebuild_c()`（`:446`）、`setadd*/setsub*/setadc*/setsbc*`、`setznp8/16/32`（`:466-627`） | 无；使用 `tempc`（`extern` 在 `:1`，定义 `src/808x.c:34`） |
| `808x.c` | **必须**（见 §0.3） | ① `resetx86()`（`:600`）、`softresetx86()`（`:648`）——`exec386`/`x86seg`/`386_common` 都调用；② `dumpregs()`（`:479`，`fatal` 与调试用）；③ `refreshread()`（`:74`，被 `dma.c:531/615` 调）；④ `makemod1table()`（`:338`）/`makeznptable()`（`:431`）——`resetx86` 调用；⑤ 全局 `nmi/nmi_auto_clear/oldcpl/output/timetolive/ins/tempc/x86_was_reset/easeg`（`:28-50/329/599`）；⑥ `execx86()`（`:1119`，本配置不调用） | `execx86()`（`:1119-3645`）与 8086 指令实现可 `#if 0`（但 `:1117` 的 `#include "8087.h"` 与 8086 的 `ops_808x_*` 表不再需要）；`dumpregs()` 的 dump 段（`:482-557`）可整段删除，只留 `printf` 到串口；`makeznptable/makemod1table` 必须保留 |
| `x86seg.c` | 必须 | 段/权限/保护模式全部实现：`x86seg_reset`（`:83`）、`x86_doabrt`（`:93`）、`x86gpf/x86gpf_expected/x86ss/x86ts/x86np`（`:164-193`）、`set_stack32/set_use32`（`:196-217`）、`loadseg`（`:315`）、`loadcs`（`:501`）、`loadcsjmp`（`:623`）、`PUSHW/PUSHL/POPW/POPL`（`:871-937`）、`loadcscall`（`:939`）、`pmoderetf`（`:1382`）、`pmodeint`（`:1673`）、`pmodeiret`（`:2061`）、`taskswitch286`（`:2435`）、`sysenter/sysexit`（`:2892/2925`）、`x86_smi_enter/leave`（`:3045/3158`） | i486 的 `sysenter/sysexit`、SM 模式（`:2956-3158`）、Cyrix 描述符（`:3000-3020`）在 i386DX 上不可达；`taskswitch286` 被 386 任务切换调用（保留）；`x86abort()`（`:39-60`）可改为串口输出 |
| `cpu.c` | 必须 | `cpu_set()`（`:182`）、`cpu_set_edx()`（`:126`）、`fpu_get_type()`（`:131`）、`x86_setopcodes()`（`:2110`）、`cpu_update_waitstates()`（`:2118`）、`cpu_get_speed()`（`:2190`）、`cpu_set_turbo()`（`:2166`）、全部 `timing_*` 变量（`:106-116`） | 486+ 分支（`is486` 之后的 `cpu_set` 扩展、CPUID/MSR 处理）不可达；`codegen_timing_set(&codegen_timing_486)`（`:292`）可用空桩；`pci_burst_time/pci_nonburst_time`（`:226-236`）需要 `pci.c` 的两个全局，可改成本地常量 |
| `cpu.h` | 必须 | CPU/FPU 类型常量（`:15-18/70-78`）、`CPU`/`FPU` 结构（`:80-103`）、`timing_*` extern、`cpu_s` | 无 |
| `cpu_tables.c` | 必须 | `fpus_none`（`:25-30`）、`fpus_80386`（`:43`）、`cpus_i386DX`（`:165-173`）以及 `model.c` 引用的其他 CPU 表（链接期需要全部表符号，见 §2.3） | 若把 `model.c` 改成只引用本机型表，可删掉其他所有 `cpus_*`；否则保留全表（46KB 数据） |
| `x86.h` | 必须 | **`cpu_state` 结构定义**（`:62-124`，注意是定义不是 extern）、寄存器/段/标志宏（`:4-27/138-175`）、`x86seg` 类型（`:39-47`）、`ABRT_*` 枚举（`:258-269`） | 无 |
| `x87.h` | 必须 | `TAG_*`、`x87_set_mmx/emms`、`codegen_set_rounding_mode` 声明（`:37`）；注意 `:6-7` 在此头文件里定义了 `x87_pc_off/x87_op_off/x87_pc_seg/x87_op_seg` 四个全局 | 无 |
| `x87.c` | 必须 | `x87_gettag/x87_settag/x87_dumpregs/x87_reset`（`:27-95`）；`x87_reset()` 被 `resetx86` 调用（`src/808x.c:639`） | `x87_dumpregs/x87_print` 仅日志 |
| `x87_ops.h` | 必须（被 `386_ops.h:1461` 无条件 include） | x87 指令实现与表；`op_nofpu_a16/a32`（`:310-335`）、`FPU_ILLEGAL`（`:337-350`）、各 `ops_fpu_*` 表、`ops_nofpu_*` 表（`:1111/1149`） | 本配置仍全量编译；裁 486 FPU 行为需改表项 |
| `x87_ops_arith.h`、`x87_ops_misc.h`、`x87_ops_loadstore.h` | 必须（同上） | x87 各指令体；`x87_ops_misc.h` 有 9 处 `codegen_set_rounding_mode(...)` 调用 | 无（可用桩函数满足） |
| `x87_timings.c` / `x87_timings.h` | 必须 | `x87_timings.h` 被 `x87_ops.h:3` include；`x87_timings.c` 提供 `x87_timing[]` 等数据 | 无 |
| `8087.h` | 仅 `808x.c` 需要 | 让 808x 复用 `x87_ops.h` 的宏重定义（`OP_TABLE`、`PREFETCH_RUN` 空、`readmem*` 包装）（`:1-98`） | 无（如果保留 `execx86`） |

### 1.2 内存 / IO / 定时（B 组）

| 文件 | 必须性 | 作用 | 可裁剪部分 |
|---|---|---|---|
| `mem.c` | 必须 | RAM/ROM/mapping 全部实现（详见 §4） | `mem_remap_top`/`mem_remap_top_256k/384k`（`:1374-1411`）本机型不用（AT 不调 384K remap，`ibm_at_init` 才调 `mem_remap_top_384k`）；`romext`（`:1093-1120`）仅 IBM PS/1 用；XMS/PCI 相关 `mem_set_pci` 不存在，无需处理 |
| `mem.h` | 必须 | `mem_mapping_t`（`:6-27`）、状态常量（`:69-78`）、`page_t`（`:123-142`）、全部 API 声明 | 无 |
| `io.c` | 必须 | 64K 端口 × 2 级 handler 分发（`inb/outb/inw/outw/inl/outl`）（`:130-221`） | `amstrad_latch` 相关（`:139-144`）可删；`cgamode/cgastat/cgacol/lpt2dat/sw9/t237` 这些遗留全局（`:125-129`）可删 |
| `io.h` | 必须 | `io_sethandler/io_removehandler/io_init` 原型 | 无 |
| `ibm.h` | 必须（被几乎所有文件 include） | 全局变量声明/定义混合体：`ram/rammask/readlookup*`（`:23-32`）、`readmem*/writemem*` 原型（`:36-43`）、`getpccache`（`:45`）、`inb/outb...`（`:54-59`）、`PIT` 结构（`:72-109`）、`DMA`（`:120-137`）、`PIC`（`:150-160`）、`ROM_*` 枚举（`:171-274`）、`GFX_*` 枚举（`:279-331`）、`pclog/fatal/warning`（`:400-402`）、`timer_read/timer_freq`（`:410-411`） | `GFX_*` 枚举只用到 `GFX_CGA`；`CD_STATUS_*`、`SADLIB..SND_PAS16`、声卡相关全局可删；`PcemHDC hdc[7]`（`:374-381`）仅 IDE 用 |
| `timer.c` / `timer.h` | 必须 | 基于 CPU 周期（`tsc`）的 32:32 定点定时器链表；`timer_add/enable/disable/process/reset`；`timer_target`；`timer_advance_u64/timer_set_delay_u64`（`timer.h:61-85`） | 无（`timer.c` 只有 `pclog/fatal` 两处文本输出） |
| `rom.c` / `rom.h` | 必须（若保留 `loadbios`） | `romfopen()`（`:9`）、`rom_read/rom_readw/rom_readl`（`:39-56`）、`rom_init()`（`:58`） | 裸机可整个替换为「`rom` 指向片上 flash 常量数组」——此时 `rom.c` 只需 `rom_read*` 与 `rom_init` 的变形 |
| `mem_bios.c` | 可裁（建议改为内嵌 ROM 数组） | `loadbios()`（`:57`），按 `romset` 从磁盘读 ROM；`ROM_AMI386DX_OPTI495` 分支在 `:328-333` | 只需保留 `loadbios()` 里的 `:67-73`（`biosmask=0xffff`、`rom=malloc(0x40000)`、清零）与本机型的 64KB 读取；其余 150+ 个 `romfopen` 分支全删。`loadfont()` 调用（`:62-65`）可删（CGA 字体在 `vid_cga.c` 内置 `cga_font`） |
| `nmi.c` / `nmi.h` | 可桩 | `nmi_write` 写端口 0xA0（`:9`）、`nmi_init`（`:12`）；**AT 机型不调用 `nmi_init()`**（`at_init` 里没有），因此本配置下 `nmi.c` 只在链接期需要 `nmi_mask` 符号 | `nmi_mask` 的唯一定义在 `nmi.c:5`，必须保留该定义（其他文件 extern 引用；`at_init` 写 `nmi_mask=0`、`nvr.c:242` 写它） |

### 1.3 AT 机型设备（C 组）

| 文件 | 必须性 | 作用 / 注册 | 可裁剪部分 |
|---|---|---|---|
| `pic.c` / `pic.h` | 必须 | 8259A ×2：`pic_init`（`:179`，0x20-0x21）、`pic2_init`（`:280`，0xA0-0xA1）、`picint/picintc/picintlevel`（`:330/:373/:349`）、`picinterrupt`（`:400`）、`pic_reset`（`:31`）、`pic_updatepending`（`:11`）、`pic_intpending`（`:9`） | `pic_init_elcrx`（`:316`，0x4D0-0x4D1）本机型不调用；`pic_elcr` 逻辑保留无害 |
| `pit.c` / `pit.h` | 必须 | 8254 PIT：`pit_init`（`:638`，0x40-0x43，3 个 `timer_add`）、`pit_set_out_func`（`:563`）、`pit_irq0_timer`（`:572`，接 `picint(1)/picintc(1)`）、`pit_refresh_timer_at`（`:611`，只翻转 `ppi.pb`）、`pit_speaker_timer`（`:617`，调 `speaker_update()`）、`setpitclock`（`:34`） | `pit_ps2_init`（`:661`）不用；speaker 路径可用空 `speaker_update()` 桩代替 `sound_speaker.c` |
| `dma.c` / `dma.h` | 必须（AT 的 BIOS 会初始化 DMA；也可桩） | `dma_init`（`:480`，0x00-0x0F、0x80-0x87）、`dma16_init`（`:487`，0xC0-0xDF、0x88-0x8F）、`dma_channel_read`（`:513`，被 `pit_refresh_timer_xt` 用；AT 用 `pit_refresh_timer_at` 不调）、`refreshread()` 调用（`:531/615`） | 若不做 DMA 传输，可桩掉 `dma_init/dma16_init` 只注册端口返回 0xFF；但 `dma16_init` 是 `at_init` 一部分 |
| `nvr.c` / `nvr.h` + `rtc.c` / `rtc.h` | 必须 | MC146818/DS12887 RTC：`nvr_init`（`:479`，端口 0x70-0x71 + 3 个 timer）、`loadnvr`（`:274`）、`savenvr`、`nmi_mask = ~val & 0x80`（`:242`）；`rtc.c` 用 `time()/localtime()` 取宿主时间 | `nvrfopen`/`savenvr` 的文件路径分支大量存在（`nvr.c` 里 147 处 `fopen` 相关），可整段改为「内存中 128 字节、初始化为固定日期」；`rtc.c` 的 `time_update` 可改为固定时间或 RTC 计数器 |
| `keyboard.c` / `keyboard.h` | 必须 | 扫描码表与转换（`:14-85` 起）、`keyboard_send/keyboard_poll` 函数指针（`:387-388`）、`keyboard_process`（`:411`）、`keyboard_send_scancode`（`:467`） | 表可保留（占 flash）；裸机可只保留 `keyboard_process` 与串口注入扫描码的入口 |
| `keyboard_at.c` / `keyboard_at.h` | 必须 | 8042 键盘控制器：`keyboard_at_init`（`:785`，0x60-0x64）、`keyboard_at_reset`（`:759`）、**A20 门**（写 0x64 的 0xD1：`mem_a20_key = val & 0x02; mem_a20_recalc(); flushmmucache();` `:301-311`；自检时 `mem_a20_key=2` `:535-543`）、IRQ1/IRQ12 | PS/2 mouse 相关（`keyboard_at_set_mouse` 等）不用；`video_is_mda()`（`:767/769`）在 CGA 下返回 0 |
| `vid_cga.c` / `vid_cga.h` | 必须（显卡功能） | CGA 全部寄存器/显存/渲染：`cga_standalone_init`（`:459`，`mem_mapping_add(0xB8000, 0x8000)` + `io_sethandler(0x3D0,0x10)` `:476-477`）、`cga_poll`（`:130`，`timer_add` 驱动）、`cga_init`（`:453`）、`device_t cga_device`（`:574`） | 需替换对 `video.c` 的依赖（`buffer32`、`video_blit_memtoscreen`、`video_wait_for_buffer`、`video_res_x/y`、`video_bpp`、`updatewindowsize`，见 §4.5/§8）；`cga_comp_*` 复合视频混合可裁 |
| `video.c` / `video.h` | 部分必须 | 提供 `BITMAP`/`buffer32`（`video.h:1-6/22`、`video.c:908`）、`video_init()`（`:733`，按 `romset/gfxcard` 注册设备；CGA 走 `:904` `device_add(video_cards[...].device)`）、`initvideo`（`:1077`，分配 `buffer32 = create_bitmap(2048,2048)` `:1081`）、`video_blit_memtoscreen`（`:1167`）、`video_wait_for_buffer`（`:1160`）、`cgapal_rebuild`、字体数组（`:911-916`） | **本机型只用到很小一部分**：可保留 `BITMAP/buffer32/create_bitmap/destroy_bitmap`、`video_init` 的 CGA 分派、`cgapal_rebuild`、`video_res_x/y/bpp`；其余 40+ 显卡与 SVGA/Voodoo 逻辑全删；`loadfont`（`:920`）只被 `loadbios` 调，可删 |
| `device.c` / `device.h` | 必须 | `device_init`（`:14`）、`device_add`（`:19`，调用 `d->init()`）、`device_close_all`（`:45`） | `device_get_config_*`（`:120-166`）依赖 `config.c`，可改为返回默认值常量（CGA 配置项） |
| `lpt.c` / `lpt.h` | 可桩 | `common_init` 调 `lpt_init()`（`:125`，0x378-0x37A、0x278-0x27A） | 可整文件换成空实现 |
| `serial.c` / `serial.h` | 可桩 | `common_init` 调 `serial1_init(0x3f8,4,1)`、`serial2_init(0x2f8,3,1)`（`:251/:277`） | 可整文件换成空实现；BIOS 自检串口失败不影响引导 |
| `gameport.c` / `gameport.h` | 可桩 | `at_init` 调 `device_add(&gameport_device)`（`gameport.c:220`，端口 0x200-0x207） | 可换成空 device |
| `fdc.c` / `fdd.c` / `disc*.c` | 可桩（本配置无软盘） | `common_init` 调 `fdc_add()`（`fdc.c:1373`，0x3F0-0x3F7）+ `pc.c` 调 `fdc_init()`（`:1358`）、`fdc_reset()`（`:92`）。见 §7 风险说明 | 可整组排除，提供 `fdc_init(){}`、`fdc_add(){}`（或注册 0x3F0-0x3F7 返回 0xFF 的 handler）、`fdc_reset(){}`、`fdc_set_dskchg_activelow(){}` 桩 |
| `sound.c` / `sound_speaker.c` | 可桩 | `pit_speaker_timer` 调 `speaker_update()`（`sound_speaker.c:14`）；`pc.c:313` 调 `sound_reset()` | 提供 `void speaker_update(void){}` 与 `void sound_reset(void){}` 空实现，排除整组音频 |

### 1.4 只作为接口存在、可整体替换的模块（D 组）

| 文件 | 用途 | 最小替代 |
|---|---|---|
| `codegen.c`、`codegen_*.c`（约 60 个）、`codegen_backend_*.c`、`codegen_timing_*.c` | 动态重编译 | 10 个桩符号（§2.4） |
| `config.c` / `config.h` | `.cfg` 读写、设备配置项 | 硬编码常量（`mem_size=1024`、`gfxcard=GFX_CGA`、`fpu_type=FPU_NONE`、`model=ROM_AMI386DX_OPTI495`）；`device_get_config_*` 改成常量返回 |
| `paths.c` / `paths.h` | 路径拼接（`logs_path`、`roms_paths`、`get_roms_path`、`put_backslash`） | 去掉，ROM 内嵌 |
| `plat-*.h`、`wx-*.c`、`wx-*.cc`、`wx-*.h` | 宿主平台层：显示、键盘/鼠标、音频、菜单 | 提供 `keyboard_poll_host()`、`startblit/endblit`、`set_window_title`、`updatewindowsize`、`mouse_*` 空桩 |

### 1.5 明确可整体排除（E 组）

以下在本配置中**完全不可达**，不参与编译即可：

- 动态重编译后端：`codegen_backend_x86*.c`、`codegen_backend_arm*.c`、
  `codegen_backend_arm64*.c`、`codegen_ops*.c`、`codegen_reg.c`、
  `codegen_block.c`、`codegen_ir.c`、`codegen_allocator.c`、
  `codegen_accumulate.c`、`codegen_timing_*.c`
- 其他机型/芯片组：`scat.c`、`scamp.c`、`neat.c`、`headland.c`、`sis496.c`、
  `ali1429.c`、`acc2036/2168/3221.c`、`cs8230.c`、`wd76c10.c`、`vl82c480.c`、
  `i430*.c`、`i440*.c`、`piix*.c`、`pci.c`、`mvp3.c`、`vt82c586b.c`、
  `um8881f.c`、`sl82c460.c`、`cmd640.c`、`intel.c`、`intel_flash.c`、
  `sst39sf010.c` 等
- 其他视频：`vid_ega.c`、`vid_vga.c`、`vid_svga*.c`、`vid_ati*.c`、`vid_s3*.c`、
  `vid_et4000*.c`、`vid_mda.c`、`vid_hercules.c`、`vid_pgc.c`、`vid_voodoo*.c` 等
- 存储/网络/输入外设：`ide*.c`、`hdd*.c`、`hdd_file.c`、`mfm_*.c`、`esdi_at.c`、
  `scsi*.c`、`cdrom*.c`、`xtide.c`、`disc*.c`、`fdi2raw.c`、`ne2000.c`、
  `nethandler.c`、`lpt_dac.c`、`lpt_dss.c`、`serial.c` 可不编、
  `mouse*.c`、`joystick*.c`、`gameport.c` 可桩
- 声音：`sound_*.c`、`sound_dbopl.cc`、`sound_resid.cc`、`win-midi.c`、
  `midi_alsa.c`、`soundopenal.c`、`filters.h` 全部
- 其他机型 BIOS/机器：`t1000.c`、`t3100e.c`、`amstrad.c`、`compaq.c`、
  `dells200.c`、`ps1.c`、`ps2*.c`、`xi8088.c`、`zenith.c`、`jim.c`、
  `olivetti_m24.c`、`cbm_io.c`、`superxt.c`、`laserxt.c`、`tandy*.c`、
  `mca.c`、`f82c710_upc.c`、`fdc37c*.c`、`pc8730*.c`、`w83*.c`、`um8669f.c`、
  `82091aa.c`、`sio.c` 等
- `cassette.c`、`pzx.c`、`fdd.c`、`disc_fdi.c`、`disc_img.c`、`disc_sector.c`
- `gui`（`wx-*`）全部

---

## 2. 文件依赖图

### 2.1 编译单元与 include 关系（本配置所需）

```
                        x86.h  (cpu_state 定义、寄存器/段宏)
                          ^
     +--------------------+----------------------+-------------------+
     |                    |                      |                   |
  386.c              386_common.h            386_dynarec.c     808x.c
  (exec386)          (读写宏/fastread)        (ops_* 表定义)     (resetx86...)
     |                    |                      |                   |
  x86_flags.h        386_common.c            x86_flags.h         8087.h
     |                    |                      |                   |
  x86_ops.h <----+   386_ops.h  <--------------+                x87_ops.h
     ^           |       |                                          |
     |           |       +-- 38 个 x86_ops_*.h                      |
     |           |       +-- x87_ops.h --+ x87_ops_arith.h         |
     |           |                        + x87_ops_misc.h         |
     |           |                        + x87_ops_loadstore.h    |
     |           |                                                 |
  386_dynarec_ops.c ---> 386_ops.h  (OP_TABLE=dynarec_ops_)       |
                                                                   |
  x86seg.c --> x86.h, x86_flags.h, 386_common.h, mem.h, cpu.h    |
  cpu.c   --> x86_ops.h, mem.h, codegen.h, x87_timings.h, model.h |
  mem.c   --> mem.h, x86.h, cpu.h, codegen.h, x86_ops.h          |
  io.c    --> io.h, cpu.h, video.h                               |
  timer.c --> timer.h (--> cpu.h)                                |
```

精确 include 行号（关键节点）：

- `386.c`：`ibm.h`(4)、`x86.h`(5)、`x87.h`(6)、`mem.h`(7)、`cpu.h`(8)、
  `fdc.h`(9)、`pic.h`(10)、`timer.h`(11)、`nmi.h`(12)、`386_common.h`(14)、
  `codegen.h`(15)、`x86_flags.h`(133)、`x86_ops.h`(146) —— `src/386.c`
- `386_common.c`：`ibm.h`、`x86.h`、`386_common.h`、`x86_flags.h`、`codegen.h`
  —— `src/386_common.c:1-5`
- `386_dynarec.c`：`ibm.h`、`x86.h`、`x86_ops.h`、`x87.h`、`mem.h`、`codegen.h`、
  `codegen_backend.h`、`cpu.h`、`fdc.h`、`nmi.h`、`pic.h`、`timer.h`、
  `386_common.h`、`x86_flags.h`(142)、`386_ops.h`(235) —— `src/386_dynarec.c:1-17`
- `386_dynarec_ops.c`：`ibm.h`、`cpu.h`、`x86.h`、`x86_ops.h`、`x87.h`、
  `x86_flags.h`、`mem.h`、`nmi.h`、`pic.h`、`codegen.h`、`386_common.h`、
  `386_ops.h`(58) —— `src/386_dynarec_ops.c:1-14`
- `386_ops.h`：`x86_ops.h`(1)、38 个 `x86_ops_*.h`(116-152)、`x87_ops.h`(1461)
- `x86seg.c`：`ibm.h`、`mem.h`、`x86.h`、`x86_flags.h`、`386_common.h`、`cpu.h`、
  `config.h`、`paths.h`、`i440bx.h` —— `src/x86seg.c:2-13`
  （`config.h/paths.h/i440bx.h` 只为 `logs_path` 与 `i440bx` 少量引用，可删）
- `808x.c`：`unistd.h`(12)、`ibm.h`、`x86_ops.h`、`codegen.h`、`cpu.h`、
  `keyboard.h`、`mem.h`、`nmi.h`、`pic.h`、`timer.h`、`x86.h`、`x87.h`、
  `paths.h`、`8087.h`(1117) —— `src/808x.c:12-26`

> 注意 `808x.c:12` 的 `#include <unistd.h>`（用于 `chdir`）在裸机上不存在，
> 需删或替换（`chdir` 只在 `dumpregs` 里用，`src/808x.c:491`）。

### 2.2 关键事实：三份 opcode 表编译单元

| 编译单元 | `OP_TABLE(name)` 展开 | 产物 | 本配置用途 |
|---|---|---|---|
| `386_dynarec.c:231` | `ops_ ## name` | `ops_386[1024]`、`ops_386_0f[1024]`、`ops_286*`、`ops_fpu_*`、`ops_nofpu_*`、`ops_REPE/REPNE`、`ops_3DNOW` | **exec386 直接使用**（经 `x86_opcodes` 指针；`x86.c:246` 绑定） |
| `386_dynarec_ops.c:53` | `dynarec_ops_ ## name` | `dynarec_ops_386` 等同名表 | 仅 `x86_dynarec_opcodes*` 指针指向，`exec386` 不用 |
| `808x.c:1117` → `8087.h:4` | `ops_808x_ ## name` | `ops_808x_*` | 仅 `execx86`（8088/8086 机型）用 |

表被 `x86_setopcodes()` 绑定的位置：`src/cpu.c:246`、`:2110-2116`。
`x86_opcodes` 的索引方式：`x86_opcodes[(opcode | cpu_state.op32) & 0x3ff]`
（`src/386.c:189`、`src/386_dynarec.c:269/437/518`），其中：
- `cpu_state.op32 = use32`（`src/386.c:171`、`src/386_dynarec.c:252`）
- `use32` 由 `set_use32()` 设置（`src/x86seg.c:205-217`）：
  32 位代码段 → `0x300`，16 位 → `0`；`loadcs` 随后再按 D 位修正
  （`src/x86seg.c:575-578`）
- `op_66` 翻转 bit8（`src/x86_ops_prefix.h:93`），`op_67` 翻转 bit9（`:104`）
- 0x0F 扩展表由 `op0F_*` 二次索引（`src/386_ops.h:154-185`）

### 2.3 跨文件全局变量归属（本配置实际用到的）

| 符号 | 定义位置 | 被谁使用（示例） |
|---|---|---|
| `cpu_state`（含 `regs[8]`、`seg_*`、`pc/oldpc/op32`、`flags/flags_op*`、`abrt`、`smi_pending`、`ea_seg/eaaddr/ssegs`、`ST[8]`、`MM[8]`、`npxs/npxc`、`CR0`、`smbase`） | `src/x86.h:62-124`（**定义在头文件**） | 几乎所有文件 |
| `ram`、`rom`、`romext` | `src/mem.c:46-47`（`ibm.h:23` 也有 `ram` 的 tentative 定义，见附录 B） | `mem.c`、`386_common.h` 宏、`vid_cga.c` |
| `rammask` | `src/mem.c` 无定义；`ibm.h:25`（tentative） | `mem.c`、`386_common.h`、`resetx86` |
| `readlookup2`、`writelookup2` | `src/ibm.h:28/31`（tentative） | `386_common.h:4-12`、`mem.c` |
| `readlookup[256]`、`writelookup[256]`、`readlookupp/writelookupp`、`readlnext/writelnext` | `src/ibm.h:27-32` | `mem.c` 的 addreadlookup/addwritelookup |
| `pccache`、`pccache2` | `src/386_common.c:33-34` | `386_common.h:81-135`、`mem.c`、`resetx86` |
| `gdt, ldt, idt, tr` | `src/386_common.c:7` | `x86seg.c`、`x86_int` |
| `cr2, cr3, cr4` | `src/386_common.c:9` | `mem.c`（分页）、`resetx86` |
| `dr[8]` | `src/386_common.c:10` | `x86_ops_mov_ctrl.h` |
| `use32`、`stack32`、`optype`、`trap`、`rmdat` | `src/386_common.c:15-21` | `386.c`、`x86seg.c`、全部 opcode |
| `eal_r`、`eal_w` | `src/386_common.c:23` | `fetch_ea_*_long`、`getea*` |
| `nmi_enable` | `src/386_common.c:25` | `386.c:244`、opcode 的 `nmi && nmi_enable && nmi_mask` |
| `cpl_override` | `src/386_common.c:27` | `x86seg.c`、`mem.c` 分页检查 |
| `fpucount` | `src/386_common.c:29` | `x87_ops.h` 的 `FP_ENTER` |
| `cpu_cur_status` | `src/386_common.c:31` | `x86seg.c` 的 `set_use32/set_stack32/do_seg_load` |
| `x86_was_reset` | `src/808x.c:599` | `386.c:190`、`resetx86/softresetx86`、`x86_ops_io.h`（OUT 0x64 返回它） |
| `nmi`、`nmi_auto_clear` | `src/808x.c:29-30` | `386.c:244-254`、opcode |
| `oldcpl` | `src/808x.c:32` | `x86seg.c:579-580/618-619`、`x86_doabrt` |
| `tempc` | `src/808x.c:34` | `x86_flags.h`（`setadc*/setsbc*`、`flags_rebuild`） |
| `output`、`timetolive`、`ins` | `src/808x.c:37-39` | `386.c:184/287/299`、opcode 的 `output` 判断 |
| `easeg` | `src/808x.c:329` | `386_common.h` 的 `getea/setea` 宏、`fetch_ea_*` |
| `oldss` | `src/808x.c:44` | `x86seg.c` 任务切换 |
| `cpu_end_block_after_ins` | `src/386_dynarec.c:241` | `x86_ops_call/ret/jump`、`exec_interpreter` |
| `cycles` | `cpu_state._cycles`（宏 `src/x86.h:128`） | 全部 |
| `tsc` | `src/cpu.c:104` | `386.c:160/291/303`、`timer.h` 内联 |
| `timer_target` | `src/timer.c:6` | `386.c:160/303` |
| `pic_intpending` | `src/pic.c:9` | `386.c:256`、`opHLT` |
| `pic`、`pic2` | `src/ibm.h:159`（tentative） | `pic.c`、`386.c:186`（日志） |
| `pit`、`pit2` | `src/ibm.h:108`（tentative） | `pit.c`、`nvr.c`、`opcode` |
| `dma[8]` | `src/ibm.h:137` | `dma.c` |
| `ppi` | `src/ibm.h:146` | `pit_refresh_timer_at`（`pit.c:614`） |
| `hasfpu`、`romset`、`gfxcard`、`cpuspeed` | `src/ibm.h:276-277/335/337` | `cpu.c`、`video.c`、`386_ops.h` 的条件判断 |
| `mem_size` | `src/mem.c:41` | `mem_alloc`、`dumpregs` |
| `biosmask` | `src/mem.c:42` | `mem_read_bios*`、`mem_add_bios` |
| `pages`、`page_lookup` | `src/mem.c:22-23` | `mem.c` 写页机制、`codegen` |
| `codegen_flat_ds`、`codegen_flat_ss` | `src/codegen_block.c:21` 与 `src/codegen_x86-64.c:26`（**属于被裁的 codegen 模块**） | `x86seg.c:460/462/472/474` 赋值 → 最小移植需自行定义两个 `int` |
| `cpu_block_end` | `src/386_dynarec.c:25` | `386_common.c:86/133/162`（`CPU_BLOCK_END()` 宏）、`x86_ops_*.h` |
| `x86_opcodes`、`x86_opcodes_0f`、`x86_opcodes_d8_a16..df_a32`、`x86_opcodes_REPE/REPNE/3DNOW` | `src/cpu.c:43-63` | `386.c:189`、opcode |
| `x86_timings` 等 | `src/cpu.c:106-116` | `mem.c`（`timing_misaligned`）、`x86seg.c`（`timing_int*`）、`cpu.c` |
| `cpu_features`、`cpu_16bitbus`、`cpu_iscyrix`、`cpu_cache_*`、`cpu_waitstates`、`cpu_prefetch_*` | `src/cpu.c:12/88/91/95-98` | `cpu.c`、`mem.c`、`codegen` |

### 2.4 解释器路径对 codegen 的真实依赖（逐符号）

| 符号 | 被引用点 | 语义 | 最小桩 |
|---|---|---|---|
| `codegen_flush()` | `src/mem.c:132`（`flushmmucache()` 末尾） | 清空重编译块缓存 | `void codegen_flush(void){}` |
| `codegen_in_recompile` | `src/mem.c:939/963/1002`（判断写 RAM 是否需要标记脏页） | 是否处于重编译 | `int codegen_in_recompile = 0;` |
| `codegen_reset()` | `src/808x.c:643`（`resetx86`） | 复位 codegen 状态 | `void codegen_reset(void){}` |
| `codegen_flat_ds` / `codegen_flat_ss` | `src/x86seg.c:460/462/472/474`（段加载时赋值 0） | 重编译器优化标志 | `int codegen_flat_ds, codegen_flat_ss;` |
| `codegen_set_rounding_mode(int)` | `src/x87_ops_misc.h:65/120/129/310/716/724/761/775`（`FNINIT`、`FLDCW` 等） | 设置宿主浮点舍入 | 可 `fesetround(rounding_modes[mode])` 或空 |
| `cpu_block_end` | `src/386_dynarec.c:19/25`；`src/386_common.c:86/133/162`；`x86_ops_call/ret/jump/rep` 中大量 `CPU_BLOCK_END()` | 结束当前基本块 | `int cpu_block_end = 0;`（`CPU_BLOCK_END()` 定义在 `codegen.h:386`，即 `cpu_block_end = 1`） |
| `codegen_timing_set(&codegen_timing_486)` + `codegen_timing_486` | `src/cpu.c:292` | 重编译时序 | 空函数 + 空结构体变量 |
| `recomp_page` | `src/mem.c:417`（`addwritelookup` 判断当前是否正在重编译该页） | 重编译中的物理页号 | `uint32_t recomp_page = 0xFFFFFFFF;`（必须初值 -1，否则会误走 `page_lookup` 分支） |
| `codegen_check_flush()` 等 | 仅在 `exec386_dynarec`/`exec_recompiler`（本配置不调用） | — | 可不存在（但 `386_dynarec.c` 若整段保留则需提供，建议 `#if 0` 掉 recompiler 部分） |

> 结论：只跑 `exec386`，把 `386_dynarec.c` 的 `exec_recompiler/exec386_dynarec`
> 段裁掉后，**只需 10 个 codegen 符号**（函数 5 个 + 变量 5 个），无需移植整个 codegen。

### 2.5 `808x.c` 在 i386 机型上的实际使用清单

| 被用符号 | 定义 | 使用方 |
|---|---|---|
| `resetx86()` | `src/808x.c:600` | `pc.c:212`（`pc_reset`）、`resetpchard` 间接；`resetx86` 内调 `loadcs/makeznptable/resetreadlookup/makemod1table/x87_reset/cpu_set_edx/x86seg_reset/codegen_reset`（`:621-643`） |
| `softresetx86()` | `src/808x.c:648` | `src/386.c:211`（三重故障）、`src/386_common.c:55`（实模式三重大故障）、`x86seg.c:1703`（三重故障） |
| `dumpregs()` | `src/808x.c:479` | `pc.c:132`（`fatal` 内）、`x86seg.c:58`（`x86abort` 内）、调试 |
| `refreshread()` | `src/808x.c:74` | `src/dma.c:531/615`（DMA 传输后刷新取指队列） |
| `makemod1table()` | `src/808x.c:338` | `resetx86`（`:637`）、`execx86` 初始化 |
| `makeznptable()` | `src/808x.c:431` | `resetx86`（`:635`） |
| `x86_was_reset` | `src/808x.c:599` | `src/386.c:190`、`x86_ops_io.h:57/142`（OUT 0x64 后返回值）、`386_common.c:135`、`softreset` 路径 |
| `nmi` / `nmi_auto_clear` | `src/808x.c:29-30` | `src/386.c:244/248-253`、全部 IN/OUT opcode |
| `oldcpl` | `src/808x.c:32` | `src/x86seg.c:579/580/618/619`、`x86_doabrt`（`x86seg.c:97`） |
| `tempc` | `src/808x.c:34` | `src/x86_flags.h` 的 `setadc*/setsbc*`、`flags_rebuild` |
| `output` / `timetolive` / `ins` | `src/808x.c:37-39` | `src/386.c:184/286/299/206/212`、opcode |
| `easeg` | `src/808x.c:329` | `src/386_common.h:180-233` 的 `getea*/setea*` 宏、`fetch_ea_*` |
| `oldss` | `src/808x.c:44` | `src/x86seg.c`（任务切换/`pmodeint`） |
| `execx86()` | `src/808x.c:1119` | **本配置不调用**（`pc.c:533` 只在非 AT/非 386 时调用） |

> 最小化方案：保留 `808x.c` 但 `#if 0` 掉 `execx86()`（`:1119-3645`）；
> `dumpregs()` 的 dump 文件段（`:482-557`）删除。其余函数体都很小。

---

## 3. `exec386()` 完整外部接口清单

### 3.1 函数与循环结构

```c
void exec386(int cycs);            /* src/386.c:148 */
```

```
cycles += cycs;                                          // 386.c:156
while (cycles > 0) {                                     // :158
    int cycle_period = (timer_target - (uint32_t)tsc) + 1;   // :160 下次定时器事件的周期数
    x86_was_reset = 0;                                   // :162
    cycdiff = 0; oldcyc = cycles;                        // :163-164
    while (cycdiff < cycle_period) {                     // :166 内层：跑到定时器事件为止
        int ins_cycles = cycles;                         // :168
        cpu_state.oldpc = cpu_state.pc;                  // :170
        cpu_state.op32 = use32;                          // :171
        cpu_state.ea_seg = &cpu_state.seg_ds;            // :173
        cpu_state.ssegs = 0;                             // :174
        fetchdat = fastreadl(cs + cpu_state.pc);         // :176 取指（4 字节）
        if (!cpu_state.abrt) {                           // :178
            opcode = fetchdat & 0xFF; fetchdat >>= 8;
            trap = cpu_state.flags & T_FLAG;             // :182
            if (output == 3) pclog(...);                 // :184-187（可删）
            cpu_state.pc++;                              // :188
            x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);  // :189
            if (x86_was_reset) break;                    // :190-191
        }
        if (cpu_state.abrt) {                            // :194 异常处理
            flags_rebuild();                             // :196
            tempi = cpu_state.abrt & ABRT_MASK; cpu_state.abrt = 0;
            x86_doabrt(tempi);                           // :201
            if (cpu_state.abrt) {                        // 双重故障
                cpu_state.abrt = 0; cpu_state.pc = cpu_state.oldpc;
                pmodeint(8, 0);                          // :207
                if (cpu_state.abrt) {                    // 三重故障
                    cpu_state.abrt = 0; softresetx86();  // :211
                    cpu_set_edx();                       // :212
                }
            }
        }
        if (cpu_state.smi_pending) { ...x86_smi_enter(); }        // :218-222
        else if (trap) {                                          // :223 单步
            flags_rebuild();
            if (msw & 1) pmodeint(1, 0);                          // :229
            else { writememw(ss, (SP-2)&0xFFFF, cpu_state.flags); // :233-235 实模式压栈
                   writememw(ss, (SP-4)&0xFFFF, CS);
                   writememw(ss, (SP-6)&0xFFFF, cpu_state.pc);
                   SP -= 6;
                   addr = (1<<2) + idt.base;
                   cpu_state.flags &= ~(I_FLAG|T_FLAG);
                   cpu_state.pc = readmemw(0, addr);              // :240
                   loadcs(readmemw(0, addr+2)); }                 // :241
        }
        else if (nmi && nmi_enable && nmi_mask) {                  // :244
            cpu_state.oldpc = cpu_state.pc;
            x86_int(2);                                            // :248
            nmi_enable = 0;
            if (nmi_auto_clear) { nmi_auto_clear = 0; nmi = 0; }  // :250-254
        }
        else if ((cpu_state.flags & I_FLAG) && pic_intpending) {   // :256
            temp = picinterrupt();                                 // :258
            if (temp != 0xFF) {
                flags_rebuild();
                if (msw & 1) pmodeint(temp, 0);                    // :268
                else { 实模式压栈 + 取 IDT 向量 + loadcs }          // :272-281
            }
        }
        ins++; insc++;                                             // :287-288
        ins_cycles -= cycles; tsc += ins_cycles;                   // :290-291
        cycdiff = oldcyc - cycles;                                 // :293
        if (timetolive) { timetolive--; if (!timetolive) fatal("Life expired\n"); } // :295-300
    }
    if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc))
        timer_process();                                           // :303-304
}
```

### 3.2 全局变量读写表

#### 3.2.1 `cpu_state` 字段（定义 `src/x86.h:62-124`）

| 字段 | 读/写 | 位置 | 说明 |
|---|---|---|---|
| `cpu_state.pc` | 读写 | `386.c:170/171/176/188/205/240/279/235`；opcode 中频繁 | 30 位有效线性 IP（CS base + IP） |
| `cpu_state.oldpc` | 读写 | `:170/205/246` | 异常/单步指令起始 PC |
| `cpu_state.op32` | 读写 | `:171`；opcode 内 `op_66/op_67` | 0/0x100/0x200/0x300，表索引位 |
| `cpu_state.ea_seg` / `ssegs` / `eaaddr` | 读写 | `:173/174`；`fetch_ea_*`、`getea*/setea*` | 有效地址段覆盖 |
| `cpu_state.abrt` | 读写 | `:178/194/199/200/202/204/208/210`；`x86seg.c:93-163` | `ABRT_* | ABRT_EXPECTED` |
| `cpu_state.flags` / `eflags` | 读写 | `:182/196/225/238/239/265/277/278` | 惰性 flags 由 `flags_rebuild` 落地 |
| `cpu_state.smi_pending` | 读 | `:218/220` | i386DX 恒 0 |
| `cpu_state.regs[8]`（经 `SP/ESP/CS/SS` 宏） | 读写 | `:233-236/272-275` | 实模式中断压栈 |
| `cpu_state.seg_ss.base`（`ss`） | 读 | `:233` | 栈基址 |
| `cpu_state.seg_cs.seg`（`CS`） | 读写 | `:234/273`；`loadcs` | |
| `cpu_state.CR0.w`（`msw`） | 读 | `:227/266` | 保护模式判断 |
| `cpu_state._cycles`（`cycles`） | 读写 | `:156/158/160-161/166` | 剩余周期 |

#### 3.2.2 其它全局

| 符号 | 定义 | exec386 行为 |
|---|---|---|
| `timer_target` | `src/timer.c:6` | 读（`:160/303`）：下次定时器事件的 32 位 TSC 整数时间戳 |
| `tsc` | `src/cpu.c:104`（`uint64_t`） | 读写（`:160/291/303`）：累加已执行周期 |
| `x86_was_reset` | `src/808x.c:599` | 写 0（`:162`），读后 break（`:190`） |
| `fetchdat`（=`rmdat`） | `src/386_common.c:21` | 写（`:176`），作为参数传给 opcode |
| `trap` | `src/386_common.c:19` | 写（`:182`），读（`:223`） |
| `output` | `src/808x.c:37` | 读（`:184`，仅日志） |
| `ins` | `src/808x.c:39` | 读（`:206/212` 日志）、自增（`:287`） |
| `insc` | `src/pc.c:76` | 自增（`:288`） |
| `timetolive` | `src/808x.c:38` | 读/自减（`:295-299`） |
| `nmi` | `src/808x.c:29` | 读（`:244`），可写 0（`:253`） |
| `nmi_enable` | `src/386_common.c:25` | 读（`:244`），写 0（`:249`） |
| `nmi_mask` | `src/nmi.c:5` | 读（`:244`） |
| `nmi_auto_clear` | `src/808x.c:30` | 读写（`:250-253`） |
| `pic_intpending` | `src/pic.c:9` | 读（`:256`） |
| `idt`（`x86seg`） | `src/386_common.c:7` | 读（`:237/276`，实模式向量基址/限长） |
| `use32` | `src/386_common.c:15` | 读（`:171`） |
| `x86_opcodes`（`OpFn*`） | `src/cpu.c:43`；由 `x86_setopcodes` 绑定（`cpu.c:2110`） | 读（`:189`） |
| `pic.pend/pic.mask/pic.mask2`、`pic2.*`、`ram`、`ldt`、`CPL`、`stack32` | `src/ibm.h:159/23`、`386_common.c:7/15` | **只在 `:186` 的日志语句中**，删除日志后不再依赖 |
| `cycles_lost`（未在 exec386 内使用）、`cpu_state.cpu_recomp_ins` | `src/pc.c:72`、`x86.h:96` | exec386 不访问 |
| `cpu_end_block_after_ins` | `src/386_dynarec.c:241` | exec386 不访问（只有 `exec_interpreter` 用） |

### 3.3 调用的外部函数（含定义文件）

| 函数 | 调用点 | 定义 | 语义 |
|---|---|---|---|
| `fastreadl(uint32_t)` | `386.c:176` | `src/386_common.h:115`（`static inline`） | 取指，内部调用 `getpccache()` |
| `getpccache(uint32_t)` | 经 fastreadl | `src/mem.c:429` | 取指缓存：返回 16KB 页的宿主指针 |
| `x86_opcodes[...](fetchdat)` | `386.c:189` | 表定义 `src/386_dynarec.c:231-235` | 执行一条指令（函数指针） |
| `flags_rebuild()` | `386.c:196/225/265` | `src/x86_flags.h:425`（`static inline`） | 惰性 flags 落地 |
| `x86_doabrt(int)` | `386.c:201` | `src/x86seg.c:93` | 按 `abrt` 类型投递异常（含压错误码） |
| `pmodeint(int,int)` | `386.c:207/229/268` | `src/x86seg.c:1673` | 保护模式/实模式门中断 |
| `softresetx86()` | `386.c:211` | `src/808x.c:648` | CPU 软复位（置 `x86_was_reset`） |
| `cpu_set_edx()` | `386.c:212` | `src/cpu.c:126`（写 `EDX`） | 复位后 EDX 型号 |
| `x86_smi_enter()` | `386.c:221` | `src/x86seg.c:3045` | SMM 入口（i386DX 上 `smi_pending` 永远 0） |
| `x86_int(int)` | `386.c:248` | `src/386_common.c:36` | 投递中断（保护模式走 `pmodeint`，实模式压栈） |
| `picinterrupt()` | `386.c:258` | `src/pic.c:400` | 取最高优先级 IRQ 向量号，返回 0xFF 表示无 |
| `readmemw(seg,off)` | `386.c:240/241/279/280` | 宏 `src/386_common.h:5` → `readmemwl()` `src/mem.c:498` | 16 位读（必要时走慢路径） |
| `writememw(seg,off,v)` | `386.c:233-235/272-275` | 宏 `src/386_common.h:10` → `writememwl()` `src/mem.c:542` | 16 位写 |
| `loadcs(uint16_t)` | `386.c:241/280` | `src/x86seg.c:501` | 装载 CS（实模式直接算 base） |
| `timer_process()` | `386.c:304` | `src/timer.c:97` | 处理到期的软件定时器 |
| `fatal(const char*,...)` | `386.c:299` | `src/pc.c:112` | 致命错误（裸机建议改串口 + 停机） |
| `pclog(const char*,...)` | `386.c:186/206/213` | `src/pc.c:90` | 日志（可空实现） |

### 3.4 依赖的宏 / 类型

| 宏 | 定义 | 用途 |
|---|---|---|
| `CS`、`DS`、`ES`、`SS`、`FS`、`GS`、`cs`、`ss`、`SP`、`ESP`、`EAX..EDI`、`AL..BH` | `src/x86.h:4-27/138-149` | 寄存器/段别名 |
| `msw`、`cr0`、`CPL`、`IOPL` | `src/x86.h:131/132/151/173` | 保护模式判定 |
| `I_FLAG`、`T_FLAG`、`ABRT_MASK` | `src/x86.h:153-165/269` | 中断/单步/异常码 |
| `TIMER_VAL_LESS_THAN_VAL(a,b)` | `src/timer.h:57`（`(int32_t)((a)-(b)) <= 0`） | 定时器比较 |
| `CPU_BLOCK_END()` | `src/386.c:17-18` 被重定义为空；`codegen.h:386` 定义为 `cpu_block_end = 1` | 386.c 内为空，`386_common.c` 内需要 `cpu_block_end` 变量 |
| `readmemw/writememw` | `src/386_common.h:5/10` | 依赖 `readlookup2/writelookup2` |

### 3.5 为跑通 `exec386` 必须由移植层提供的后端桩

按依赖层次从底到上（括号内为 PCem 中对应实现，可作为重写参考）：

**A. 内存后端（mem.c 等价物）**
```c
extern uint8_t *ram;            /* 至少 1MB */
extern uint32_t rammask;        /* 0xFFFFFFFF（A20 开）/ 0xFFEFFFFF（A20 关） */
extern uintptr_t *readlookup2, *writelookup2;   /* 见 §4.7，可改造 */
uint8_t  readmembl(uint32_t addr); void writemembl(uint32_t addr, uint8_t v);
uint16_t readmemwl(uint32_t addr); void writememwl(uint32_t addr, uint16_t v);
uint32_t readmemll(uint32_t addr); void writememll(uint32_t addr, uint32_t v);
uint64_t readmemql(uint32_t addr); void writememql(uint32_t addr, uint64_t v);
uint8_t *getpccache(uint32_t a);            /* 取指页指针 */
uint32_t mmutranslatereal(uint32_t addr, int rw);
uint32_t mmutranslate_noabrt(uint32_t addr, int rw);
void addreadlookup(uint32_t virt, uint32_t phys);
void addwritelookup(uint32_t virt, uint32_t phys);
void flushmmucache(void);
void flushmmucache_nopc(void);
void flushmmucache_cr3(void);
void resetreadlookup(void);
int  mem_addr_is_ram(uint32_t addr);
void mem_set_mem_state(uint32_t base, uint32_t size, int state);
void mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size,
                     uint8_t(*rb)(uint32_t,void*), uint16_t(*rw)(uint32_t,void*), uint32_t(*rl)(uint32_t,void*),
                     void(*wb)(uint32_t,uint8_t,void*), void(*ww)(uint32_t,uint16_t,void*), void(*wl)(uint32_t,uint32_t,void*),
                     uint8_t *exec, uint32_t flags, void *p);
void mem_mapping_set_handler(...); void mem_mapping_set_addr(...);
void mem_mapping_set_exec(...);    void mem_mapping_set_p(...);
void mem_mapping_disable(...);     void mem_mapping_enable(...);
uint8_t  mem_read_bios(uint32_t,void*); uint16_t mem_read_biosw(uint32_t,void*); uint32_t mem_read_biosl(uint32_t,void*);
void mem_write_null(uint32_t,uint8_t,void*); void mem_write_nullw(...); void mem_write_nulll(...);
uint8_t  mem_read_ram(uint32_t,void*); uint16_t mem_read_ramw(...); uint32_t mem_read_raml(...);
void mem_write_ram(uint32_t,uint8_t,void*); void mem_write_ramw(...); void mem_write_raml(...);
void mem_init(void); void mem_alloc(void); void mem_a20_recalc(void);
void mem_add_bios(void); void mem_invalidate_range(uint32_t,uint32_t);
extern mem_mapping_t ram_low_mapping, ram_mid_mapping, ram_high_mapping, ram_remapped_mapping;
extern mem_mapping_t bios_mapping[8], bios_high_mapping[9];
extern page_t *pages; extern page_t **page_lookup;
extern uint64_t *byte_dirty_mask, *byte_code_present_mask;
extern int mem_size, readlnum, writelnum, mmu_perm;
extern int mem_a20_key, mem_a20_alt;
extern uint32_t get_phys_virt, get_phys_phys;  /* get_phys() 内联使用 */
```

**B. IO 后端（io.c 等价物）**
```c
uint8_t inb(uint16_t port);  void outb(uint16_t port, uint8_t v);
uint16_t inw(uint16_t port); void outw(uint16_t port, uint16_t v);
uint32_t inl(uint16_t port); void outl(uint16_t port, uint32_t v);
void io_init(void);
void io_sethandler(uint16_t base, int size,
    uint8_t(*inb)(uint16_t,void*), uint16_t(*inw)(uint16_t,void*), uint32_t(*inl)(uint16_t,void*),
    void(*outb)(uint16_t,uint8_t,void*), void(*outw)(uint16_t,uint16_t,void*), void(*outl)(uint16_t,uint32_t,void*),
    void *priv);
void io_removehandler(...);   /* 同签名 */
```

**C. 定时器后端（timer.c 等价物，纯软件）**
```c
extern uint32_t timer_target; extern uint64_t TIMER_USEC; extern uint64_t tsc;
void timer_add(pc_timer_t *t, void (*cb)(void*), void *p, int start);
void timer_enable(pc_timer_t *t); void timer_disable(pc_timer_t *t);
void timer_process(void); void timer_reset(void);
/* timer.h:61-85 的 timer_advance_u64 / timer_set_delay_u64 是 inline，需要 pc_timer_t 定义与 tsc */
```

**D. 中断控制器后端**
```c
extern int pic_intpending;
void pic_init(void); void pic2_init(void); void pic_reset(void);
void picint(uint16_t num); void picintc(uint16_t num); void picintlevel(uint16_t num);
uint8_t picinterrupt(void); void pic_updatepending(void);
```

**E. CPU/段/复位后端**
```c
void resetx86(void); void softresetx86(void); void cpu_set_edx(void);
void x86seg_reset(void); void loadcs(uint16_t seg); int loadseg(uint16_t seg, x86seg *s);
void pmodeint(int num, int soft); void pmoderetf(int is32, uint16_t off); void pmodeiret(int is32);
void x86_int(int num); void x86_int_sw(int num); int x86_int_sw_rm(int num);
void x86_doabrt(int abrt); void x86gpf(char *s, uint16_t err); void x86gpf_expected(char *s, uint16_t err);
void x86_smi_enter(void); void x86_smi_leave(void); void x86_smi_trigger(void);
void x86illegal(void); int checkio(int port);
void flags_rebuild(void); void flags_extract(void);   /* x86_flags.h 内 inline */
extern int tempc, oldcpl, trap, nmi, nmi_auto_clear, nmi_enable, nmi_mask;
extern int output, timetolive, ins, insc, x86_was_reset, fpucount, cpl_override;
extern uint32_t use32, easeg, pccache; extern int stack32, optype, checkio_flag;
extern uint8_t *pccache2;
```

**F. codegen 桩（10 个符号，见 §2.4）**
```c
void codegen_flush(void);
void codegen_reset(void);
void codegen_set_rounding_mode(int mode);
void codegen_timing_set(codegen_timing_t *timing);
extern codegen_timing_t codegen_timing_486;
extern int codegen_in_recompile, codegen_flat_ds, codegen_flat_ss, cpu_block_end;
extern uint32_t recomp_page;      /* 必须初始化为 0xFFFFFFFF */
```

**G. 日志/致命**
```c
void pclog(const char *fmt, ...);       /* 建议空或串口 */
void fatal(const char *fmt, ...);       /* 建议串口输出后停机；PCem 里会 dumpregs+savenvr+exit */
void warning(const char *fmt, ...);
```

> 供参考：在 PCem 中 A~E 组的实现分别是 `mem.c`、`io.c`、`timer.c`、
> `pic.c`、`x86seg.c`+`808x.c`；若整文件移植，命名与语义可完全一致。

---

## 4. 内存子系统（mem.c + mem.h + ibm.h）

### 4.1 数据结构与规模

| 结构 | 定义 | 规模 | 说明 |
|---|---|---|---|
| `ram` | `src/mem.c:46`（`ibm.h:23` 也有 tentative 定义） | `mem_size*1024` 字节（本配置 1MB） | 物理 RAM 线性数组 |
| `rom` | `src/mem.c:46` | `0x40000` 字节分配（本配置实际只用 64KB） | BIOS 内容 |
| `rammask` | `src/ibm.h:25` / 由 `mem_a20_recalc` 写 | 32 位 | `0xFFFFFFFF`（A20 开）或 `0xFFEFFFFF`（A20 关）；386DX 非 16 位总线 |
| `readlookup2` | `ibm.h:28`，分配 `src/mem.c:1421` | `1<<20` 个 `uintptr_t`（ARM32 = 4MB） | 虚拟页(4KB)→宿主指针负偏移 |
| `writelookup2` | `ibm.h:31`，分配 `src/mem.c:1422` | 同上（4MB） | 写路径同上 |
| `page_lookup` | `mem.c:23`，分配 `mem.c:1423` | `1<<20` 个 `page_t*`（4MB） | codegen 脏页跟踪（无 dynarec 时恒 NULL） |
| `readlookup[256]`、`writelookup[256]` | `ibm.h:27/30` | 256 项环形 | 记录最近 256 个已缓存的虚拟页号，用于快速失效 |
| `readlookupp[256]`、`writelookupp[256]`、`readlnext`、`writelnext` | `ibm.h:27-32` | 256 项 | 同上；`cachesize=256`（`mem.c:44`） |
| `pages` | `mem.c:22`，分配 `mem.c:1447` | `((mem_size+384)*1024)>>12` 个 `page_t`（本配置 352 个） | 物理页描述 |
| `byte_dirty_mask`、`byte_code_present_mask` | `mem.c:49-50`，分配 `mem.c:1440/1443` | `(mem_size*1024)/8` 字节 | codegen 脏页/代码存在位图（无 dynarec 时无用） |
| `read_mapping[0x40000]`、`write_mapping[0x40000]`、`_mem_exec[0x40000]`、`_mem_state[0x40000]` | `mem.c:25-28` | 每个 4 项 × 4 字节 = 1MB/表 | 按 16KB 粒度（`c >> 14`）索引整个 4GB 物理空间 |
| `bios_mapping[8]`、`bios_high_mapping[9]` | `mem.c:35-36` | — | BIOS ROM 的 16KB 块映射 |
| `ram_low_mapping`、`ram_high_mapping`、`ram_mid_mapping`、`ram_remapped_mapping` | `mem.c:31-34` | — | RAM 映射 |

> 注意：`read_mapping` 等 4 张表各 0x40000 项，合计约 4MB 静态内存，
> 对 STM32 需按实际地址空间缩小（例如 1MB 用 64 项即可），或改成直接二分/区间比较。

### 4.2 虚拟→物理缓存机制（core）

`386_common.h:4-12` 的宏是解释器主路径：

```c
/* 读：若 readlookup2 有该虚拟页，直接取宿主内存；否则走慢路径 */
#define readmemb(s,a) ((readlookup2[(uint32_t)((s)+(a))>>12]==-1) \
        ? readmembl((s)+(a)) \
        : *(uint8_t *)(readlookup2[(uint32_t)((s)+(a))>>12] + (uint32_t)((s) + (a))) )
/* 非对齐的 w/l/q 版本还要判断 (addr & 3) 等 */
#define writememb(s,a,v) if (writelookup2[(uint32_t)((s)+(a))>>12]==-1) writemembl((s)+(a),v); \
        else *(uint8_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = v
```

`readlookup2[virt>>12]` 里存的是 **负偏移**：
`addreadlookup()`（`src/mem.c:358-388`）执行
`readlookup2[virt>>12] = (uintptr_t)&ram[(phys & ~0xFFF) - (virt & ~0xFFF)]`，
之后 `readlookup2[pg] + virt` 正好等于 `&ram[phys]`。
无效项为 `-1`（全 F）。

`addreadlookup` 只在命中失败后由 `mem_read_ram*()` 调用：
`mem_read_ram`（`mem.c:887`）→ `addreadlookup(mem_logical_addr, addr)` → `return ram[addr]`。
即 **先慢一次，之后该 4KB 页走快路径**。
每次建表还扣 9 个周期（`mem.c:387`），失效列表为 256 项环形
（`readlnext &= (cachesize-1)`，`mem.c:385`）。

`addwritelookup()`（`src/mem.c:390-427`）有两个去向：

```c
if (pages[phys >> 12].block || (phys & ~0xfff) == recomp_page)   // mem.c:417
        page_lookup[virt >> 12] = &pages[phys >> 12];            // 走 page->write_b/w/l
else
        writelookup2[virt>>12] = (uintptr_t)&ram[...];           // 直接写
```

`pages[].block` 只在 codegen 里被置值；无 dynarec 时恒为 `BLOCK_INVALID`(0)
（`mem.c:1511-1512` 初始化；`mem.c:1466` `base_mapping` 清零）。
`recomp_page` 定义在 `src/codegen_block.c:31`，初值 `-1`。
所以 **无 dynarec 时 `page_lookup[]` 永远为 NULL**，`writemem*` 里
`if (page_lookup[addr>>12])`（`mem.c:480/570/674/771`）分支永不进入。
⇒ 裸机可整段删除 page 机制，只保留 `writelookup2` 直接写。

快路径的失效由 `flushmmucache*()` 完成：
- `flushmmucache()`（`mem.c:83-133`）：清 256 项环形表 + `pccache=0xFFFFFFFF` +
  `codegen_flush()`；同时 `mmuflush++`
- `flushmmucache_nopc()`（`:135`）：同上但不重置 `pccache`
- `flushmmucache_cr3()`（`:154`）：同上

### 4.3 慢路径与物理访问

```
readmembl(addr)                       // mem.c:455
   ├─ if (cr0>>31) addr = mmutranslatereal(addr,0)   // 分页
   ├─ addr &= rammask
   └─ map = read_mapping[addr>>14];  map->read_b(addr, map->p)
```

- `mmutranslatereal()`（`mem.c:227-318`）：两级页表（CR3/CR4.PSE/CPL/WP），
  失败时置 `cpu_state.abrt = ABRT_PF` 并写 `abrt_error`、`cr2`
- `mmutranslate_noabrt()`（`:320-350`）：不触发 #PF，返回 `-1`
- `mem_readb_phys/mem_writeb_phys`（`:815-885`）：绕过分页的物理访问
- 读未映射地址返回 `0xFF`（`mem.c:471`）；写未映射地址静默丢弃（`:495`）
- 宽访问的降级：`read_w` 缺失→拆两次 `read_b`；`read_l` 缺失→两次 `read_w`→四次 `read_b`
  （`mem.c:528-539/629-644`）；写同理（`:583-596/687-705`）
- 非对齐访问：`readmemwl/ll/ql` 先判 `(addr & 1/3/7)`，加 `timing_misaligned`
  周期，跨页时逐字节（`mem.c:504-519/604-619/714-728`）

### 4.4 mapping 注册机制

`mem_mapping_add()`（`mem.c:1236-1274`）把 mapping 挂到 `base_mapping` 链表尾部，
然后 `mem_mapping_recalc(base,size)`（`:1187-1234`）：

- 先清空 `[base, base+size)` 范围内所有 16KB 槽的 `read_mapping/write_mapping/_mem_exec`
- 遍历链表，对每个 `enable` 且区间重叠的 mapping，按 **16KB 粒度**填充：
  - `read_mapping[c>>14] = mapping`（当 `read_b||read_w||read_l` 存在且
    `mem_mapping_read_allowed(flags, _mem_state[c>>14])`）
  - `write_mapping[c>>14] = mapping`（同写权限判断）
  - `_mem_exec[c>>14] = mapping->exec + (c - mapping->base)`（若 `exec != NULL`，否则 NULL）
- 最后 `flushmmucache_cr3()` 失效 TLB

mapping 的 6 个 handler 可以为 NULL（表示该宽度不支持，会降级或返回默认值）。

`_mem_state[]` 由 `mem_set_mem_state()`（`mem.c:1334-1343`）按 16KB 设置，
含义（`mem.h:69-78`）：
- 读：`MEM_READ_ANY(0x00)` / `MEM_READ_INTERNAL(0x10)` / `MEM_READ_EXTERNAL(0x20)`
- 写：`MEM_WRITE_ANY(0x00)` / `MEM_WRITE_INTERNAL(0x01)` / `MEM_WRITE_EXTERNAL(0x02)` /
  `MEM_WRITE_DISABLED(0x03)`
- mapping 侧标志：`MEM_MAPPING_EXTERNAL(1)`、`MEM_MAPPING_INTERNAL(2)`、`MEM_MAPPING_ROM(4)`

匹配规则（`mem.c:1152-1185`）：
`MEM_READ_INTERNAL` 只匹配非 EXTERNAL 的 mapping；`MEM_READ_EXTERNAL` 只匹配非 INTERNAL 的；
`ANY` 全匹配。写同理，`MEM_WRITE_DISABLED` 一律不匹配。
**后注册的 mapping 覆盖先注册的**（循环里后写覆盖 `read_mapping[c>>14]`）。

### 4.5 本配置（1MB RAM + 64KB ROM + CGA）的实际映射表

`mem_alloc()`（`mem.c:1431-1500`）在 `mem_size=1024` 时：

1. `:1470`：`mem_set_mem_state(0x000000, 0xA0000, MEM_READ_INTERNAL|MEM_WRITE_INTERNAL)`
2. `:1471`：`mem_set_mem_state(0x0A0000, 0x60000, MEM_READ_EXTERNAL|MEM_WRITE_EXTERNAL)`
3. `:1473`：`mem_mapping_add(&ram_low_mapping, 0x00000, 0xA0000,
   mem_read_ram, mem_read_ramw, mem_read_raml,
   mem_write_ram, mem_write_ramw, mem_write_raml, ram, MEM_MAPPING_INTERNAL, NULL)`
4. `:1474`：`if (mem_size > 1024)` **不成立**，故**没有** `ram_high_mapping`（0x100000 以上无 RAM 映射）
5. `:1487-1488`：`if (mem_size > 768)` 成立 → 注册
   `ram_mid_mapping` 覆盖 `0xA0000, 0x60000`，`MEM_MAPPING_INTERNAL`。
   **但因步骤 2 把该区间 state 设为 EXTERNAL，internal mapping 不进入
   `read_mapping/write_mapping`**（`mem.c:1216-1226` 的 allowed 判断）。
6. `:1490-1491`：`romset == ROM_IBMPS1_2011` 才加 `romext_mapping`，本机型不加
7. `:1494-1496`：`mem_a20_key=2; mem_a20_alt=0; mem_a20_recalc();`
   → `rammask = 0xFFFFFFFF`（386DX 非 16 位总线，`mem.c:1522`）

`mem_add_bios()`（`mem.c:1345-1369`）在 `AT=1`、`biosmask=0xFFFFFFFF`？不 ——
`biosmask=0xffff`（`mem_bios.c:67`）。实际注册：

| mapping | 区间 | 大小 | flags | exec 参数 |
|---|---|---|---|---|
| `bios_mapping[0]` | 0xE0000 | 0x4000 | `EXTERNAL|ROM` | `rom + (0x20000 & 0xFFFF)` = `rom+0` |
| `bios_mapping[1]` | 0xE4000 | 0x4000 | 同上 | `rom + 0x4000` |
| `bios_mapping[2]` | 0xE8000 | 0x4000 | 同上 | `rom + 0x8000` |
| `bios_mapping[3]` | 0xEC000 | 0x4000 | 同上 | `rom + 0xC000` |
| `bios_mapping[4]` | 0xF0000 | 0x4000 | 同上 | `rom + (0x30000 & 0xFFFF)` = `rom+0` |
| `bios_mapping[5]` | 0xF4000 | 0x4000 | 同上 | `rom + 0x4000` |
| `bios_mapping[6]` | 0xF8000 | 0x4000 | 同上 | `rom + 0x8000` |
| `bios_mapping[7]` | 0xFC000 | 0x4000 | 同上 | `rom + 0xC000` |
| `bios_high_mapping[0..7]` | 0xFFFE0000 起（非 `cpu_16bitbus`）| 0x4000 ×8 | `ROM`（无 EXTERNAL） | `rom + 0x20000/0x24000/...` |
| `bios_high_mapping[8]` | 0xFFFC0000 | 0x20000 | `ROM` | `rom`（仅 `biosmask==0x3ffff`，本配置不加） |

读 handler：`mem_read_bios`（`mem.c:1093`）→ `rom[addr & biosmask]`，
写 handler：`mem_write_null*`（`:1122-1130`）**丢弃**。
所以 1MB 配置下 **F0000-FFFFF 与 E0000-EFFFF 都映射到同一份 64KB ROM 的对应 16KB 段**。

CGA 显示内存由 `vid_cga.c:476` 注册（在 `video_init()` 之后）：
`mem_mapping_add(&cga->mapping, 0xB8000, 0x08000, cga_read, NULL, NULL,
cga_write, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, cga)` ——
**exec 参数为 NULL**，因此 `_mem_exec[0xB8000>>14]` 为 NULL，
从 CGA 显存取指会走 `getpccache()` 的 `Bad getpccache` 分支，返回 `ff_array`（0xFF 填充）
（`mem.c:451-452`），单步执行不会发生。

### 4.6 `getpccache()` 与取指

```c
uint8_t *getpccache(uint32_t a)          // mem.c:429
{
    uint32_t a2 = a;
    if (cr0>>31) { a = mmutranslate_read(a); if (a==0xFFFFFFFF) return ram; }  // 分页
    a &= rammask;
    if (_mem_exec[a >> 14]) {
        if (read_mapping[a>>14]->flags & MEM_MAPPING_ROM)
            cpu_prefetch_cycles = cpu_rom_prefetch_cycles;    // ROM 取指时序
        else
            cpu_prefetch_cycles = cpu_mem_prefetch_cycles;
        return &_mem_exec[a >> 14][(uintptr_t)(a & 0x3000) - (uintptr_t)(a2 & ~0xFFF)];
    }
    pclog("Bad getpccache %08X\n", a);
    return &ff_array[0-(uintptr_t)(a2 & ~0xFFF)];   // 0xFF 填充
}
```

`fastreadb/w/l`（`386_common.h:81-135`）用 `pccache`/`pccache2` 缓存当前 4KB 取指页：
命中 `(a>>12)==pccache` 时直接 `*(uint16_t*)&pccache2[a]`。
每次 `getpccache` 调用会按映射更新 `cpu_prefetch_cycles`（影响定时）。

### 4.7 给 STM32F429 的最小实现建议

#### 4.7.1 必须保留的函数（语义不变，实现可换）

| 函数 | 原因 |
|---|---|
| `readmembl/wl/ll/ql`、`writemembl/wl/ll/ql` | `readmem*` 宏的慢路径目标 |
| `getpccache` | `fastread*` 的取指页 |
| `addreadlookup` / `addwritelookup` / `flushmmucache*` / `resetreadlookup` | TLB 维护，opcode 代码不直接调用但慢路径与 `loadcs` 等会触发 |
| `mmutranslatereal` / `mmutranslate_noabrt` | 保护模式分页（386 的 CR0.PG 路径） |
| `mem_mapping_add` + `mem_mapping_recalc` + `mem_set_mem_state` | 设备/BIOS 注册依赖 |
| `mem_init` / `mem_alloc` / `mem_a20_recalc` | 初始化 |
| `mem_read_ram*` / `mem_write_ram*` | RAM mapping 的 handler |
| `mem_read_bios*` / `mem_write_null*` | ROM mapping 的 handler |
| `mem_addr_is_ram` | `get_phys` 使用 |

#### 4.7.2 可删除/替换

| 项 | 理由 | 替代 |
|---|---|---|
| `page_lookup[]`、`pages[].write_b/w/l`、`page_add_to_evict_list`、`purgable_page_list_head`、`byte_dirty_mask`、`byte_code_present_mask`、`mem_invalidate_range`、`mem_flush_write_page`、`mem_write_ram*_page` 的脏页逻辑 | 仅 codegen 自修改代码检测 | 保留 `mem_write_ram*` 直接写 `ram[]`；删除 `page_t` 相关约 200 行 |
| `readlookup2[1<<20]`/`writelookup2[1<<20]` | 4MB×2 | 见 §4.7.3 |
| `read_mapping[0x40000]`×4 | 4MB 静态 | 只覆盖 1MB+ROM：`[0x100]` 项（4KB 粒度 1MB×4=4096 项 ×4B=16KB/表），或改成 16KB 粒度 64 项 |
| `ram_high_mapping`、`ram_remapped_mapping`、`mem_remap_top_*`、`romext` | 本配置不用 | 删除 |
| `bios_high_mapping` | 4GB-128KB 区间，本配置（实模式/1MB 内）不用 | 可删（若 386 保护模式访问 4GB 顶需要则保留 1 项） |
| `flushmmucache_nopc` | 仅 codegen 用 | 可留空或删（但 `x86_ops_*` 可能调用，见 `grep flushmmucache_nopc`） |

#### 4.7.3 TLB 表在 ARM 上的替换方案

PCem 的 `readlookup2` 用「虚拟页号→宿主指针负偏移」做 O(1) 查询。
对 1MB 物理内存 + 1MB 虚拟空间（实模式）来说，**4MB 的表完全没必要**：

**方案 A（推荐，改动最小）**：把表缩到覆盖 4GB 虚拟空间的页号上限并不现实，
但可以改为「按 16KB 段」或「只缓存 0..0x10FFFF」：

```c
/* 只缓存 1MB+64KB 虚拟地址空间：0x0..0x10FFFF → 272 个 4KB 页 */
#define LOOKUP_PAGES   (0x110000 >> 12)          /* 272 */
static uintptr_t readlookup2_small[LOOKUP_PAGES];
static uintptr_t writelookup2_small[LOOKUP_PAGES];
#define readlookup2(pg)  ((pg) < LOOKUP_PAGES ? readlookup2_small[pg] : (uintptr_t)-1)
```
但 `386_common.h` 的宏是直接数组下标，改宏即可；注意保护模式段基址可以
超过 1MB（例如 BIOS 建立 4GB 平坦段），此时未命中 → 走 `readmembl` 慢路径，
每次多一次函数调用 + `read_mapping[]` 查表。正确性不受影响。

**方案 B（彻底）**：完全去掉 `readlookup2/writelookup2`，把
`readmemb/w/l/q`、`writememb/w/l/q` 宏改成直接调用
`readmembl`… `writememql`（即 `readmem*` = 慢路径）。代价：每条内存访问都进函数，
M4F 上估计损失 30–60% 解释器性能（PCem 的 TLB 曾让同等工作量提速约 2–3 倍）。
**功能上完全可行**，且省 8MB。

**方案 C（折中）**：保留 TLB 但用「物理页号 + 有效位」的紧凑结构：
`uint32_t readtag[LOOKUP_PAGES], readptr[LOOKUP_PAGES]`（272×8B=2.2KB），
虚拟页号存 tag，命中再取 `ram+phys`。语义等价，只是多一次比较。

> 实测取舍：`readlookup2` 存的是负偏移，`readlookup2[pg] + addr` 必须仍指向
> `ram[]` 内；若把 `ram` 放到 SDRAM 且 `ram` 之外地址不连续，负偏移技巧仍成立
> （32 位地址空间内 `&ram[phys] - virt_page_base` 用无符号运算即可），
> 但建议直接存 `&ram[phys&~0xFFF]` 并在宏里加页内偏移，可读性更好。

#### 4.7.4 4 张 16KB 映射表的缩小

`read_mapping/write_mapping/_mem_exec/_mem_state` 都按 `addr>>14` 索引 0x40000 项。
本配置实际只需覆盖 `0x000000..0x10FFFF`（1MB+64KB ROM 区）+
CGA 的 `0xB8000..0xBFFFF`（已含）+ 可选的 `0xFFFE0000`（可删）。
因此 1MB 系统可定义：

```c
#define MAP_ENTRIES  (0x110000 >> 14)     /* 17 项，覆盖 0..0x10FFFF */
```
并把 `mem_mapping_recalc` 里的循环上限限制在该范围；所有 `c>>14` 索引前
加范围检查（超范围按「无映射」处理，返回 0xFF / 丢弃写）。
这样 4 张表从 4MB 降到 17×4×4B ≈ 272B。

> 但注意：**保护模式平段可以访问 4GB**。若缩小表，则 0x110000 以上所有访问
> 都走「无映射 → 0xFF」，这对 1MB 机器的裸机子集是合理行为（真实机器上也返回
> 总线浮空/0xFF），只是要在 `mem_mapping_recalc` 里避免越界写。
---

## 5. IO 端口分发（io.c）

### 5.1 接口

```c
/* src/io.c */
void io_init(void);                       /* :18  清空全部 6.5 万端口 × 2 槽 */
void io_sethandler(uint16_t base, int size,      /* :41 */
                   uint8_t  (*inb)(uint16_t, void*),
                   uint16_t (*inw)(uint16_t, void*),
                   uint32_t (*inl)(uint16_t, void*),
                   void     (*outb)(uint16_t, uint8_t,  void*),
                   void     (*outw)(uint16_t, uint16_t, void*),
                   void     (*outl)(uint16_t, uint32_t, void*),
                   void *priv);
void io_removehandler(...);               /* :78  同签名 */
uint8_t  inb (uint16_t port);             /* :130 */
uint8_t  cpu_readport(uint32_t port);     /* :152  == inb() */
void     outb(uint16_t port, uint8_t  val);   /* :154 */
uint16_t inw (uint16_t port);             /* :166 */
void     outw(uint16_t port, uint16_t val);   /* :177 */
uint32_t inl (uint16_t port);             /* :195 */
void     outl(uint16_t port, uint32_t val);   /* :206 */
```

内部表（`src/io.c:8-16`）：

```c
uint8_t  (*port_inb [0x10000][2])(uint16_t, void*);
uint16_t (*port_inw [0x10000][2])(uint16_t, void*);
uint32_t (*port_inl [0x10000][2])(uint16_t, void*);
void (*port_outb[0x10000][2])(uint16_t, uint8_t,  void*);
void (*port_outw[0x10000][2])(uint16_t, uint16_t, void*);
void (*port_outl[0x10000][2])(uint16_t, uint32_t, void*);
void *port_priv[0x10000][2];
```

> **内存开销警告**：32 位目标上这是
> 6 张表 × 65536 × 2 × 4B = 3MB，加 `port_priv` 512KB，共 **3.5MB 静态 RAM**。
> 裸机必须压缩（见 §5.5）。

### 5.2 分发语义

- **两级 handler**：同一端口可挂 2 个处理器（`[0]` 先注册，`[1]` 后注册）。
  `io_sethandler` 找第一个空槽（`io.c:53-75`）；`io_removehandler` 按
  `port_priv` 与 6 个函数指针**完全匹配**才清除（`io.c:90-121`）。
- **寄存器读**：`inb` 返回 `0xFF` 初值，对 `[0]`、`[1]` 两个 handler 依次
  **按位与**（`temp &= ...`，`io.c:132-137`）。因此两个设备可以「共同驱动」同一端口。
- **`inw`/`inl` 回退**：无 16/32 位 handler 时拆成两次 `inb`/`inw`（`io.c:174/203`）。
- **`outw`/`outl` 回退**：无宽 handler 时拆成两次 `outb`/`outw`（`io.c:191-192/219-220`）。
  注意：**若存在宽写 handler，则不再拆分**（`io.c:188-189/216-217`）。
- **未注册端口**：读返回 0xFF（`inb` 初值），写静默丢弃。
- `inb` 里还有 Amstrad 遗留逻辑 `amstrad_latch`（`io.c:139-144`），本配置可删。

### 5.3 AT + OPTi495 机型实际注册的设备与端口

下表从 `at_init()`（`src/model.c:482-494`）、`common_init()`（`src/model.c:327-336`）、
`opti495_init()`（`src/opti495.c:52-57`）、`keyboard_at_init()`、`nvr_init()`、
`cga_standalone_init()`、`gameport_init()`、`nmi_init()` 逐条提取：

| 端口（base/len） | 设备 | 注册函数（文件:行） | 读/写 handler | 备注 |
|---|---|---|---|---|
| 0x0000/0x10 | 8237 DMA1 | `dma_init` `src/dma.c:482` | `dma_read/dma_write` | 通道 0-3 |
| 0x0080/0x08 | DMA 页寄存器 | `dma_init` `src/dma.c:483` | `dma_page_read/write` | |
| 0x00C0/0x20 | 8237 DMA2 | `dma16_init` `src/dma.c:489` | `dma16_read/write` | 通道 4-7 |
| 0x0088/0x08 | DMA 页寄存器（高）| `dma16_init` `src/dma.c:490` | `dma_page_read/write` | 与 0x80 共享 handler |
| 0x0020/0x02 | 8259A PIC1 | `pic_init` `src/pic.c:180` | `pic_read/pic_write` | IRQ0-7 |
| 0x00A0/0x02 | 8259A PIC2 | `pic2_init` `src/pic.c:281` | `pic2_read/pic2_write` | IRQ8-15 |
| 0x0040/0x04 | 8254 PIT | `pit_init` `src/pit.c:642` | `pit_read/pit_write`（priv=`&pit`） | 通道 0-2 |
| 0x0060/0x05 | 8042 键盘控制器 | `keyboard_at_init` `src/keyboard_at.c:789` | `keyboard_at_read/write` | 0x60 数据、0x64 命令（含 A20） |
| 0x0070/0x02 | MC146818 RTC/NVR | `nvr_init` `src/nvr.c:484` | `readnvr/writenvr`（priv=nvr） | bit7 控制 NMI 掩码（`nvr.c:242`） |
| 0x0022/0x01 | OPTi 82C495 索引 | `opti495_init` `src/opti495.c:54` | `opti495_read/write` | 写索引到 0x22 |
| 0x0024/0x01 | OPTi 82C495 数据 | `opti495_init` `src/opti495.c:55` | `opti495_read/write` | 读写寄存器 0x20-0x2C |
| 0x03F0/0x06、0x03F7/0x01 | 8272 软驱控制器 | `fdc_add` `src/fdc.c:1375-1376` | `fdc_read/fdc_write` | 本配置无软盘，可桩 |
| 0x03F8/0x08 | COM1 | `serial1_init(0x3f8,4,1)` `src/serial.c:254` | `serial_read/write` | 可桩 |
| 0x02F8/0x08 | COM2 | `serial2_init(0x2f8,3,1)` `src/serial.c:280` | 同上 | 可桩 |
| 0x0378/0x03、0x0278/0x03 | LPT1/LPT2 | `lpt_init` `src/lpt.c:127-128` | `lpt1_read/write`、`lpt2_read/write` | 可桩 |
| 0x0200/0x08 | 游戏口 | `gameport_init` `src/gameport.c:195`（`device_add(&gameport_device)`） | `gameport_read/write` | 可桩 |
| 0x03D0/0x10 | CGA 寄存器 | `cga_standalone_init` `src/vid_cga.c:477` | `cga_in/cga_out`（priv=cga） | CRTC/模式/颜色/状态 |

另外：
- **`nmi_init()` 未在本机型调用**（`at_init` 里没有），所以端口 0xA0 **不会**
  挂 `nmi_write`（`src/nmi.c:12-16`）。0xA0 只有 PIC2 的 handler。
  AT 机的 NMI 掩码走 RTC 端口 0x70 bit7（`src/nvr.c:242`：`nmi_mask = ~val & 0x80`）。
- **Cyrix 端口冲突**：`cpu_set()`（`src/cpu.c:238-241`）在 `cpu_iscyrix` 为真时
  注册 0x22/0x02 给 Cyrix CCR，否则 `io_removehandler`。i386DX 不是 Cyrix，
  但**调用顺序**是 `cpu_set()`（`pc.c:409`）→ `model_init()`（`pc.c:418`）→
  `opti495_init()`，所以 Cyrix 分支不占用 0x22 时 OPTi 才能拿到第一槽。
  若换 Cyrix 型号，OPTi 会落到第二槽（`io.c:64-74`），行为变化。
- **`pic_init_elcrx()`（0x4D0/0x4D1）未调用**。

### 5.4 OPTi 495 的行为（`src/opti495.c`）

```c
static uint8_t optiregs[0x10]; static int optireg;      /* :8-9 */
opti495_write(addr, val):                               /* :11-38 */
  case 0x22: optireg = val;
  case 0x24: if (optireg in 0x20..0x2C) {
        optiregs[optireg-0x20] = val;
        if (optireg == 0x21) { cpu_cache_ext_enabled = val & 0x10; cpu_update_waitstates(); }
        if (optireg == 0x22) {                          /* Shadow RAM Control 1 */
            if (!(val & 0x80))
                mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);
            else
                mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
        }
  }
opti495_read(addr): case 0x24: 返回 optiregs[optireg-0x20]，否则 0xFF  /* :40-50 */
opti495_init(): io_sethandler(0x22,...); io_sethandler(0x24,...); optiregs[2]=0x80  /* :52-57 */
```

要点：
- `optiregs[0x22-0x20] = 0x80`（`:56`）**初值 = F0000 读 ROM、写 DRAM**
  （shadow RAM 关闭）。BIOS 可写 0x22=0x00 把 F0000-FFFFF 变成
  「读内部 DRAM（RAM）、写禁止」——此时 `_mem_state[0xF0000>>14..]` 变为
  `MEM_READ_INTERNAL|MEM_WRITE_DISABLED`，`ram_mid_mapping`（internal）会接管
  F0000 段的读，而 BIOS 的 external ROM mapping 被屏蔽。
  **移植时必须实现这套 shadow 切换逻辑，否则 BIOS 的 shadow 拷贝流程会失败。**
- `optireg == 0x21` 的 bit4 控制 `cpu_cache_ext_enabled` → 影响
  `cpu_update_waitstates()`（`src/cpu.c:2118`）里的取指/读写周期。

### 5.5 裸机端口表压缩建议

- 端口空间 65536 个，实际注册 **约 60 个**（上表合计）。
- 方案 A：**保留 2 级 handler 语义**，把 6 张 `[0x10000][2]` 表改成
  **区间表**（每条 `{base,size,inb,inw,inl,outb,outw,outl,priv}`，
  线性扫描或二分，约 30 条）——`inb/outb` 变成「遍历表 → 命中调用」。
  端口访问频率（IN/OUT 指令）远低于内存访问，线性扫描 30 条可接受。
- 方案 B：**直接 switch 分发**：`inb(port)` 按 `port` 值 switch
  （0x20/0x21 → `pic_read(port,NULL)`；0x40-0x43 → `pit_read`；…），
  编译成跳转表/二分，最快，但失去「设备动态注册」语义（对固定机型子集完全够用）。
- 方案 C：**位图+小表**：`uint8_t port_kind[0x10000]`（64KB）+ 约 30 项的
  handler 数组（`port_kind` 存索引），64KB RAM 可接受，查询 O(1)。
- 无论哪种，`io_sethandler` 的**参数签名与「后注册覆盖/双槽叠加」语义**建议保留，
  因为设备初始化代码大量调用它（见上表），改动面最小的方式是保持接口、
  只换内部存储。

---

## 6. CPU 型号表（`cpus_i386DX`）与 FPU 路径

### 6.1 `CPU` 结构字段（`src/cpu.h:87-103`）

```c
typedef struct {
        char name[32];              /* 显示名，如 "i386DX/16" */
        int cpu_type;               /* CPU_386DX = 4（cpu.h:16） */
        const FPU *fpus;            /* 可选 FPU 列表，本配置 fpus_80386 */
        int speed;                  /* 速度索引（用于 clocks[]/config），0 = 16MHz */
        int rspeed;                 /* 实际时钟频率（Hz） */
        int multi;                  /* 倍频（总线/CPU） */
        int pci_speed;              /* PCI 时钟（0 = 无 PCI） */
        uint32_t edx_reset;         /* 复位后 EDX 值（cpu_set_edx 写） */
        uint32_t cpuid_model;       /* CPUID 型号（0 = 无 CPUID） */
        uint16_t cyrix_id;          /* Cyrix 识别字（i386DX 为 0） */
        int cpu_flags;              /* CPU_SUPPORTS_DYNAREC(1) / CPU_REQUIRES_DYNAREC(2) */
        int mem_read_cycles, mem_write_cycles;     /* 内存周期 */
        int cache_read_cycles, cache_write_cycles; /* 缓存命中周期 */
        int atclk_div;              /* ISA 总线时钟分频 → isa_cycles（cpu.c:219） */
} CPU;
```

`FPU` 结构（`src/cpu.h:80-85`）：`{ const char *name; const char *internal_name;
const int type; }`，type 取 `FPU_NONE/FPU_8087/FPU_287/FPU_287XL/FPU_387/FPU_BUILTIN`
（`src/cpu.h:70-78`）。

### 6.2 `cpus_i386DX[]` 逐项解码（`src/cpu_tables.c:165-173`）

```c
CPU cpus_i386DX[] =
{
        /*i386DX*/
        {"i386DX/16",    CPU_386DX, fpus_80386, 0, 16000000, 1, 0, 0x0308, 0, 0, 0, 3,3,3,3, 2},
        {"i386DX/20",    CPU_386DX, fpus_80386, 1, 20000000, 1, 0, 0x0308, 0, 0, 0, 4,4,3,3, 3},
        {"i386DX/25",    CPU_386DX, fpus_80386, 2, 25000000, 1, 0, 0x0308, 0, 0, 0, 4,4,3,3, 3},
        {"i386DX/33",    CPU_386DX, fpus_80386, 3, 33333333, 1, 0, 0x0308, 0, 0, 0, 6,6,3,3, 4},
        {"",             -1,        0, 0, 0}
};
```

| 字段 | `cpus_i386DX[0]` 值 | 含义 | 影响 |
|---|---|---|---|
| `name` | `"i386DX/16"` | 显示名 | 状态栏 |
| `cpu_type` | `CPU_386DX`(4) | 类型 | `cpu_set()` 设 `is386=1`（`cpu.c:196`）、`is486=0`、`cpu_16bitbus=0`（`cpu.c:201`）、`has_vlb=0`（`:206`） |
| `fpus` | `fpus_80386` | 可选 FPU：`None`(FPU_NONE)、`387`(FPU_387)（`cpu_tables.c:43-48`） | `fpu=none` → `fpu_type=FPU_NONE` → `hasfpu=0`（`cpu.c:198`） |
| `speed` | `0` | 速度索引（16MHz） | 配置界面/`cpuspeed` |
| `rspeed` | `16000000` | 16 MHz | `cpu_s->rspeed`；`cpu_turbo_speed`；`setpitclock(models[...].rspeed)`（`pc.c:220/600`）→ PIT 周期 |
| `multi` | `1` | 倍频 | `cpu_busspeed = rspeed/multi`（`cpu.c:203`） |
| `pci_speed` | `0` | 无 PCI | `cpu.c:226-235` 走 else 分支（`pci_burst_time=1`） |
| `edx_reset` | `0x0308` | 复位后 EDX | `cpu_set_edx()`（`cpu.c:126`）→ BIOS 据此识别 CPU；**0x0308 = 386DX 步进/型号**（低字节 0x08 表示 DX） |
| `cpuid_model` | `0` | 无 CPUID 指令 | `CPUID=0`（`cpu.c:193`）→ `cpu_CPUID` 走 0F A2 未定义路径 |
| `cyrix_id` | `0` | 非 Cyrix | |
| `cpu_flags` | `0` | 不支持 dynarec | `cpu_use_dynarec` 配置项理论上可开，但 386 表 flags=0；`runpc` 仍按配置走（`pc.c:525`） |
| `mem_read_cycles` | `3` | | `cpu_update_waitstates` 的 `else` 分支（`cpu.c:2150-2160`） |
| `mem_write_cycles` | `3` | | 同上 |
| `cache_read_cycles` | `3` | | `cpu_cache_ext_enabled` 时用 |
| `cache_write_cycles` | `3` | | |
| `atclk_div` | `2` | ISA 时钟 = CPU/2 | `isa_cycles = cpu_s->atclk_div`（`cpu.c:219`）；`ISA_CYCLES(x)` 用于视频/ISA 时序 |

### 6.3 cfg 对应关系确认

- `model = "ami386dx"` → `models[]` 中 `{"[386DX] AMI 386DX clone", ROM_AMI386DX_OPTI495,
  "ami386dx", { {"Intel", cpus_i386DX}, {"AMD", cpus_Am386DX}, {"Cyrix", cpus_486DLC} },
  MODEL_GFX_NONE|MODEL_AT|MODEL_HAS_IDE, 1, 256, 1, at_opti495_init, NULL}`
  —— `src/model.c:217`
- `cpu_manufacturer = 0` → `models[model].cpu[0]` = `{"Intel", cpus_i386DX}`
- `cpu = 0` → `cpus_i386DX[0]` = **`"i386DX/16"`**（16 MHz）
- 结论：**cfg 的 `cpu_manufacturer=0` + `cpu=0` 对应 i386DX/16**（`src/cpu_tables.c:168`）
- model 表字段含义（`src/model.h:19-34`）：
  `flags`（`:29`）、`min_ram=1`（MB）、`max_ram=256`（MB）、`ram_granularity=1`（MB）
  —— 因此 cfg 里 `mem_size` 的合法值从 1 起、按 1MB 粒度；**`mem_size=1` 表示 1024KB**
  （`loadconfig` 在 `src/pc.c:752-754` 按模型约束；AT 且 granularity<128 时乘 1024）
- `MODEL_AT` 使 `at_init()` 里 `AT=1`（`model.c:484`），进而：
  `mem_add_bios` 走 AT 分支、`setpitclock(rspeed)`、`mem_a20_recalc` 用 32 位 rammask。

### 6.4 `cpu_set()` 对本配置的关键赋值（`src/cpu.c:182-437`）

| 变量 | 值 | 位置 |
|---|---|---|
| `cpu_s` | `&cpus_i386DX[0]` | `:191` |
| `CPUID` | `0` | `:193` |
| `cpuspeed` | `0`（`cpu_s->speed`，见 `:194`） | `:194` |
| `is8086` | `1`（`cpu_type > CPU_8088`） | `:195` |
| `is386` | `1` | `:196` |
| `is486` | `0` | `:197` |
| `hasfpu` | `0`（fpu=none） | `:198` |
| `cpu_iscyrix` | `0` | `:200` |
| `cpu_16bitbus` | `0` | `:201` |
| `cpu_multi` | `1` | `:204` |
| `has_vlb` | `0` | `:206` |
| `cpu_turbo_speed` | `16000000`；`cpu_nonturbo_speed=8000000`（`rspeed>=8M` 时取 8M） | `:208-214` |
| `isa_cycles` | `2` | `:219` |
| `cpu_rom_prefetch_cycles` | `rspeed/1000000 = 16`（`rspeed>8M`） | `:221-224` |
| `timing_*` | 见 §6.5 | `:408-437` |
| `x86_opcodes` 等 | `ops_386`/`ops_386_0f`；`x86_opcodes_d8_a16..df_a32` = `ops_nofpu_a16/a32` | `:246-330` |
| `timing_misaligned` | `0` | `:335` |
| `codegen_timing_set(&codegen_timing_486)` | 无条件调用 | `:292` |
| `io_sethandler/io_removehandler(0x22)` | `cpu_iscyrix=0` → remove | `:238-241` |
| `pclog("PCI burst=...")` | 日志，需要 `pci_burst_time/pci_nonburst_time` | `:236` |

### 6.5 `CPU_386DX` 的指令周期表（`src/cpu.c:408-437`）

```
timing_rr=2,  timing_rm=6,  timing_mr=7,  timing_mm=6,
timing_rml=6, timing_mrl=7,  timing_mml=6,
timing_bt=4,  timing_bnt=3, timing_int=0,
timing_int_rm=37, timing_int_v86=59, timing_int_pm=99, timing_int_pm_outer=119,
timing_iret_rm=22, timing_iret_v86=60, timing_iret_pm=38, timing_iret_pm_outer=82,
timing_call_rm=17, timing_call_pm=34, timing_call_pm_gate=52, timing_call_pm_gate_inner=86,
timing_retf_rm=18, timing_retf_pm=32, timing_retf_pm_outer=68,
timing_jmp_rm=12, timing_jmp_pm=27, timing_jmp_pm_gate=45
```
（与 `CPU_386SX` 完全相同；`timing_misaligned` 保持 `:335` 的 0。）

### 6.6 `fpu=none` 时 x87 指令如何工作

1. `fpu_get_type()`（`src/cpu.c:131-146`）在 `fpus_80386` 里用字符串匹配
   `"none"` → 返回 `FPU_NONE`；`hasfpu = (fpu_type != FPU_NONE) = 0`（`:198`）。
2. `cpu_set()` 的 `else` 分支（`:313-331`）把
   `x86_opcodes_d8_a16 .. x86_opcodes_df_a32` **全部**指向 `ops_nofpu_a16/ops_nofpu_a32`
   （表定义 `src/x87_ops.h:1111/1149`，全部 256 项都是同一个函数）。
3. `ops_386` 里的 `opESCAPE_d8_a16` 等（`src/x86_ops_fpu.h:1-71`）通过
   `x86_opcodes_d8_a16[(fetchdat >> 3) & 0x1f]` 二级分派 → 实际调用 `op_nofpu_a16`：
   ```c
   static int op_nofpu_a16(uint32_t fetchdat)      /* src/x87_ops.h:310-322 */
   {
       if (cr0 & 0xc) { x86_int(7); return 1; }    /* TS/EM 置位 → #NM(7) */
       else { fetch_ea_16(fetchdat); return 0; }   /* 无 FPU：仅消费 ModR/M 与 EA 字节 */
   }
   ```
   即：**`cr0 & 0xc == 0` 时 x87 指令等效于「带 EA 解析的 NOP」，不修改任何状态、
   不报错**（真实 387-less 机器上行为类似：指令被忽略）。
   若 BIOS 把 CR0.EM(bit2) 或 TS(bit3) 置位（在无 FPU 机器上 BIOS 通常会），
   则触发 `INT 7`（Device Not Available），BIOS 的 INT 7 处理程序会清 EM。
4. `opWAIT`（`src/x86_ops_fpu.h:73-82`）在 `(cr0 & 0xa) == 0xa` 时 `x86_int(7)`，
   否则只扣 4 周期。
5. 编译期：`386_ops.h:1461` 仍会 include 全量 `x87_ops.h`，所以
   **x87 解释器的所有函数体都会被编译进 flash**（约 230KB 源码量，
   编译后估计 60–100KB 代码）。若 flash 紧张，把 `x87_ops_arith.h`、
   `x87_ops_misc.h`、`x87_ops_loadstore.h` 的函数体 `#if 0` 掉，
   并把 `ops_fpu_*` 表项全部换成 `FPU_ILLEGAL_a16/a32`（`src/x87_ops.h:337-350`），
   即可删掉整套 x87（`fpu=none` 下行为不变，因为 `x86_opcodes_d*` 已指向 nofpu 表）。
   注意保留 `ops_nofpu_a16/a32` 与 `x87_gettag/x87_settag/x87_reset`
   （`x87_reset` 被 `resetx86` 调用）。

### 6.7 其它会被执行到的 CPU 特性判断

| 判断 | 本配置结果 | 位置 | 影响 |
|---|---|---|---|
| `is386` | 1 | `cpu.c:196` | `pc.c:523` 走 `exec386`；`resetx86` 设 `idt.limit=0x3ff` |
| `is486` | 0 | `cpu.c:197` | `cr0` 复位为 0（vs 486 的 1<<30）；`resetx86` `:610-613` |
| `hasfpu` | 0 | `cpu.c:198` | 见 §6.6 |
| `cpu_16bitbus` | 0 | `cpu.c:201` | `rammask` 用 32 位；`mem_add_bios` 高位映射基址 0xFFFE0000 |
| `cpu_iscyrix` | 0 | `cpu.c:200` | 不注册 0x22 Cyrix CCR |
| `cpu_has_feature(CPU_FEATURE_*)` | 全 0（`cpu_features` 在 386 分支不赋值，`cpu.c:12` 全局零初始化后未改；386 表也没有 feature 字段） | `cpu.h:149-162` | `op_0f` 的 0F 31/0F 30 等走 `ILLEGAL`/`x86illegal` |
| `CPUID` | 0 | `cpu.c:193` | 0F A2 → `opCPUID` 检查 `CPUID` 后多半 `ILLEGAL` |
| `cpu_use_dynarec` | 0（cfg） | `pc.c:525` | `runpc` 调 `exec386` 而非 `exec386_dynarec` |

---

## 7. 初始化调用链

### 7.1 顶层入口（Windows/wx 平台，仅作参考）

```
wx-sdl2.c:536   initpc(argc, argv);
wx-sdl2.c:537   resetpchard();
             ... 主循环 runpc()（wx-sdl2.c:204）
wx-sdl2.c:672/738/850  resetpchard()（重新配置/复位热键）
```

### 7.2 `initpc()`（`src/pc.c:232-378`）精确顺序

| 序 | 调用 | 行号 | 说明 |
|---|---|---|---|
| 1 | 解析命令行 `--config/--load_drive_*` | 240-290 | 可选 |
| 2 | `loadconfig(NULL)` | 294 | 读 `pcem.cfg` + 机型 cfg；设置 `model`、`romset`、`cpu_manufacturer`、`cpu`、`fpu_type`、`cpu_use_dynarec`、`mem_size`、`gfxcard` 等（`:682-875`） |
| 3 | `cpuspeed2=(AT)?2:1` | 299 | **注意：此时 `AT` 仍为 0**（`model_init` 尚未跑） |
| 4 | `device_init()` | 303 | 清设备表 |
| 5 | `initvideo()` | 305 | `buffer32 = create_bitmap(2048,2048)`（`video.c:1081`，16MB！）+ 启动 blit 线程（`:1115-1118`） |
| 6 | `mem_init()` | 306 | 分配 `readlookup2/writelookup2/page_lookup`（`mem.c:1421-1423`） |
| 7 | `loadbios()` | 307 | 分配 `rom=malloc(0x40000)`、读 64KB ROM、`biosmask=0xffff`（`mem_bios.c:57-73/328`） |
| 8 | `mem_add_bios()` | 308 | **此时 `AT==0`** → 只加 F0000-FFFFF 与 0xFFFE0000 的 ROM 映射 |
| 9 | `codegen_init()` | 310 | dynarec 初始化（可桩） |
| 10 | `timer_reset()` | 312 | `tsc=0`、`timer_head=NULL`、`timer_target=0` |
| 11 | `sound_reset()` | 313 | 可桩 |
| 12 | `io_init()` | 314 | 清空端口表 |
| 13 | `fdc_init()` | 315 | 软驱控制器内部状态（不含端口注册） |
| 14 | `disc_init()` / `fdi_init()` / `img_init()` | 316-318 | 磁盘镜像层，可删 |
| 15 | `loadnvr()` | 325 | 从 `*.nvr` 文件读 128B CMOS，可改内存 |
| 16 | `resetide()` | 326 | 无 IDE，可删/桩 |
| 17 | CD-ROM 初始化 | 327-356 | 可删 |
| 18 | `fullspeed()` | 358 | `setpitclock(models[model].cpu[cpu_manufacturer].cpus[cpu].rspeed)`（`:600`）→ **16000000 → PIT 周期** |
| 19 | `ali1429_reset()` | 359 | 与本机型无关，可删 |

### 7.3 `resetpchard()`（`src/pc.c:400-494`）精确顺序

| 序 | 调用 | 行号 | 说明 |
|---|---|---|---|
| 1 | `device_close_all()` | 402 | 关闭上次设备 |
| 2 | `mouse_emu_close()` | 403 | 可桩 |
| 3 | `device_init()` | 404 | |
| 4 | `timer_reset()` | 406 | **必须在所有 `timer_add` 之前** |
| 5 | `sound_reset()` | 407 | 可桩 |
| 6 | `io_init()` | 408 | **必须在所有 `io_sethandler` 之前** |
| 7 | `cpu_set()` | 409 | 绑 opcode 表、设 `is386/hasfpu/timing_*`；**必须在 `opti495_init` 之前**（0x22 端口归属） |
| 8 | `mem_alloc()` | 410 | `ram=malloc(mem_size*1024)`、`pages[]`、重建 mapping、A20 重算 |
| 9 | `fdc_init()` | 411 | |
| 10 | `disc_reset()/disc_load()` | 412-414 | 可删 |
| 11 | `if (!AT && ... ) mem_set_704kb()` | 416-417 | **AT=1 → 跳过** |
| 12 | **`model_init()`** | 418 | → `at_opti495_init()`（见 §7.4） |
| 13 | `mouse_emu_init()` | 419 | 可桩 |
| 14 | **`video_init()`** | 420 | 按 `gfxcard=CGA` 走 `device_add(video_cards[..].device)`（`video.c:904`）→ `cga_standalone_init()`（`vid_cga.c:459`）：`mem_mapping_add(0xB8000,0x8000,...)`、`io_sethandler(0x3D0,0x10,...)`、`timer_add(cga_poll)` |
| 15 | `speaker_init()` | 421 | 可桩 |
| 16 | `lpt1_device_init()` | 422 | 可桩 |
| 17 | `sound_card_init()` / GUS/GB/SSI2001/Voodoo | 429-437 | 全删 |
| 18 | `hdd_controller_init(hdd_controller_name)` | 438 | `"none"` → 不 `device_add`（`hdd.c:179-180`） |
| 19 | **`pc_reset()`** | 439 | `resetx86()`（`pc.c:212`）→ `dma_reset()`、`fdc_reset()`、`pic_reset()`、`serial_reset()`；`setpitclock(rspeed)`（AT） |
| 20 | `resetide()` | 441 | 可删 |
| 21 | `loadnvr()` | 443 | 可改内存 |
| 22 | `ali1429_reset()` | 449 | 可删 |
| 23 | `keyboard_at_reset()` | 451 | 键盘控制器复位（不改 A20） |
| 24 | `cpu_cache_int_enabled = cpu_cache_ext_enabled = 0` | 453 | 影响 `cpu_update_waitstates` |
| 25 | `image_close()` + CD-ROM 重开 | 457-488 | 可删 |
| 26 | `sound_update_buf_length()` | 490 | 可桩 |
| 27 | `cpu_set_turbo(1)` | 491 | `cpu_get_speed()` 返回 16MHz |
| 28 | `cycles = cycles_main = 0` | 493 | |

### 7.4 `model_init()` → `at_opti495_init()` → `at_init()` → `common_init()`

```c
/* src/model.c:870-879 */
void model_init()
{
        pclog("Initting as %s\n", model_getname());      /* :872 */
        AMSTRAD = AT = PCI = TANDY = MCA = 0;            /* :873 */
        ide_set_bus_master(NULL, NULL, NULL, NULL);      /* :874 */
        models[model].init();                            /* :876  → at_opti495_init */
        if (models[model].device)                        /* :877  本机型 device = NULL */
                device_add(models[model].device);
}

/* src/model.c:656-660 */
void at_opti495_init()
{
        at_init();          /* :658 */
        opti495_init();     /* :659  注册 0x22 / 0x24 */
}

/* src/model.c:482-494 */
void at_init()
{
        AT = 1;                                          /* :484 */
        common_init();                                   /* :485 */
        mem_add_bios();                                  /* :486 ← AT=1 时补 E0000-EFFFF */
        pit_set_out_func(&pit, 1, pit_refresh_timer_at); /* :487 */
        dma16_init();                                    /* :488 */
        keyboard_at_init();                              /* :489 */
        device_add(&nvr_device);                         /* :490 → nvr_init() */
        pic2_init();                                     /* :491 */
        device_add(&gameport_device);                    /* :492 → gameport_init() */
        nmi_mask = 0;                                    /* :493 */
}

/* src/model.c:327-336 */
void common_init()
{
        dma_init();                                      /* :329 → 0x00-0x0F, 0x80-0x87 */
        fdc_add();                                       /* :330 → 0x3F0-0x3F7（可为桩） */
        lpt_init();                                      /* :331 → 0x378-0x37A, 0x278-0x27A（可桩） */
        pic_init();                                      /* :332 → 0x20-0x21 */
        pit_init();                                      /* :333 → 0x40-0x43 + 3 个 timer */
        serial1_init(0x3f8, 4, 1);                       /* :334 → 0x3F8-0x3FF（可桩） */
        serial2_init(0x2f8, 3, 1);                       /* :335 → 0x2F8-0x2FF（可桩） */
}
```

各设备 init 的内部动作：

| 调用 | 内部动作（关键行） |
|---|---|
| `dma_init` `dma.c:480` | `io_sethandler(0x00,0x10,...)`、`io_sethandler(0x80,0x08,...)`、`dma_ps2.is_ps2=0` |
| `dma16_init` `dma.c:487` | `io_sethandler(0xC0,0x20,...)`、`io_sethandler(0x88,0x08,...)` |
| `fdc_add` `fdc.c:1373` | `io_sethandler(0x3F0,0x06,...)`、`io_sethandler(0x3F7,0x01,...)`、`fdc.pcjr=fdc.ps1=0` |
| `lpt_init` `lpt.c:125` | 2 个 `io_sethandler` |
| `pic_init` `pic.c:179` | `io_sethandler(0x20,0x02,...)` |
| `pic2_init` `pic.c:280` | `io_sethandler(0xA0,0x02,...)` |
| `pit_init` `pit.c:638` | `pit_reset(&pit)`、`io_sethandler(0x40,0x04,...)`、`timer_add(&pit.timer[0..2], pit_timer_over, &pit.pit_nr[i], 0)`、`pit_set_out_func(0→pit_irq0_timer, 1→pit_null_timer, 2→pit_speaker_timer)` |
| `serial1_init(0x3f8,4,1)` `serial.c:251` | `io_sethandler(0x3F8,0x08,...)`（IRQ4） |
| `serial2_init(0x2f8,3,1)` `serial.c:277` | `io_sethandler(0x2F8,0x08,...)`（IRQ3） |
| `keyboard_at_init` `keyboard_at.c:785` | `memset(&keyboard_at)`、`io_sethandler(0x60,0x05,...)`、`keyboard_at_reset()`、设 `keyboard_send/keyboard_poll` 函数指针、`timer_add(&keyboard_at.send_delay_timer, keyboard_at_poll, NULL, 1)` |
| `nvr_init` `nvr.c:479` | `malloc(nvr)`、`io_sethandler(0x70,0x02,...)`、`timer_add(&nvr->rtc_timer,nvr_rtc,1)`、`timer_add(&nvr->onesec_timer,nvr_onesec,1)`、`timer_add(&nvr->update_end_timer,nvr_update_end,0)` |
| `gameport_init` `gameport.c:191` | `malloc(gameport)`、`io_sethandler(0x200,0x08,...)` |
| `opti495_init` `opti495.c:52` | `io_sethandler(0x22,0x01,...)`、`io_sethandler(0x24,0x01,...)`、`optiregs[2]=0x80` |
| `cga_standalone_init` `vid_cga.c:459` | `malloc(cga)`、`malloc(vram 0x4000)`、`cga_comp_init()`、`timer_add(&cga->timer,cga_poll,1)`、`mem_mapping_add(0xB8000,0x8000,...)`、`io_sethandler(0x3D0,0x10,...)`、`cgapal_rebuild()` |
| `pc_reset` `pc.c:210` | `resetx86()`、`dma_reset()`、`fdc_reset()`、`pic_reset()`、`serial_reset()`、`setpitclock(rspeed)` |

### 7.5 裸机版建议调用顺序（去宿主、去外设）

```c
/* ---- 一次性初始化 ---- */
device_init();                 /* 设备表 */
mem_init();                    /* TLB/page 表（或自研等价物） */
loadbios_embedded();           /* 把 64KB ROM 数组直接设给 rom/biosmask，替代 loadbios() */
mem_add_bios();                /* 注意：只调一次！见下方警告 */
codegen_init_stub();           /* 空 */
timer_reset();                 /* 先 reset 再 add */
io_init();                     /* 先清表再注册 */
cpu_set();                     /* 必须在 opti495_init 之前占用 0x22 */
mem_alloc();                   /* ram/pages/mapping */
model_init();                  /* at_opti495_init -> at_init -> common_init -> opti495_init */
video_init();                  /* CGA：B8000 映射 + 0x3D0 端口 */
loadnvr_mem();                 /* 128B CMOS 用内存镜像 */
pc_reset();                    /* resetx86 等（含 setpitclock） */
keyboard_at_reset();
cpu_cache_int_enabled = cpu_cache_ext_enabled = 0;
cpu_set_turbo(1);
cycles = 0;

/* ---- 主循环：每 10ms 调用一次 ---- */
while (1) {
    exec386(cpu_get_speed()/100);   /* 16MHz/100 = 160000 周期 ≈ 10ms */
    keyboard_process();             /* 若有串口/按键注入 */
    /* 此处可把 CGA 帧缓冲刷到 LCD */
    /* 若需要按真实时间推进：用硬件定时器校准 cycles */
}
```

> **警告 1：`mem_add_bios()` 不要调用两次。**
> `mem_mapping_add()`（`mem.c:1236-1274`）把同一 `mem_mapping_t*` 重复挂入链表时，
> 会因 `dest->next = mapping; mapping->next = NULL` 把链表截断
> （第二次挂入 `bios_mapping[0]` 会把原链尾指向它并清空它的 next，
> 于是 E0000 的 4 个 mapping 被移出链表；继续挂入 `bios_mapping[4]` 时又会把链
> 截断回 `bios_mapping[4..7]`）。PCem 自己就存在这个重复调用
> （`pc.c:308` 一次 + `model.c:486` 一次），实际运行时 E0000 映射之所以「看起来
> 正常」，是因为 `mem_mapping_recalc()` 在挂入的瞬间已把 `read_mapping[]` 填好，
> 而后续 recalc 不再覆盖 E0000 区间。**裸机版应只调用一次**（放在 `AT=1` 之后），
> 避免链表损坏。

> **警告 2：`cpu_set()` 与 `io_init()` 的顺序。**
> `cpu_set()` 的 `io_removehandler(0x22,0x02,cyrix_read...)`（`cpu.c:238-241`）
> 必须在 `opti495_init()` 的花括号之前完成（本顺序满足），否则 `opti495_init`
> 会把 0x22 挂到错误槽位。

> **警告 3：`timer_reset()` 必须在任何 `timer_add()` 之前。**
> `timer_reset()`（`timer.c:116-122`）只清 `timer_head/timer_target/tsc`，
> 不遍历已有 timer；若先 `timer_add` 再 `timer_reset`，那些 timer 会残留在
> 已被丢弃的链表里。

> **警告 4：`io_init()` 必须在所有 `io_sethandler()` 之前**，
> 否则先前注册的 handler 会被清空。

> **警告 5：`mem_alloc()` 必须在 `model_init()` 之前**（`at_init` 里的
> `mem_add_bios()` 与 `opti495` 的 `mem_set_mem_state` 都依赖已建立的 mapping 表），
> 且 `loadbios()` 必须在 `mem_add_bios()` 之前（`rom` 指针非空）。

### 7.6 复位链（运行时）

```
pc_reset()            src/pc.c:210
 ├─ resetx86()        src/808x.c:600
 │   ├─ use32/stack32/cpu_cur_status/msw/cr0/cr4/eflags/cgate32 清零
 │   ├─ AT: loadcs(0xF000); cpu_state.pc = 0xFFF0; rammask = 0xFFFFFFFF  (:619-624)
 │   ├─ idt.base=0; idt.limit=0x3FF(is386)                              (:631-632)
 │   ├─ cpu_state.flags = 2                                             (:633)
 │   ├─ EAX..ESP = 0                                                    (:634)
 │   ├─ makeznptable(); resetreadlookup(); makemod1table()              (:635-637)
 │   ├─ FETCHCLEAR(); x87_reset(); cpu_set_edx(); mmu_perm=4            (:638-641)
 │   ├─ x86seg_reset()                                                  (:642)
 │   ├─ codegen_reset()                                                 (:643)
 │   └─ x86_was_reset = 1; cpu_state.smbase = 0x30000                   (:644-645)
 ├─ dma_reset() / fdc_reset() / pic_reset() / serial_reset()
 └─ setpitclock(models[model].cpu[cpu_manufacturer].cpus[cpu].rspeed)   (AT)
```

第一次取指：`cs=0xF000<<4=0xF0000`，`pc=0xFFF0` → 物理 `0xFFFF0`，
`fastreadl(0xFFFF0)` → `getpccache(0xFFFF0)` → `_mem_exec[0xFFFF0>>14]=_mem_exec[0x3F]`
由 `bios_mapping[7]`（base 0xFC000, exec=`rom+0xC000`）提供 →
读到 `rom[0xFFF0..0xFFF3]`（BIOS 复位向量 JMP）。

---

## 8. 宿主依赖清单

### 8.1 日志/致命错误

| 符号 | 定义 | 宿主依赖 | 本配置是否必需 |
|---|---|---|---|
| `pclog` | `src/pc.c:90-110` | `fopen(logs_path/pcem.log,"wt")` + `vsprintf` + `fputs`；**`RELEASE_BUILD` 时整函数为空**（`:92-109`） | 否（建议空实现或串口） |
| `fatal` | `src/pc.c:112-134` | 写日志 + `savenvr()` + `dumppic()` + `dumpregs()` + `exit(-1)` | **是**（被调用时不能崩；建议串口打印后 `NVIC_SystemReset`） |
| `warning` | `src/ibm.h:402` 声明；实现待查（`wx-common.c` 等） | 同 pclog | 否 |
| `x86abort` | `src/x86seg.c:39-60` | 同 fatal | 否（可改串口） |
| `dumpregs` | `src/808x.c:479-597` | `chdir(logs_path)`、`fopen("ram.dmp"/"rram.dmp"/"rram4.dmp")`、`fwrite`、`pclog`；`#ifndef RELEASE_BUILD` 包住 dump 段 | 否（可只保留 printf） |

> 注意：`fatal()` 调用 `savenvr()`（`nvr.c`，写文件）、`dumppic()`（`pic.c`）、
> `dumpregs()`。裸机版建议把 `fatal` 换成「串口打印 + 停止/复位」，
> 不调用这三个函数。

### 8.2 文件 IO

| 位置 | 用途 | 必需性 | 替代 |
|---|---|---|---|
| `rom.c:9-25` `romfopen` | 按 `roms_paths` 找 ROM 文件 | **改写** | 直接返回内存流或删掉，ROM 内嵌 flash |
| `mem_bios.c:57+` `loadbios` | 读 BIOS/字体/FDC ROM | **改写** | 只保留 `rom=malloc(0x40000)`、`memset`、`biosmask=0xffff`、把 64KB 常量数组拷进 `rom` |
| `video.c:920-1000+` `loadfont` | 读字体 ROM | 否 | CGA 用内置 `cga_font`（`vid_cga.c`），不调 loadfont |
| `nvr.c:274+` `loadnvr` / `savenvr` | 读/写 `*.nvr` | 否 | 静态 128B 数组 + 固定初值 |
| `mem_bios.c:9-16` `romfread` | 包装 `fread` | 随 loadbios 改写 | — |
| `config.c` | `pcem.cfg` 读写 | 否 | 硬编码配置 |
| `paths.c` | 路径拼接 | 否 | 删除 |
| `808x.c:491-525` dump | `ram.dmp` 等 | 否 | 删除 |

### 8.3 动态内存

| 位置 | 分配 | 大小 | 必需性 |
|---|---|---|---|
| `mem.c:1421-1423` | `readlookup2`、`writelookup2`、`page_lookup` | 各 4MB（ARM32） | **必须替换/缩小**（见 §4.7） |
| `mem.c:1435-1447` | `ram`、`byte_dirty_mask`、`byte_code_present_mask`、`pages` | 1MB + 128KB + 128KB + 28KB | `ram` 必需；dirty mask 可删 |
| `mem_bios.c:70` | `rom` | 256KB（实际用 64KB） | 必需（或指向 flash） |
| `vid_cga.c:462/471` | `cga` 结构 + 4KB vram | 约 4KB + 结构 | 必需 |
| `video.c:1105/1109` | `video_15to32`、`video_16to32` | 各 256KB | 否（CGA 不用 15/16bpp 转换） |
| `nvr.c:481` | `nvr` | 小 | 可静态分配 |
| `gameport.c:191`/`sound_*`/`fdc.c` | 各自结构 | 小 | 可桩 |

> 若用 newlib 的 `malloc`，在裸机上需提供 `_sbrk` 与堆区；
> 更简单的是把上述结构体改为静态分配（`static cga_t cga; static nvr_t nvr;` 等）。

### 8.4 定时器（PCem 自带的软件定时器——**无宿主依赖**）

`timer.c`（全文 134 行）只依赖 `<string.h>`（`memset`）、`pclog`、`fatal`，
以 `tsc`（CPU 周期）为时间基准：
- `timer_add()`（`:124`）、`timer_enable()`（`:12`）、`timer_disable()`（`:65`）
- `timer_process()`（`:97`）：在 `exec386` 末尾按 `timer_target` 调用（`386.c:303-304`）
- `timer_advance_u64()`/`timer_set_delay_u64()`（`timer.h:61-85`）为 inline

> 裸机需要保证 `tsc` 递增（`exec386` 内 `:291` 用 `ins_cycles` 累加）。
> `timer_target` 是 32 位，`tsc` 是 64 位，比较时取低 32 位（`TIMER_VAL_LESS_THAN_VAL`）。

### 8.5 线程 / 显示 / 输入平台层

| 依赖 | 位置 | 必需性 | 替代 |
|---|---|---|---|
| `thread_create/thread_kill/thread_create_event/...` | `video.c:1115-1118/1123-1126`、`thread.h`、`thread-pthread.c`、`wx-thread.c` | 否 | 删除 blit 线程，改为同步 `blit` 到 LCD |
| `create_bitmap/destroy_bitmap` | 声明 `video.h:10/109`，实现在 `wx-sdl2-video.c:63-75` | **是**（`video.c:1081` 调用） | 自写：`buffer32` 用 `static uint32_t frame[W*H]` + 行指针数组；**尺寸必须从 2048×2048 降下来**（16MB → 例如 640×400×4 = 1MB） |
| `video_blit_memtoscreen(x,y,y1,y2,w,h)` | `video.c:1167`，CGA 在 `cga_poll` 中调用 | **是**（或替换） | 改成往 LCD 帧缓冲拷贝 |
| `video_wait_for_buffer()` | `video.c:1160`，CGA 在 `cga_poll:156` 调用 | **是**（或空） | 空实现即可 |
| `startblit()` / `endblit()` | `pc.c:521/540`（`runpc`） | 否 | 空 |
| `updatewindowsize(x,y)` | `vid_cga.c` 调用 1 处 | 否 | 空 |
| `set_window_title` | `pc.c:588` | 否 | 空 |
| `keyboard_poll_host()` | 声明 `plat-keyboard.h:8`，实现 `wx-sdl2-keyboard.c:16` | 否 | 空（键盘输入改为串口注入） |
| `keyboard_process()` | `keyboard.c:411` | 可选 | 保留（处理 `keyboard_send` 的扫描码队列） |
| `mouse_poll_host/mouse_get_mickeys/joystick_poll` | `pc.c:146-148/539` | 否 | 全删 |
| `savenvr/dumppic/sound_speed_changed` | `fatal` 内 | 否 | 删 |

### 8.6 声音（可整体去掉）

- `pit_speaker_timer`（`pit.c:617`）调用 `speaker_update()`（`sound_speaker.c:14`），
  后者读写 `sound_pos_global`/`pit.l[2]` 等 → 需要 `sound.c` 的全局。
- `pc.c:313` 调 `sound_reset()`，`:421` 调 `speaker_init()`。
- 最小替代：`void speaker_update(void){}`、`void sound_reset(void){}`、
  `void speaker_init(void){}`、`void sound_speed_changed(void){}`，
  并在 `ibm.h` 中不再引用声卡枚举。

### 8.7 时间 / libc

| 依赖 | 位置 | 说明 |
|---|---|---|
| `time()` / `localtime()` | `src/rtc.c`（`time_update`） | 需要 newlib 的 RTC 支持或固定时间；CMOS 时间初始值可用固定日期 |
| `chdir()`、`<unistd.h>` | `src/808x.c:12/491` | 裸机无此头文件，删除 dump 段与 include |
| `strcasecmp()` | `src/pc.c:240` | POSIX，newlib 提供 `strcasecmp`（或改 `strcmp`） |
| `vsprintf/sprintf/strcpy/strcat/memset/memcpy` | 多处 | newlib 提供 |
| `FILE*/fopen/fread/fwrite/getc/fseek/fclose` | rom/nvr/mem_bios/dumpregs | newlib 提供（重定向到内存/半主机）；本配置大部分可删 |
| `<math.h>`、`<fenv.h>` | `src/x87_ops.h:1-2` | newlib 提供；`fesetround` 在 M4F 上可用（软/硬浮点取决于工具链）；`fpu=none` 时运行期不进入 x87 指令，仅需编译通过 |
| `int64_t` 除法 | `src/386_common.c:203-242`（`divl/idivl`）、`x87` | 由 libgcc `__aeabi_ldivmod` 提供；注意链接 `libgcc` |

### 8.8 宿主依赖汇总（按“运行时是否必需”分类）

| 类别 | 必需 | 可删除 |
|---|---|---|
| 日志 | — | `pclog`（可空）、`dumpregs` dump 段、`x86abort` |
| 致命错误 | `fatal` 等价物（不能崩） | 其内部的 `savenvr/dumppic/dumpregs` |
| 文件 IO | ROM 内容（可内嵌） | `romfopen`、`loadbios` 磁盘分支、`loadfont`、`loadnvr/savenvr`、`config.c`、`paths.c` |
| 内存 | `ram`（1MB）、`rom`（64KB） | 12MB TLB/页表（替换）、dirty mask |
| 定时器 | `timer.c`（纯软件，保留） | — |
| 线程 | — | `thread_*`、blit 线程 |
| 显示 | `buffer32` + blit 等价物（缩尺寸） | `wx-sdl2*`、`video.c` 的 40+ 显卡 |
| 输入 | — | `keyboard_poll_host`、`mouse_*`、`joystick_*` |
| 声音 | — | 全部 `sound_*` |
| 时间 | RTC 初值（可用常量） | `time()/localtime()` 可替换为固定值 |
| libc | `memcpy/memset/sprintf/strcmp` 等 | `chdir/unistd.h` |

---

## 附录 A：符号速查（符号 → 定义位置）

| 符号 | 定义 | 类型 |
|---|---|---|
| `cpu_state` | `src/x86.h:62-124` | 全局结构 |
| `EAX..EDI`、`AL..BH`、`CS/DS/ES/SS/FS/GS`、`cs/ds/es/ss/gs` | `src/x86.h:4-27/138-149` | 宏 |
| `cycles`（`cpu_state._cycles`） | `src/x86.h:128` | 宏 |
| `msw`、`cr0` | `src/x86.h:131-132` | 宏 |
| `CPL`、`IOPL`、`IOPLp` | `src/x86.h:151/173/175` | 宏 |
| `ABRT_NONE/GEN/TS/NP/SS/GPF/PF`、`ABRT_MASK`、`ABRT_EXPECTED` | `src/x86.h:258-278` | 枚举 |
| `gdt/ldt/idt/tr` | `src/386_common.c:7` | 全局 |
| `cr2/cr3/cr4` | `src/386_common.c:9` | 全局 |
| `dr[8]` | `src/386_common.c:10` | 全局 |
| `sysenter_cs/eip/esp` | `src/386_common.c:12-13` | 全局 |
| `use32`、`stack32`、`optype`、`trap`、`rmdat`、`eal_r/eal_w` | `src/386_common.c:15-23` | 全局 |
| `nmi_enable`、`cpl_override`、`fpucount`、`cpu_cur_status` | `src/386_common.c:25-31` | 全局 |
| `pccache/pccache2` | `src/386_common.c:33-34` | 全局 |
| `readlookup2`、`writelookup2`、`readlookup[256]`、`writelookup[256]`、`readlookupp`、`writelookupp`、`readlnext`、`writelnext` | `src/ibm.h:27-32`（tentative） | 全局 |
| `ram`、`rom`、`romext` | `src/mem.c:46-47`（`ram` 在 `ibm.h:23` 也有 tentative） | 全局 |
| `rammask` | `src/ibm.h:25`（tentative，写于 `mem.c:1516-1532`） | 全局 |
| `mem_size`、`biosmask` | `src/mem.c:41-42` | 全局 |
| `read_mapping[0x40000]`、`write_mapping`、`_mem_exec`、`_mem_state` | `src/mem.c:25-28` | static 全局 |
| `ram_low_mapping`、`ram_high_mapping`、`ram_mid_mapping`、`ram_remapped_mapping` | `src/mem.c:31-34` | 全局 |
| `bios_mapping[8]`、`bios_high_mapping[9]` | `src/mem.c:35-36` | 全局 |
| `pages`、`page_lookup` | `src/mem.c:22-23` | 全局 |
| `byte_dirty_mask`、`byte_code_present_mask` | `src/mem.c:49-50` | 全局 |
| `ff_array[0x1000]` | `src/mem.c:39` | static（取指失败填充） |
| `purgable_page_list_head`、`purgeable_page_count` | `src/mem.c:906-907` | 全局 |
| `mmu_perm`、`mmuflush` | `src/mem.c:57-58` | 全局 |
| `mem_a20_key`、`mem_a20_alt` | `src/mem.c:1371` | 全局 |
| `get_phys_virt`、`get_phys_phys` | `src/mem.c:1534` | 全局 |
| `mem_logical_addr` | `src/mem.c:52` | 全局 |
| `cachesize` | `src/mem.c:44` | 全局（TLB 环形表大小） |
| `port_inb/port_inw/port_inl/port_outb/port_outw/port_outl/port_priv` | `src/io.c:8-16` | 全局 |
| `cgamode/cgastat/cgacol/hsync/lpt2dat/sw9/t237` | `src/io.c:125-129` | 遗留全局 |
| `TIMER_USEC`、`timer_target`、`timer_head` | `src/timer.c:5-10` | 全局 |
| `pic_intpending` | `src/pic.c:9` | 全局 |
| `pic`、`pic2` | `src/ibm.h:159`（tentative） | 全局 |
| `pic_current[16]` | `src/pic.c:328` | 全局 |
| `pit`、`pit2` | `src/ibm.h:108`（tentative） | 全局 |
| `dma[8]`、`dmapages[16]` | `src/ibm.h:137`、`dma.c` | 全局 |
| `ppi` | `src/ibm.h:146` | 全局 |
| `nmi`、`nmi_auto_clear`、`oldcpl`、`tempc`、`output`、`timetolive`、`ins`、`easeg`、`oldss`、`x86_was_reset`、`nmi_mask` | `src/808x.c:29-44/329/599`、`src/nmi.c:5` | 全局 |
| `insc` | `src/pc.c:76` | 全局 |
| `hasfpu`、`romset`、`gfxcard`、`cpuspeed`、`readflash`、`ppispeakon`、`gated/speakval/speakon`、`hdc[7]`、`keybsenddelay`、`discfns[2][256]`、`driveempty[2]` | `src/ibm.h:276-384`（tentative） | 全局 |
| `tsc` | `src/cpu.c:104` | 全局 |
| `cpu_features`、`cpu_s`、`cpu_multi`、`cpu_iscyrix`、`cpu_16bitbus`、`cpu_busspeed`、`cpu_use_dynarec`、`cpu_cyrix_alignment`、`cpu_CR4_mask` | `src/cpu.c:12/85-93` | 全局 |
| `cpu_cycles_read/read_l/write/write_l`、`cpu_prefetch_cycles/width/mem_prefetch_cycles/rom_prefetch_cycles`、`cpu_waitstates`、`cpu_cache_int_enabled/ext_enabled` | `src/cpu.c:95-98` | 全局 |
| `is386`、`is486`、`CPUID`、`is8086` | `src/cpu.c:100-102`、`src/808x.c:41` | 全局 |
| `timing_rr/mr/mrl/rm/rml/mm/mml/bt/bnt`、`timing_int*`、`timing_iret*`、`timing_call*`、`timing_retf*`、`timing_jmp*`、`timing_misaligned` | `src/cpu.c:106-116` | 全局 |
| `isa_cycles` | `src/cpu.c:17` | 全局 |
| `x86_opcodes`、`x86_opcodes_0f`、`x86_opcodes_d8_a16..df_a32`、`x86_opcodes_REPE/REPNE/3DNOW` | `src/cpu.c:43-63` | 全局指针 |
| `x86_dynarec_opcodes*` | `src/cpu.c:21-41` | 全局指针（dynarec 用） |
| `ops_386`、`ops_386_0f`、`ops_286*`、`ops_fpu_*`、`ops_nofpu_*`、`ops_REPE`、`ops_REPNE`、`ops_3DNOW` | `src/386_dynarec.c:231-235` 编译 `386_ops.h` | 全局表 |
| `dynarec_ops_*` | `src/386_dynarec_ops.c:53-58` | 全局表 |
| `ops_808x_*` | `src/808x.c:1117` 编译 `8087.h` | 全局表 |
| `cpu_block_end`、`cpu_end_block_after_ins`、`cpu_recomp_*`、`inrecomp`、`cycles_main` | `src/386_dynarec.c:21-25/241/569` | 全局 |
| `codegen_in_recompile`、`recomp_page`、`codegen_flat_ds/ss`、`cpu_recomp_blocks/ins/full_ins`、`cpu_new_blocks`、`cpu_recomp_flushes/evicted/reuse/removed` | `src/codegen.c:75`、`src/codegen_block.c:21/31-40` | 全局（需桩） |
| `x87_pc_off/x87_op_off/x87_pc_seg/x87_op_seg` | `src/x87.h:6-7`（tentative） | 全局 |
| `x87_gettag/x87_settag/x87_dumpregs/x87_reset` | `src/x87.c:27/47/64/93` | 函数 |
| `makeznptable`、`makemod1table` | `src/808x.c:431/338` | 函数 |
| `znptable8[256]`、`znptable16[65536]`、`mod1add[2][8]`、`mod1seg[8]` | `src/808x.c`（静态表，`makeznptable/makemod1table` 填充） | 表 |
| `pic_updatepending` | `src/pic.c:11` | 函数 |
| `picint/picintc/picintlevel/picinterrupt/pic_reset` | `src/pic.c:330/373/349/400/31` | 函数 |
| `setpitclock`、`pit_set_out_func`、`pit_irq0_timer`、`pit_refresh_timer_at`、`pit_speaker_timer`、`pit_init` | `src/pit.c:34/563/572/611/617/638` | 函数 |
| `dma_init/dma16_init/dma_reset/dma_channel_read` | `src/dma.c:480/487/38/513` | 函数 |
| `nvr_init/loadnvr/savenvr/nvr_rtc/nvr_onesec` | `src/nvr.c:479/274/`…`/86/155` | 函数 |
| `keyboard_at_init/keyboard_at_reset/keyboard_at_write/keyboard_at_read` | `src/keyboard_at.c:785/759/`…`/`…` | 函数 |
| `keyboard_send/keyboard_poll` | `src/keyboard.c:387-388` | 函数指针 |
| `keyboard_process`、`keyboard_send_scancode`、`keyboard_set_scancode_set` | `src/keyboard.c:411/467/`…` | 函数 |
| `cga_standalone_init/cga_init/cga_poll/cga_device` | `src/vid_cga.c:459/453/130/574` | 函数/设备 |
| `video_init/initvideo/video_blit_memtoscreen/video_wait_for_buffer` | `src/video.c:733/1077/1167/1160` | 函数 |
| `buffer32`、`BITMAP` | `src/video.c:908`、`src/video.h:1-6` | 全局/类型 |
| `device_init/device_add/device_close_all` | `src/device.c:14/19/45` | 函数 |
| `romfopen` | `src/rom.c:9` | 函数 |
| `loadbios` | `src/mem_bios.c:57` | 函数 |
| `pclog/fatal` | `src/pc.c:90/112` | 函数 |
| `resetx86/softresetx86/dumpregs/refreshread` | `src/808x.c:600/648/479/74` | 函数 |
| `x86seg_reset/x86_doabrt/x86gpf/x86gpf_expected/loadcs/loadseg/pmodeint/pmoderetf/pmodeiret/loadcscall/loadcsjmp/taskswitch286/x86_smi_enter/x86_smi_leave/sysenter/sysexit` | `src/x86seg.c:83/93/164/170/501/315/1673/1382/2061/939/623/2435/3045/3158/2892/2925` | 函数 |
| `x86_int/x86_int_sw/x86_int_sw_rm/x86illegal/checkio/divl/idivl` | `src/386_common.c:36/89/136/167/179/203/223` | 函数 |
| `exec386` | `src/386.c:148` | 函数 |
| `exec386_dynarec` | `src/386_dynarec.c:570` | 函数（本配置不用） |
| `execx86` | `src/808x.c:1119` | 函数（本配置不用） |
| `cpu_set/cpu_set_edx/x86_setopcodes/cpu_update_waitstates/cpu_get_speed/cpu_set_turbo` | `src/cpu.c:182/126/2110/2118/2190/2166` | 函数 |
| `fpu_get_type/fpu_get_internal_name` | `src/cpu.c:131/148` | 函数 |
| `common_init/at_init/at_opti495_init/model_init` | `src/model.c:327/482/656/870` | 函数 |
| `opti495_init` | `src/opti495.c:52` | 函数 |
| `mem_init/mem_alloc/mem_add_bios/mem_set_mem_state/mem_a20_recalc/mem_mapping_add/mem_mapping_recalc` | `src/mem.c:1419/1431/1345/1334/1516/1236/1187` | 函数 |
| `getpccache/mmutranslatereal/addreadlookup/addwritelookup/flushmmucache*` | `src/mem.c:429/227/358/390/83-187` | 函数 |
| `readmembl/wl/ll/ql`、`writemembl/wl/ll/ql` | `src/mem.c:455/498/598/708/474/542/647/745` | 函数 |
| `inb/outb/inw/outw/inl/outl/io_init/io_sethandler/io_removehandler` | `src/io.c:130/154/166/177/195/206/18/41/78` | 函数 |
| `timer_add/timer_enable/timer_disable/timer_process/timer_reset` | `src/timer.c:124/12/65/97/116` | 函数 |

---

## 附录 B：移植与构建坑

### B.1 头文件里定义变量（依赖 `-fcommon`）

PCem 的 Makefile（`Makefile.mingw-wx-sdl2:7`）**没有** `-fcommon`，
依赖其 GCC 版本默认的 `-fcommon` 行为（tentative definition 合并）。
arm-none-eabi-gcc 10+ 默认 `-fno-common` → 多编译单元会 `multiple definition`。

必须处理（`extern` 化 + 单一 .c 定义）的清单：

| 头文件与行 | 定义内容 |
|---|---|
| `src/ibm.h:23` | `uint8_t *ram;`（与 `mem.c:46` 重复） |
| `src/ibm.h:25` | `uint32_t rammask;` |
| `src/ibm.h:27-32` | `int readlookup[256], readlookupp[256]; uintptr_t *readlookup2; int readlnext; int writelookup[256], writelookupp[256]; uintptr_t *writelookup2; int writelnext;` |
| `src/ibm.h:108` | `PIT pit, pit2;` |
| `src/ibm.h:137` | `dma_t dma[8];` |
| `src/ibm.h:146` | `PPI ppi;` |
| `src/ibm.h:159` | `PIC pic, pic2;` |
| `src/ibm.h:163-164` | `char discfns[2][256]; int driveempty[2];` |
| `src/ibm.h:168` | `int GAMEBLASTER, GUS, SSI2001, voodoo_enabled;` |
| `src/ibm.h:276-277` | `int hasfpu; int romset;` |
| `src/ibm.h:335/337` | `int gfxcard; int cpuspeed;` |
| `src/ibm.h:341` | `int readflash;` |
| `src/ibm.h:351/356` | `int ppispeakon; int gated,speakval,speakon;` |
| `src/ibm.h:381/384` | `PcemHDC hdc[7]; int keybsenddelay;` |
| `src/x86.h:62-124` | `struct {...} cpu_state;`（**核心**，几乎每个编译单元都 include） |
| `src/x86.h:334-342` | `struct {...} cyrix;` |
| `src/x87.h:6-7` | `uint32_t x87_pc_off,x87_op_off; uint16_t x87_pc_seg,x87_op_seg;` |

处理办法（三选一）：
1. 编译加 `-fcommon`（最省事，GCC 仍支持）；
2. 把这些声明改为 `extern`，并在一个 `globals.c` 里定义；
3. 每个头文件用 `#ifdef XXX_MAIN` 包住定义、其他处 `extern`。

> 注意：`-fcommon` 只是让链接器合并，**不保证**零初始化与重复定义的所有权，
> 对 `cpu_state` 这种大量 inlined 访问的结构建议方案 2/3 以避免编译器优化歧义。

### B.2 内存预算（8MB SDRAM 的硬约束）

| 项 | PCem 原始（32 位宿主） | 8MB SDRAM 可行？ | 建议改造后 |
|---|---|---|---|
| `readlookup2` | 4MB | **否** | 272 项 × 4B ≈ 1.1KB（只覆盖 0..0x10FFFF） |
| `writelookup2` | 4MB | **否** | 同上 |
| `page_lookup` | 4MB | **否** | 删除（无 dynarec） |
| `read_mapping/write_mapping/_mem_exec/_mem_state` | 4MB | **否** | 4 × 17 项 × 4B ≈ 272B |
| `port_*` 表 7 张 | 3.5MB | **否** | 约 30 项区间表 ≈ 1KB |
| `buffer32`（2048×2048×4） | 16MB | **否** | 640×400×4 = 1MB（或 720×400×2 = 576KB） |
| `ram` | 1MB | 是 | 1MB（SDRAM） |
| `rom` | 256KB 分配（用 64KB） | 是 | 64KB（**放片上/外部 flash**） |
| opcode 函数指针表（见下） | 约 81KB（.data） | 勉强 | 加 `const` 放 flash |
| `pages[352]` | 约 28KB | 是 | 可删（若无 page 机制） |
| `znptable16[65536]` | 128KB | 是 | 放 SDRAM 或 flash（`makeznptable` 运行时填充，必须 RAM） |
| `video_15to32/16to32` | 512KB | 否 | 删除（CGA 不用） |
| CGA vram | 16KB | 是 | 16KB |

**opcode 表统计**（`386_ops.h` / `x87_ops.h`，每项 4B 函数指针）：
- 1024 项表：`ops_286_0f`、`ops_386_0f`、`ops_winchip_0f`、`ops_winchip2_0f`、
  `ops_pentium_0f`、`ops_c6x86_0f`、`ops_pentiummmx_0f`、`ops_c6x86mx_0f`、
  `ops_pentiumpro_0f`、`ops_pentium2_0f`、`ops_286`、`ops_386`、`ops_REPE`、`ops_REPNE`
  = 14 × 1024 = 14336 项
- 256 项表：`ops_fpu_d9/da/db/dd/de/df_a16/a32`（14）、`ops_fpu_686_da/db/df`（6）、
  `ops_nofpu_a16/a32`（2）、`ops_3DNOW`（1）= 23 × 256 = 5888 项
- 32 项表：`ops_fpu_d8/dc_a16/a32`（4）= 128 项
- 合计 ≈ 20352 项 × 4B ≈ **81KB**

若只保留本配置需要的表（`ops_386`、`ops_386_0f`、`ops_nofpu_a16/a32`、`ops_REPE`、
`ops_REPNE`），可降到 1024×2+256×2 ≈ 2.5KB。

### B.3 非对齐访问与指针别名

- `fastreadl()`（`386_common.h:115-135`）在 `(a & 0xFFF) < 0xFFD` 时直接
  `*(uint32_t *)&pccache2[a]`，**不检查 4 字节对齐**。x86 允许任意字节边界取指。
  Cortex-M4 的 LDR/STR **默认允许非对齐**（`SCB->CCR.UNALIGN_TRP=0`），
  所以可行；但**若开启 unaligned trap 会 HardFault**。
- `readmemq()` 快路径要求 `((s)+(a)) & 7 == 0`（宏里有判断，`386_common.h:7`），
  所以 `uint64_t` 指针访问总是 8 对齐；但 M4 上 `LDRD/STRD` 要求 8 对齐，
  已由宏保证。
- `readmemwl/ll/ql` 慢路径内部用 `*(uint16_t*)&ram[addr]` 等，**只在
  `(addr & 1/3/7) == 0` 时**（宏已保证），安全。
- 大量 `(uintptr_t)ptr + offset` 负偏移运算（`mem.c:382/420`）：
  在 32 位 `uintptr_t` 上有回绕，标准规定无符号回绕合法；但 `-fsanitize=undefined`
  会报警。**不要用 UBSan 构建**。
- `-fno-strict-aliasing` **必须保留**（PCem 用 `uint8_t*` 与 `uint32_t*` 互相别名，
  `mem.c`、`386_common.h` 到处都是）。

### B.4 大小端

x86 与 Cortex-M 均为小端，`readmem*/writemem*` 直接用宿主指针解引用即可。
若工具链配置大端（罕见），`*(uint16_t*)` 会错，需要全部改成字节拼接。

### B.5 浮点

- `cpu_state.ST[8]` 是 `double`（`x86.h:100`），`x87_ops.h` 使用 `<math.h>`/`<fenv.h>`。
- Cortex-M4F 只有**单精度**硬件 FPU；`double` 运算由软件模拟（极慢），
  但 `fpu=none` 时运行期不进入 x87 计算路径（只有 `x87_gettag` 可能被
  `dumpregs`/`x87_dumpregs` 调用）。
- `-mfloat-abi=hard -mfpu=fpv4-sp-d16` 下 `double` 仍走软件；
  `fesetround()` 在 newlib 中可能只有单精度生效，但本配置不依赖它。
- 若 flash/RAM 紧张，建议 `#if 0` 掉 `x87_ops_arith/misc/loadstore` 的函数体
  （见 §6.6）。

### B.6 工具链/链接

- 需要链接 `libgcc`（`int64_t` 除法、`double` 软浮点）。
- 编译选项建议：`-O2 -Os`、`-fno-strict-aliasing`、`-fcommon`（或 B.1 改造）、
  `-Wno-error`（PCem 代码有大量隐式声明/未使用变量）。
- `-std=gnu99`：PCem 使用 C99 inline、`//` 注释、designated initializers
  （`vid_cga.c:501-535` 的 `cga_config[]`）。
- `cpu_state` 结构非常大（含 `double ST[8]`、`MMX_REG MM[8]`、`x86seg ×6`），
  约 600+ 字节；opcode 里频繁访问，**放 SDRAM 会非常慢**（每次访问 2 次总线周期）。
  建议把 `cpu_state` 放到 **CCM/DTCM**（STM32F429 的 64KB CCM RAM，
  但 CCM 只能 CPU 访问、DMA 不可；正好适合）。`ram` 放 SDRAM 即可。

### B.7 性能估算（不计优化，仅供量级参考）

- 解释器每条指令：`fastreadl`（1 次 TLB 查 + 1 次 SDRAM 读）+ 函数指针表间接调用
  + 指令实现（平均 5-20 次内存/寄存器访问）+ `cycles` 扣减。
- M4F @180MHz 上，SDRAM 无缓存（144MHz FMC）每次访问约 6-10 周期。
  估计 1-3 MIPS（PCem 官方在 486 上跑 386 解释器约 100-300 MIPS，
  但那是带 TLB 与缓存；M4 会慢 100 倍量级）。
- 16MHz 386 的「实时」需要 16 MIPS 等效 → **M4F 上不可能全速实时**。
  实际可用做法：降低目标频率（例如用 4.77MHz 等效）+ 精简外设，
  或接受慢速运行（BIOS 自检需要数分钟）。这不影响正确性。

---

## 附录 C：裁剪速查（按文件）

| 文件 | 裁掉什么 | 保留什么 |
|---|---|---|
| `386.c` | `:184-187` 的 `output==3` 日志 | 全部 |
| `386_common.c` | 无（`x86_int_sw_rm` 可留） | 全部 |
| `386_dynarec.c` | `:304-566` `exec_recompiler`、`:570-653` `exec386_dynarec`；`:10` `codegen_backend.h` | `:19` `CPU_BLOCK_END`、`:21-25` 全局、`:231-235` include `386_ops.h`、`fetch_ea_*`、prefetch 宏 |
| `386_dynarec_ops.c` | 留空表即可（或保留 58 行） | 若保留：全部 |
| `386_ops.h` | 486+/MMX/3DNow 表项改 `ILLEGAL`（可选） | 结构不动 |
| `x86_ops_*.h` | MMX/3DNow/Cyrix/MSR/SSE 函数体可 `#if 0`（需表项名占位） | 其余全部 |
| `x87_ops*.h` | `x87_ops_arith/misc/loadstore` 函数体可 `#if 0`（见 §6.6） | `op_nofpu_a16/a32`、`FPU_ILLEGAL_*` |
| `808x.c` | `execx86`（`:1119-3645`）、`dumpregs` 的 dump 段（`:482-557`）、`#include <unistd.h>`（`:12`） | `:28-50` 全局、`makemod1table/makeznptable`、`refreshread`、`resetx86/softresetx86`、最小 `dumpregs` |
| `x86seg.c` | SM 模式（`:2956-3158`）、Cyrix 描述符（`:3000-3020`）、`sysenter/sysexit`（`:2892-2955`）、`x86abort` 改串口 | 其余全部 |
| `cpu.c` | 486+/586 分支（`:439-1150`）、`cpu_CPUID/cpu_RDMSR` 细节、`pci_burst_time` 引用 | `:126-437` 的 386 部分、`x86_setopcodes`、`cpu_update_waitstates`、`cpu_get_speed` |
| `cpu_tables.c` | 若改 `model.c` 只引用本机型表，可删其他 `cpus_*` | `fpus_none/fpus_80386/cpus_i386DX` |
| `mem.c` | page/evict/dirty 机制（`:189-212/906-1091/1132-1150/1502-1514`）、`mem_remap_top*`（`:1374-1411`）、`romext`（`:1093-1120`）、`mem_set_704kb` | §4.7.1 列表 |
| `mem_bios.c` | 150+ 个 `romfopen` 分支、`loadfont` 调用（`:62-65`）、`mem_load_basic` | `:67-73` + 本机型 64KB 加载 |
| `io.c` | `amstrad_latch`（`:139-144`）、遗留全局（`:125-129`） | 全部接口 |
| `pic.c` | `pic_init_elcrx`（`:316-319`）+ ELCR 逻辑 | 其余 |
| `pit.c` | `pit_ps2_init`（`:661-670`）、`pit_irq0_ps2`/`pit_nmi_ps2`、`pit_irq0_timer_pcjr` | `pit_init`、`pit_irq0_timer`、`pit_refresh_timer_at`、`pit_set_out_func`、`pit_speaker_timer`（或桩） |
| `dma.c` | 可整体桩掉（只留端口注册） | 或整体保留（27KB） |
| `nvr.c` | 全部 `nvrfopen` 文件分支、`savenvr` 文件 IO | `readnvr/writenvr`、`nvr_rtc/nvr_onesec`、`nmi_mask`、`loadnvr` 内存版 |
| `rtc.c` | `time()/localtime()` 改固定值 | 日期换算逻辑可保留 |
| `keyboard_at.c` | PS/2 mouse、`keyboard_at_init_ps2`、`at_refresh` | 端口 0x60-0x64、A20 门、`keyboard_at_reset` |
| `keyboard.c` | 鼠标/多键盘类型判断 | 扫描码表、`keyboard_process`、`keyboard_send_scancode` |
| `vid_cga.c` | 复合视频（`cga_comp_*`）、`cga_speed_changed`、大量调色板模式 | 寄存器、显存、`cga_poll` 的文本/图形渲染 |
| `video.c` | 全部显卡分派（`:733-905` 只留 CGA）、40+ 显卡、`loadfont`、`video_15to32/16to32` | `BITMAP/buffer32`（缩尺寸）、`video_init` 的 CGA 分支、`cgapal_rebuild`、`video_blit_memtoscreen`（改写） |
| `fdc.c`/`fdd.c`/`disc*.c` | 全删 | 桩：`fdc_init/fdc_add/fdc_reset/fdc_set_dskchg_activelow` |
| `serial.c`/`lpt.c`/`gameport.c` | 可全删 | 桩（端口返回 0xFF） |
| `lpt_dac.c`/`lpt_dss.c`/`sound*.c` | 全删 | 桩：`speaker_update`、`sound_reset`、`sound_speed_changed` |

---

## 附录 D：验证检查点（按阶段）

| 阶段 | 检查点 | 预期 |
|---|---|---|
| 1. 编译 | `exec386`、`ops_386[]`、`mem_*`、`io_*`、`timer_*` 全部链接通过 | 无 undefined symbol；关掉 `-Werror` |
| 2. 复位取指 | `resetx86()` 后 `cs=0xF0000`、`pc=0xFFF0`；`fastreadl(0xFFFF0)` | 返回 `rom[0xFFF0..0xFFF3]`（BIOS 的 `EA xx xx 00 F0` JMP） |
| 3. ROM 映射 | `read_mapping[0xF0000>>14] == &bios_mapping[4]`；`_mem_exec[0xF0000>>14] == rom` | 见 §4.5 |
| 4. 首个 OUT | BIOS POST 会写 0x80（诊断口，无 handler → 静默）、0x70（NVR）、0x64（键盘/A20） | `writenvr` 被调用、`mem_a20_key` 变 2 |
| 5. PIT 中断 | `pit_init` 后 `pit.timer[0]` 在 list 中；`exec386` 推进后 `timer_process` 触发 `pit_irq0_timer` → `picint(1)` | `pic_intpending != 0`，`picinterrupt()` 返回 IRQ0 向量 |
| 6. CGA | BIOS 写 `0xB8000`（文本模式） | `cga_write` 被调用；`cga->vram` 内容变化 |
| 7. 保护模式 | BIOS/OS 设 CR0.PE，`loadcs` 走 GDT 路径（`x86seg.c:501-621`） | `use32`/`stack32` 按 D 位变化，`seg_cs.base` 正确 |
| 8. 异常 | 故意执行 `0x0F 0x0B`（UD2）在实模式 | `x86_int(6)`，IDT 实模式向量生效 |
| 9. 定时器精度 | 记录 `tsc` 增长与硬件定时器（如 SysTick）比例 | 用于校准 `exec386(cycles)` 的调用节拍 |
| 10. 完整引导 | CGA 文本模式出现 BIOS POST 文字（若无显示，用串口打印 CGA vram 前 2KB） | 逐行出现自检信息 |

### 已知风险（需实测确认）

1. **`mem_add_bios()` 重复调用**：§7.5 警告 1。裸机版务必只调一次；
   若照抄 PCem 的两处调用，`bios_mapping[0..3]` 会从链表中丢失
   （`read_mapping[]` 已填好所以多数情况仍能读 E0000 ROM，但后续
   `mem_set_mem_state(0xE0000,...)` 之类操作不会再考虑它们）。
2. **无 FDC 时 BIOS 行为**：AT BIOS 的 POST 会探测 0x3F0-0x3F7；
   若返回 0xFF 可能报 "FDD controller failure" 但不停止引导（通常需按 F1）。
   建议要么保留 `fdc.c`（较大），要么提供最小 FDC 状态机返回「无盘」。
3. **键盘控制器自检**：8042 需要 `keyboard_at.c` 的完整命令处理（0xAA 自检等），
   否则 BIOS 会等键盘自检超时（约 2 秒，不致命）。
4. **RTC 时间**：`rtc.c` 依赖 `time()`；裸机若不给初值，CMOS 时间可能是 0 年，
   DOS/BIOS 通常能容忍，但某些 BIOS 会报 "CMOS checksum error"。
   应预置合法日期并通过 `loadnvr` 的校验和。
5. **`pclog` 空实现后无调试信息**：建议保留一个「串口 printf」版本，
   至少在首次移植时打开 `output` 相关日志。
6. **`tsc` 与真实时间对齐**：`exec386(n)` 只保证执行 n 个「周期」，
   周期→真实时间取决于 16MHz 设定；CGA 的 `cga_poll` 由 timer 驱动，
   若 `exec386` 调用节拍与 tsc 增量不匹配，画面刷新节奏会漂移。
   裸机上建议用「每 X 个周期校准一次 tsc」或直接用 SysTick 驱动 `timer_process`。

---

## 附录 E：进一步阅读（本文引用的关键源码位置索引）

- 解释器主循环：`src/386.c:148-306`
- 中断/异常投递：`src/386_common.c:36-165`、`src/x86seg.c:93-193/1673-2060`
- 段装载：`src/x86seg.c:315-495`（loadseg）、`:501-621`（loadcs）
- flags 惰性求值：`src/x86_flags.h:56-627`
- 内存映射/脏页：`src/mem.c:1187-1369`
- 取指缓存：`src/mem.c:429-453` + `src/386_common.h:81-135`
- IO 分发：`src/io.c:8-221`
- 定时器：`src/timer.c:12-134` + `src/timer.h:18-140`
- 机型初始化：`src/model.c:217/327-336/482-494/656-660/870-879`
- 顶层初始化：`src/pc.c:232-378/400-494/513-591`
- 设备注册：`src/device.c:19-43`
- OPTi495：`src/opti495.c:11-57`
- CPU 表：`src/cpu_tables.c:25-48/165-173`；`cpu_set`：`src/cpu.c:182-437`
- fpu=none 路径：`src/x87_ops.h:310-335/1111-1186` + `src/cpu.c:313-331`
- 构建/内存坑：`src/ibm.h:23-32`、`src/x86.h:62-124`、`src/x87.h:6-7`



