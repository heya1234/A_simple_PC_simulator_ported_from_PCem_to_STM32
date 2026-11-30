# PCem V17 → STM32F429 裸机移植：设备 / 视频 / 键盘 / 主循环依赖分析

- 分析对象：`G:\PJ2\PCemV17Win\src`（PCem V17 for Windows，全部 `.c/.h` 平铺）
- 目标机型：`ami386dx`（AMI 386DX + OPTi 82C495），ROM `G:\PJ2\PCemV17Win\roms\ami386dx\opt495sx.ami`
- 目标配置：CPU = `i386DX/16`（16 MHz），显示卡 = CGA（`gfxcard = cga`），内存 = 1024 KB，
  `fpu = none`，`cpu_use_dynarec = 0`，无声音、无 IDE、无软驱、无光驱
- 引用约定：`src/文件.c:行号`，行号为本文件实际读到的源码行号；PCem 版本为 V17
- 本文只做只读分析，未修改任何 PCem 源文件
- 涉及但不在本文范围：CPU 解释器本身（`386.c` / `x86_ops.h` / `808x.c` 指令语义）、内存管理单元、codegen

---

## 0. 结论摘要

1. **`at_opti495_init()` 本身只做两件事**：`at_init()` + `opti495_init()`（`src/model.c:656-660`）。
   `at_init()`（`src/model.c:482-494`）再展开为 `common_init()` + 芯片组/AT 外设的注册；其中**没有 IDE、没有视频**，
   视频来自 `resetpchard()` 里的 `video_init()`，IDE 来自 `hd_controller_init()` 且默认 `none`。
2. **POST 必需的设备只有 5 类**：8259（`pic.c`）、8254（`pit.c`）、8237（`dma.c`，寄存器层）、
   MC146818（`nvr.c` + `rtc.c`）、8042（`keyboard_at.c` + `keyboard.c`）。FDC/串口/LPT/Gameport 可以不实现或桩化，
   但 FDC 端口留桩更稳（AMI BIOS 有 `FDD controller failure` 检测项）。
3. **CGA 文本渲染不依赖 ROM 之外的任何宿主资源**，但 8×8 字模来自 `roms/mda.rom`：
   `loadfont("mda.rom", FONT_MDA)`（`src/mem_bios.c:62`）→ `fontdat[256][8]`（`src/video.c:910`，
   MDA 分支 `src/video.c:932-955`，字模在文件 0x1800 起的 2048 字节）。裸机版需要自带这份字模。
4. **宿主键 → 模拟键**的接口只有两个数组和一个函数指针：`rawinputkey[272]`、`pcem_key[272]`、
   `keyboard_send`。串口字符输入的落点就是 `pcem_key[]` 或 `keyboard_send_scancode()`（`src/keyboard.c:467`）。
   `pcem_key` 的下标是 **PC 扫描码 set 1 编号（扩展键 = 0x80 | set1 码）**，由 `scancode_set2[]` 表
   （`src/keyboard.c:88-160`）翻译成 AT 键盘的 set 2 码。
5. **主循环没有内部帧定时器**。`runpc()`（`src/pc.c:513-591`）只负责「跑 1/100 秒的 CPU 周期 + 轮询输入」；
   画面提交发生在 `exec386` 内部 `timer_process()` 触发的 CGA 定时器回调里（`cga_poll` 的 vsync 处）。
   100 Hz 节拍由平台层提供（`src/wx-sdl2.c:191-217`，每 10 ms 调一次 `runpc()`），`onesec()` 由
   `SDL_AddTimer(1000)` 单独驱动（`src/wx-sdl2.c:291-293`、`:678`）。
6. **所有设备定时都以 CPU 周期 `tsc` 为基准**（`tsc` 定义 `src/cpu.c:104`，推进点 `src/386.c:291`）。
   PIT 1.193182 MHz、CGA 像素时钟、RTC 32768 Hz 都只是换算成「每 tick 多少 CPU 周期」的常数
   （`setpitclock()`，`src/pit.c:34-56`）。裸机只需一个 10 ms 硬件节拍 + 软件 `tsc`，不需要给每个设备配硬件定时器。
7. **`opt495sx.ami` 是 64 KB、`biosmask = 0xffff` 的线性 BIOS**：复位向量在文件偏移 `0xFFF0`
   （`EA 5B E0 00 F0` → `JMP F000:E05B`），F 段 4×16 KB 线性映射到 `rom[0..0xFFFF]`
   （`src/mem.c:1345-1369` + `src/mem_bios.c:328-333`）。
8. **CMOS 首次上电必然校验失败**：`loadnvr()` 无 `.nvr` 文件时 `memset(nvrram,0xFF,128)`（`src/nvr.c:367`），
   `enable_sync` 默认 1（`src/pc.c:845`）→ 不写默认时间/日期，然后直接返回。
   AMI POST 会报 `CMOS battery state low` / `CMOS checksum failure` 并提示 `RUN SETUP UTILITY` + `Press <F1> to RESUME`。

---

## 1. 设备初始化调用链

### 1.1 入口：`model_init()`

`src/model.c:870-879`：

```c
void model_init()
{
        pclog("Initting as %s\n", model_getname());          // 872
        AMSTRAD = AT = PCI = TANDY = MCA = 0;                // 873
        ide_set_bus_master(NULL, NULL, NULL, NULL);          // 874
        models[model].init();                                // 876
        if (models[model].device)                            // 877
                device_add(models[model].device);            // 878
}
```

`ami386dx` 的机型表项在 `src/model.c:217`：

```
{"[386DX] AMI 386DX clone", ROM_AMI386DX_OPTI495, "ami386dx",
 { {"Intel", cpus_i386DX}, {"AMD", cpus_Am386DX}, {"Cyrix", cpus_486DLC}},
 MODEL_GFX_NONE|MODEL_AT|MODEL_HAS_IDE, 1, 256, 1, at_opti495_init, NULL},
```

- `min_ram = 1`、`max_ram = 256`、`ram_granularity = 1`（单位 KB）
- `MODEL_HAS_IDE` **只被 GUI 配置使用**（`src/wx-config.c:243`、`:998`），运行期没有任何作用
- `device = NULL`，所以 `model_init()` 的第二个 `device_add()` 对本机型不执行

调用时机：`resetpchard()` 内 `model_init()`（`src/pc.c:418`）。也就是说，**所有 1.2 节的设备都是在
reset 流程里重新初始化的**，`initpc()`（`src/pc.c:232-378`）本身不注册这些设备。

### 1.2 `at_opti495_init()` 展开

`src/model.c:656-660`：

```c
void at_opti495_init()
{
        at_init();          // 658
        opti495_init();     // 659
}
```

`at_init()`（`src/model.c:482-494`）逐行：

| 行 | 调用 | 展开位置 | 注册端口 / 资源 | 说明 |
|---|---|---|---|---|
| 484 | `AT = 1` | — | 全局标志 | 影响 PIC 级联、`mem_add_bios()`、`resetx86()` 等分支 |
| 485 | `common_init()` | `src/model.c:327-336` | 见 1.3 | 8 个基础设备 |
| 486 | `mem_add_bios()` | `src/mem.c:1345-1369` | 0xE0000–0xFFFFF、0xFFFE0000–0xFFFFFFFF | AT 分支建 8+8 段 BIOS 映射 |
| 487 | `pit_set_out_func(&pit, 1, pit_refresh_timer_at)` | `src/pit.c:611-615` | — | PIT 通道 1 输出回调改为翻转 `ppi.pb` bit4 |
| 488 | `dma16_init()` | `src/dma.c:487-491` | 0xC0–0xDF、页 0x88–0x8F | 第二片 8237 |
| 489 | `keyboard_at_init()` | `src/keyboard_at.c:785-800` | 0x60–0x64 | 8042 |
| 490 | `device_add(&nvr_device)` | `src/nvr.c:479-490`、`:499-510` | 0x70–0x71 | MC146818 + 128 字节 CMOS |
| 491 | `pic2_init()` | `src/pic.c:280-283` | 0xA0–0xA1 | 从片 8259 |
| 492 | `device_add(&gameport_device)` | `src/gameport.c:191-198`（`gameport_device` 定义 `:220-230`） | 0x200–0x207 | 游戏口 |
| 493 | `nmi_mask = 0` | — | — | AT 的 NMI 屏蔽由 0x70 端口写 bit7 维护（`src/nvr.c:240-243`） |

`opti495_init()`（`src/opti495.c:52-57`）：

```c
void opti495_init()
{
        io_sethandler(0x0022, 0x0001, opti495_read, NULL, NULL, opti495_write, NULL, NULL, NULL);   // 54
        io_sethandler(0x0024, 0x0001, opti495_read, NULL, NULL, opti495_write, NULL, NULL, NULL);   // 55
        optiregs[0x22-0x20] = 0x80;                                                                // 56
}
```

- 端口 0x22 = 索引，0x24 = 数据（`src/opti495.c:11-50`）
- 只对索引 0x20–0x2C 保存/回读；索引 0x21 写影响 `cpu_cache_ext_enabled`，索引 0x22 写影响
  `0xF0000-0xFFFFF` 的 shadow 状态（`src/opti495.c:28-34`）
- 文件其余 250 行是 OPTi 82C493 寄存器说明注释，无代码

### 1.3 `common_init()` 展开

`src/model.c:327-336`：

```c
void common_init()
{
        dma_init();                              // 329
        fdc_add();                               // 330
        lpt_init();                              // 331
        pic_init();                              // 332
        pit_init();                              // 333
        serial1_init(0x3f8, 4, 1);               // 334
        serial2_init(0x2f8, 3, 1);               // 335
}
```

| 行 | 函数 | 定义 | 实际端口 | 中断 |
|---|---|---|---|---|
| 329 | `dma_init()` | `src/dma.c:480-485` | 0x00–0x0F（主 8237）、0x80–0x87（页寄存器） | 无（由设备触发） |
| 330 | `fdc_add()` | `src/fdc.c:1373-1379` | 0x3F0–0x3F5、0x3F7 | 6、DMA 2 |
| 331 | `lpt_init()` | `src/lpt.c:125-129` | 0x378–0x37A、0x278–0x27A | 7 / 5（模拟层不接 PC 中断） |
| 332 | `pic_init()` | `src/pic.c:179-182` | 0x20–0x21 | — |
| 333 | `pit_init()` | `src/pit.c:638-659` | 0x40–0x43 | 0（通道 0） |
| 334 | `serial1_init(0x3f8, 4, 1)` | `src/serial.c:251-259` | 0x3F8–0x3FF | 4 |
| 335 | `serial2_init(0x2f8, 3, 1)` | `src/serial.c:277-285` | 0x2F8–0x2FF | 3 |

`pit_init()` 内部还做了三件事（`src/pit.c:638-659`）：

- `timer_add(&pit.timer[0..2], pit_timer_over, ...)`（652-654）
- 通道 0 输出回调设为 `pit_irq0_timer`（656），通道 1 为 `pit_null_timer`（657，随后被 `at_init` 覆盖），
  通道 2 为 `pit_speaker_timer`（658）

### 1.4 初始化链以外、但每次 reset 都会执行的部分

`resetpchard()`（`src/pc.c:400-494`）中与设备/视频相关的顺序（完整顺序见 5.4）：

| 顺序 | 调用 | 说明 |
|---|---|---|
| 1 | `device_close_all()` `src/pc.c:402` | 关闭全部 `device_t` |
| 2 | `device_init()` `src/pc.c:404` | 清空设备表 |
| 3 | `timer_reset()` `src/pc.c:406` | `tsc = 0`、清空定时器链表 |
| 4 | `io_init()` `src/pc.c:408` | 清空 65536 个端口 handler |
| 5 | `mem_alloc()` `src/pc.c:410` | 分配 RAM / 页表 / 查找表 |
| 6 | `fdc_init()` `src/pc.c:411` | FDC 内部定时器 |
| 7 | `model_init()` `src/pc.c:418` | 本文 1.1–1.3 的全部 |
| 8 | `video_init()` `src/pc.c:420` | `src/video.c:733-905`；CGA 走 `cga_standalone_init()` |
| 9 | `speaker_init()` `src/pc.c:421` | `sound_speaker.c` |
| 10 | `lpt1_device_init()` `src/pc.c:422` | LPT 上的打印机/设备（默认空） |
| 11 | `hdd_controller_init(hdd_controller_name)` `src/pc.c:438` | 默认 `"none"`（`src/pc.c:750`）→ `null_hdd_device`，不注册 IDE 端口 |
| 12 | `pc_reset()` `src/pc.c:439` | 见 1.5 |
| 13 | `resetide()` `src/pc.c:441` | `src/ide.c:258-306` |
| 14 | `loadnvr()` `src/pc.c:443` | 读 `.nvr`，见 2.4 |
| 15 | `keyboard_at_reset()` `src/pc.c:451` | 8042 复位状态 |
| 16 | `cycles = cycles_main = 0` `src/pc.c:493` | 指令周期预算清零 |

CGA 初始化：`video_init()` 的 `switch(romset)` 里没有 `ROM_AMI386DX_OPTI495` 分支，
落到最后一行 `device_add(video_cards[video_old_to_new(gfxcard)].device)`（`src/video.c:904`）。
`gfxcard` 由配置串 `"cga"` 解析（`src/pc.c:720-724` → `src/video.c:345-360`），
`video_cards[]` 中 CGA 项在 `src/video.c:96`，设备体 `cga_device` 在 `src/vid_cga.c:574-585`。

### 1.5 `pc_reset()`（`src/pc.c:210-228`）

```c
void pc_reset()
{
        resetx86();                                            // 212
        //timer_reset();                                       // 213（被注释掉）
        dma_reset();                                           // 214
        fdc_reset();                                           // 215
        pic_reset();                                           // 216
        serial_reset();                                        // 217
        if (AT)
                setpitclock(models[model].cpu[...].rspeed);    // 219-220
        else
                setpitclock(14318184.0);                       // 222
        ali1429_reset();                                       // 226（本机型无意义，无条件调用）
}
```

`resetx86()`（`src/808x.c:600-646`）：AT 分支把 `CS=0xF000`、`pc=0xFFF0`（`src/808x.c:619-624`），
`rammask` 按 16 位/32 位总线设置，并调用 `x87_reset()`、`makeznptable()`、`resetreadlookup()`、`codegen_reset()`。

`setpitclock(16000000.0)` 的参数来自 CPU 表：`{"i386DX/16", CPU_386DX, fpus_80386, 0, 16000000, 1, 0, 0x0308, ...}`
（`src/cpu_tables.c:168`，字段顺序见 `src/cpu.h` 的 `CPU` 结构：`speed=0`、`rspeed=16000000`、`multi=1`、
`atclk_div=2`）。`atclk_div = 2` → `isa_cycles = 2`（`src/cpu.c:219`），
即 ISA 总线时钟 = CPU 时钟 / 2 = 8 MHz，`ISA_CYCLES(x) = x * 2`（`src/cpu.h:196-197`）。

### 1.6 无盘配置下各项的取舍（结论）

| 设备 | 初始化位置 | POST 必需性 | 无盘可省 | 备注 |
|---|---|---|---|---|
| PIC1/PIC2 | `src/model.c:332`、`:491` | **必需** | 否 | POST 会测 `INTR #1/#2 error`，且 IRQ0/IRQ1 是时钟与键盘 |
| PIT 8254 | `src/model.c:333` | **必需** | 否 | 通道 0 = 系统时钟；通道 2 参与 `CH-2 timer error` 自检与蜂鸣 |
| DMA 8237 ×2 | `src/model.c:329`、`:488` | **必需（寄存器层）** | 通道传输函数可省 | POST 会测 `DMA #1/#2 ERROR`；软驱才用传输 |
| RTC/CMOS | `src/model.c:490` | **必需** | 否 | POST 读 CMOS 取配置、校验和、时间 |
| 8042 键盘 | `src/model.c:489` | **必需** | 否 | `Keyboard error` / `KB/Interface error` 检测；SETUP 输入 |
| FDC | `src/model.c:330` | 端口保留更稳 | 可整删（有风险） | 有 `FDD controller failure` 检测项；留 7 个端口桩即可 |
| IDE | 不在初始化链内（`src/pc.c:438`） | 不需要 | **可删** | `hdd_controller = "none"` 时端口不注册，读回 0xFF |
| 串口 ×2 | `src/model.c:334-335` | 不需要 | **可删** | 删掉后 POST 配置表显示 `Serial Port(s)` 为空/None |
| LPT | `src/model.c:331` | 不需要 | **可删** | 同上，`Parallel Port(s)` 项 |
| Gameport | `src/model.c:492` | 不需要 | **可删** | 0x200–0x207 |
| OPTi 495 | `src/model.c:659` | 需要（很轻） | 不可省 | BIOS 会写 0x22/0x24 shadow 寄存器 |
| CGA | `src/pc.c:420` | **必需** | 否 | 唯一输出通道 |
| NMI 端口 0xA0 | `src/nmi.c` | 不需要 | 可删 | `at_init()` 没有调用 `nmi_init()`；AT 的 NMI 屏蔽走 0x70 bit7 |
| `ali1429_reset` | `src/pc.c:226`、`:359`、`:449` | 不适用 | 可删 | 486 芯片组，本机型无关，调用无条件 |

---

## 2. 各设备最小实现清单与移植范围

### 2.1 `pic.c` — 8259A 双片（453 行）

**数据结构**：`PIC pic, pic2;`（`src/ibm.h:150-159`），字段 `icw1/icw4/mask/ins/pend/mask2/icw/vector/read/level_sensitive`。

**端口**：

| 端口 | 注册位置 | handler |
|---|---|---|
| 0x20 / 0x21 | `pic_init()` `src/pic.c:179-182` | `pic_read` / `pic_write` |
| 0xA0 / 0xA1 | `pic2_init()` `src/pic.c:280-283` | `pic2_read` / `pic2_write` |
| 0x4D0 / 0x4D1（ELCR） | `pic_init_elcrx()` `src/pic.c:316-319`（**AT 机型未调用**） | 读回 0xFF |

**对外函数**（全部需要）：

| 函数 | 行号 | 作用 |
|---|---|---|
| `pic_updatepending()` | 11-28 | 重算全局 `pic_intpending`；AT 下把从片 pending 折叠到 IRQ2 |
| `pic_reset()` | 31-46 | 全屏蔽、`vector=8`、`read=1`、清 level 标志 |
| `pic_write()` / `pic_read()` | 82-169 / 171-177 | ICW1-4 / OCW1-3，读 IRR/ISR/mask |
| `pic2_write()` / `pic2_read()` | 201-270 / 272-278 | 从片同上 |
| `picint(uint16_t num)` | 330-347 | 置 pending；`num > 0xFF` 走从片（AT） |
| `picintlevel()` / `picintc()` | 349-372 / 373-398 | 电平触发中断的置位/清除 |
| `picinterrupt()` | 400-446 | **CPU 取中断**：返回向量号，同时置 ISR、清 pending、级联处理、自动 EOI |
| `clearpic()` | 321-326 | 清 pending/ISR |
| `dumppic()` | 448-452 | 仅日志，可删 |
| `pic_update_mask()` | 48-60 | 优先级掩码 `mask2` |

**与 CPU 的接口**（只需两处）：

```c
// src/386.c:256-258
else if ((cpu_state.flags & I_FLAG) && pic_intpending)
{
        temp=picinterrupt();
        if (temp!=0xFF) { ... 压栈并跳 IDT ... }
```

`pic_intpending` 是全局变量（`src/pic.c:9`），由 `pic_updatepending()` 维护。

**移植范围**：`pic.c` 全文（453 行）减去 `dumppic` 的 4 行日志；`pic_current[16]`（`:328`）与
`intclear`/`keywaiting`（`:7-8`）只是状态，照搬。裸机只需要 `picint/picintc/picintlevel/picinterrupt/
pic_updatepending/pic_reset` + 两片写端口 + 两片读端口。

---

### 2.2 `pit.c` — 8254（680 行）

**数据结构**：`PIT pit;`（`src/ibm.h:78-106`），含 3 个 `pc_timer_t timer[3]`、3 个 `set_out_funcs[3]`、
`l[3]/m[3]/count[3]/gate[3]/out[3]/running[3]/enabled[3]/using_timer[3]` 等。

**端口**：`0x40–0x43`，`io_sethandler(0x0040, 0x0004, ...)`（`src/pit.c:642`）。

**定时器回调机制**：

```
pit_write(0x43/0x40..42)            src/pit.c:346-467   写控制字/计数
  └─ pit_load()                     src/pit.c:121-187   装载计数
       ├─ timer_set_delay_u64(&pit->timer[t], l * PITCONST)      src/pit.c:133/146/157/171
       └─ pit_set_out()             src/pit.c:82-86      调 set_out_funcs[t]
timer_process()                     src/timer.c:97-114  当 tsc 到达 ts_integer 时调用
  └─ pit_timer_over()               src/pit.c:526-534
       └─ pit_over()                src/pit.c:261-344   按 mode 0-5 产生输出沿
            ├─ timer_advance_u64()  src/pit.c:268/282/287/297/304/319/326/338
            └─ pit_set_out() → pit_irq0_timer()           src/pit.c:572-578
                                  → picint(1) / picintc(1)
```

**输出回调**（`set_out_funcs`）：

| 通道 | 默认（`pit_init` 656-658） | AT 机型覆盖（`at_init` `src/model.c:487`） | 行为 |
|---|---|---|---|
| 0 | `pit_irq0_timer` `src/pit.c:572-578` | 不覆盖 | 上升沿 `picint(1)`，下降沿 `picintc(1)` → IRQ0 |
| 1 | `pit_null_timer` `src/pit.c:568-570` | **`pit_refresh_timer_at`** `src/pit.c:611-615` | 上升沿翻转 `ppi.pb` bit4（供 BIOS 读 0x61 测刷新） |
| 2 | `pit_speaker_timer` `src/pit.c:617-629` | 不覆盖 | 更新 `speakon` / `ppispeakon`，控制 0x61 bit5 |

**`setpitclock()`（`src/pit.c:34-56`）—— 全部定时常数的来源**：

```c
cpuclock  = clock;                                                      // 37
PITCONST  = clock / 1193182.0       * 2^32;                             // 38  PIT 1.193182 MHz
CGACONST  = clock / (19687503.0/11) * 2^32;                             // 39  CGA 像素时钟 ≈1.789 MHz
MDACONST  = clock / 2032125.0       * 2^32;                             // 40
VGACONST1 = clock / 25175000.0      * 2^32;                             // 41
VGACONST2 = clock / 28322000.0      * 2^32;                             // 42
isa_timing = clock / 8000000.0;                                         // 43
bus_timing = clock / cpu_busspeed;                                      // 44
video_updatetiming();                                                   // 45  → 重算 CGA 行时序
RTCCONST  = clock / 32768.0 * 2^32;                                     // 53  RTC 32768 Hz
TIMER_USEC= clock / 1000000.0 * 2^32;                                   // 54  1 µs
device_speed_changed();                                                 // 55  遍历设备 speed_changed
```

**`setpitclock` 调用点**：

| 调用点 | 行号 | 参数 |
|---|---|---|
| `pc_reset()` | `src/pc.c:220` | CPU `rspeed` = 16 000 000 |
| `fullspeed()` | `src/pc.c:600` | 同上 |
| `speedchanged()` | `src/pc.c:612` | 同上 |
| `cpu_set_turbo()` | `src/cpu.c:2176` / `:2178` / `:2181` | turbo / nonturbo / 14.318 MHz（XT） |

**与 `timer.c` 的配合**：`PITCONST` 是「1 个 1.193182 MHz tick 折算成多少 CPU 周期」的 32:32 定点数。
`pit_load()` 时 `timer_set_delay_u64(timer, l * PITCONST)`（`src/pit.c:133` 等），
`pit_over()` 里 `timer_advance_u64(timer, l * PITCONST)`（`:287` 等）续期。
所以 PIT 完全寄生在 `tsc` 上，**不需要独立的 1.193182 MHz 时钟源**。

**`pit_read()` 的读回路径**（`src/pit.c:469-524`）：`pit_read_timer()`（`src/pit.c:88-108`）
用 `timer_get_remaining_u64(&pit->timer[t]) / PITCONST` 反算当前计数；锁存命令走 `pit->rl[t]`。

**移植范围**：`pit.c` 全文 680 行（去掉 20 处 `pclog`）+ `src/ibm.h:72-106` 的 `PIT`/`PIT_nr`。
裸机只使用 `using_timer=1` 路径（`pit_init` 645 行强制置 1），`pit_clock()`（536-547）分支可删。

---

### 2.3 `dma.c` — 8237 双片（778 行）

**数据结构**：`dma_t dma[8];`（`src/ibm.h:120-137`）。

**端口**：

| 端口 | 注册 | 含义 |
|---|---|---|
| 0x00–0x0F | `dma_init()` `src/dma.c:482` | 主 8237：通道 0-3 地址/计数、状态、命令、掩码、模式、清 FF、主清 |
| 0x80–0x87 | `dma_init()` `src/dma.c:483` | 通道 0-3 页寄存器 |
| 0xC0–0xDF | `dma16_init()` `src/dma.c:489` | 从 8237（16 位）：`addr>>1` 后同主片布局 |
| 0x88–0x8F | `dma16_init()` `src/dma.c:490` | 通道 4-7 页寄存器 |

**对外函数**：

| 函数 | 行号 | 作用 | 无盘时是否需要 |
|---|---|---|---|
| `dma_reset()` | 38-56 | 清寄存器/通道状态 | **需要**（`pc_reset` 调用） |
| `dma_read()` / `dma_write()` | 58-89 / 91-156 | 主片寄存器读写 | **需要** |
| `dma16_read()` / `dma16_write()` | 319-353 / 355-429 | 从片寄存器读写 | **需要** |
| `dma_page_read()` / `dma_page_write()` | 475-478 / 432-473 | 页寄存器 | **需要** |
| `dma_channel_read()` / `dma_channel_write()` | 513-597 / 599-681 | 通道传输（FDC/PC 扬声器用） | 可不移植 |
| `dma_ps2_*` | 158-317、493-498、683-777 | PS/2 专用 | 可删 |

**为什么 POST 需要它**：AMI BIOS 的 POST 有 `DMA #1 ERROR` / `DMA #2 ERROR`（ROM 偏移 0x733B/0x7348）。
典型 8237 自检是「写计数寄存器再读回」，只要寄存器层行为正确即可。内存测试不走 DMA。

**注意 16 位通道地址的特殊处理**：`dma16_write()` 的地址寄存器写入按字（`val<<1` / `val<<9`，
`src/dma.c:374-378`），`dma16_read()` 反向（`>>1` / `>>9`，`src/dma.c:335-337`），这是 8237 从片的真实行为。

**移植范围**：`dma.c` 的 38-491 行（约 450 行，寄存器 + 页）+ 501-511 的 `_dma_read/_dma_write`
（只有通道传输用，可省）+ `src/ibm.h:120-137`。ps2 分支与 513-778 全部可删。

---

### 2.4 `rtc.c`（247 行）+ `nvr.c`（510 行）— MC146818 / CMOS

**端口**：`0x70`（地址/NMI）、`0x71`（数据），`io_sethandler(0x0070, 0x0002, readnvr, ..., writenvr, ...)`
（`src/nvr.c:484`）。

**CMOS 内存**：`uint8_t nvrram[128]`（`src/nvr.c:20`），`nvrmask = 63`（默认，`src/nvr.c:19`；
`loadnvr` 对 386 机型设为 127，见 `src/nvr.c:330`）。

**CMOS 的初始化来源（关键结论）**：

```c
// src/pc.c:325 / :443
loadnvr();
```
```c
// src/nvr.c:365-376（无 .nvr 文件时）
if (!f)
{
        memset(nvrram,0xFF,128);                        // 367
        if (!enable_sync)                               // 368
        {
                nvrram[RTC_SECONDS] = nvrram[RTC_MINUTES] = nvrram[RTC_HOURS] = 0;   // 370
                nvrram[RTC_DOM] = nvrram[RTC_MONTH] = 1;                              // 371
                nvrram[RTC_YEAR] = BCD(80);                                           // 372
                nvrram[RTC_CENTURY] = BCD(19);                                        // 373
                nvrram[RTC_REGB] = RTC_2412;                                          // 374
        }
        return;                                                                       // 376
}
// src/nvr.c:384-385（有文件时）
nvrram[RTC_REGA] = 6;
nvrram[RTC_REGB] = RTC_2412;
```

`enable_sync` 由配置 `"enable_sync"` 决定，默认 1（`src/pc.c:845`）。
所以**首次运行（无 `.nvr`）时 CMOS = 128 字节 0xFF**，`REGA/REGB` 也是 0xFF，没有有效时间。
AMI BIOS 会判定 CMOS 校验失败/电池低，走 SETUP 提示路径（见第 6 节）。

**CMOS 内容的写回保存**：`savenvr()`（`src/nvr.c:387-477`）写 128 字节到
`nvr_path/<config_name>.nvr`；`nvr_dosave` 在写非时间寄存器时置位（`src/nvr.c:186-187`），
平台层每 200 帧存一次（`src/wx-sdl2.c:206-211`）。
**裸机版没有文件系统**：把 `nvrram[128]` 放在 SDRAM/备份寄存器区或直接常量初始化即可。

**RTC 行为**：

| 功能 | 位置 | 说明 |
|---|---|---|
| 周期中断（PF） | `nvr_rtc()` `src/nvr.c:86-109` | 按 REGA 的 RS 位定时，`picint(0x100)` → IRQ8；AT 下 `AMSTRAD=0` 走 0x100 |
| 更新周期（1 Hz） | `nvr_onesec()` `src/nvr.c:155-172` | **每 10 ms 回调计数 100 次**（159-170），`rtc_tick()` 后 244+1984 µs 触发 `nvr_update_end()` |
| 更新结束中断（UF） | `nvr_update_end()` `src/nvr.c:121-153` | 置 UF，`picint(0x100)` |
| 时间运算 | `src/rtc.c:81-125`、`206-247` | `rtc_tick()`、`time_update()`、`time_internal_set_nvrram()`、`time_internal_sync()`（用宿主 `time()/localtime()`，`src/rtc.c:232-233`） |
| 写 0x70 时更新 NMI 屏蔽 | `src/nvr.c:240-243` | `nmi_mask = ~val & 0x80` |

`rc_timer` / `onesec_timer` / `update_end_timer` 都是 `pc_timer_t`（`src/nvr.c:25-32`），
`nvr_init()` 里 `timer_add`（`src/nvr.c:485-487`）。

**移植范围**：`nvr.c` 全 510 行（`nvrfopen/savenvr` 的文件部分改桩）+ `rtc.c` 全 247 行
（`time()`/`localtime()` 两处改固定值或自维护时钟）+ `rtc.h` 174 行的寄存器位定义。
寄存器地址定义：`RTC_SECONDS..RTC_REGD`（`src/rtc.h:4-20`）、`RTC_CENTURY=0x32`（`:24`）、
REGA/B/C/D 位（`:30-168`）。

---

### 2.5 `keyboard_at.c`（812 行）— 8042

**端口**：`0x60–0x64`，`io_sethandler(0x0060, 0x0005, keyboard_at_read, ..., keyboard_at_write, ...)`
（`src/keyboard_at.c:789`）。

| 端口 | 方向 | 实现 | 说明 |
|---|---|---|---|
| 0x60 | 读 | `keyboard_at_read` 721-726 | 返回 `keyboard_at.out`，清 `STAT_OFULL`，`picintc(last_irq)` |
| 0x60 | 写 | `keyboard_at_write` 263-456 | `want60` 时写控制器 RAM，否则写给键盘 |
| 0x61 | 读 | 728-746 | PPI 端口 B：bit4=刷新翻转、bit5=`ppispeakon` |
| 0x61 | 写 | 458-475 | 设置 `ppi.pb`、扬声器门/使能、PIT 通道 2 gate |
| 0x64 | 读 | 748-753 | 状态寄存器（bit0 OFULL、bit1 IFULL、bit2 SYSFLAG…） |
| 0x64 | 写 | 477-708 | 8042 命令 |
| 0x62/0x63 | — | 落空（读 0xFF） | XI8088 才映射 0x63 |

**内部结构体**（`src/keyboard_at.c:31-65`）：

```c
struct {
        int initialised;
        int want60;
        int wantirq, wantirq12;
        uint8_t command;
        uint8_t status;                 // 状态寄存器
        uint8_t mem[0x20];              // 8042 内部 RAM（命令字节在 mem[0]）
        uint8_t out;                    // 输出缓冲（读 0x60 得到）
        int out_new, out_delayed;
        int scancode_set, translate, next_is_release;
        uint8_t input_port, output_port;
        uint8_t key_command; int key_wantdata;
        int last_irq;
        pc_timer_t refresh_timer;
        pc_timer_t send_delay_timer;    // 100 µs 周期
        int reset_delay;
} keyboard_at;
```

**三个注入缓冲**（都是 16 项环形队列）：

| 队列 | 定义 | 用途 | 注入函数 |
|---|---|---|---|
| `key_queue[16]` | `src/keyboard_at.c:90-91` | 键盘 make/break 码 | `keyboard_at_adddata_keyboard()` `:190-242` |
| `key_ctrl_queue[16]` | `src/keyboard_at.c:87-88` | 控制器对命令的应答（0xFA/0x55/0x00…） | `keyboard_at_adddata()` `:178-188` |
| `mouse_queue[16]` | `src/keyboard_at.c:93-94` | 鼠标字节（本项目不用） | `keyboard_at_adddata_mouse()` `:244-250` |

**输出到主机的流水线**（`keyboard_at_poll()`，`src/keyboard_at.c:98-176`，100 µs 周期 timer，
`src/keyboard_at.c:799`）：

1. 若 `out_new != -1 && !last_irq`（102）：把 `out_new` 搬到 `out`，置 `STAT_OFULL`；
   键盘字节则 `picint(2)`（127-128，IRQ1），鼠标字节则 `picint(0x1000)`（IRQ12）
2. 若 `out_new == -1` 且无 OFULL：优先取 `key_ctrl_queue`（139-144），其次是 `out_delayed`（145-156），
   再次是 `mouse_queue`（157-162），最后是 `key_queue`（163-168）
3. `reset_delay` 递减到 0 时注入 `0xAA`（170-175）

**键盘命令处理**（0x60 写、`want60==0` 分支，`src/keyboard_at.c:337-455`）：
`0xED`（LED，回 0xFA 后等数据）、`0xF0`（设置扫描码集，回 0xFA）、`0xF2`（读 ID，回 0xFA 0xAB 0x83）、
`0xF3`（击键速率，回 0xFA）、`0xF4`（**使能键盘** `keyboard_scan=1`，回 0xFA，433-436）、
`0xF5`（禁止键盘）、`0xFF`（复位，清队列 + 0xFA + 600 ms 后 0xAA）。

**8042 控制器命令**（0x64 写，`src/keyboard_at.c:477-708`）中与 POST/SETUP 相关的：

| 命令 | 行号 | 行为 |
|---|---|---|
| 0x20–0x3F | 483-492 | 读 `mem[val & 0x1f]` 到输出缓冲 |
| 0x60–0x7F | 494-503 | 下一次写 0x60 写入 `mem[command & 0x1f]` |
| `0xAA` 自检 | 522-544 | 返回 `0x55`；置 `STAT_SYSFLAG`；`mem[0] |= 0x04`；**把输出口设为 0xCF 并打开 A20**（536-543） |
| `0xAB` 接口测试 | 546-548 | 返回 `0x00` |
| `0xAD` / `0xAE` | 550-556 | 禁止/使能键盘（`mem[0]` bit4） |
| `0xD0` / `0xD1` | 654-660 | 读/写输出口（0xD1 的 bit1 控制 A20，`src/keyboard_at.c:303-311`） |
| `0xD2` / `0xD3` | 662-668 | 写键盘/鼠标输出缓冲 |
| `0xF0/0xF2/…/0xFE` | 693-697 | **复位 CPU**：`softresetx86()` + `cpu_set_edx()` |

**时序细节**：`send_delay_timer` 用 `timer_advance_u64(..., 100 * TIMER_USEC)`（`src/keyboard_at.c:100`），
即每 100 µs 轮询一次；`PS2_REFRESH_TIME = 16 * TIMER_USEC`（`:27`，本机型不用）。

**`keyboard_at_reset()`（`src/keyboard_at.c:759-777`）初始状态**：

```c
status = STAT_LOCK | STAT_CD;      // 0x10 | 0x08 = 0x18
mem[0] = 0x11;
output_port = 0xcf;
input_port  = (video_is_mda()) ? 0xf0 : 0xb0;   // CGA → 0xB0
out_new = out_delayed = -1;
keyboard_scan = 1;
```

注意 `mem[0] = 0x11`：bit0=1（键盘中断使能）、bit6=0（**不翻译**，即 BIOS 将收到 set 2 码）。
BIOS 若发 `0x60` 命令字节把 bit6 置 1，`keyboard_at_adddata_keyboard()` 才走
`at_translation[]`（`src/keyboard_at.c:68-86`）把 set 2 转 set 1（`:223-237`）。

**移植范围**：`keyboard_at.c` 全 812 行，其中可删：T3100e 分支（`:201-222`、`:290-293`、`:558-620`）、
鼠标（`:244-250`、`:317-329`、`:670-672`、`mouse_queue`）、PS/2（`keyboard_at_init_ps2` `:808-812`）、
XI8088（`:255-256`、`:468-474`、`:717-718`、`:766-767`）。剩约 500–550 行。
另外需要移植 `keyboard.c` 的 `scancode_set2[]` 表（`src/keyboard.c:88-160`，约 70 行密集数据）。

---

### 2.6 `ide.c`（1328 行）/ `fdc.c`（1419 行）/ `fdd.c`（224 行）— 无盘桩

#### 2.6.1 IDE：**可以完全不移植**

`hdd_controller_name` 默认 `"none"`（`src/pc.c:750`）。`hdd_controller_init()`（`src/hdd.c:170-186`）
在 `"none"` 时 `device_add(&null_hdd_device)`；`null_hdd_device` 是 `static device_t`（`src/hdd.c:17`）
全零，`init == NULL`，`device_add()` 对 `init == NULL` 的设备直接登记、不调用初始化（`src/device.c:33-38`）。
`ide_device` 的 `ide_init()`（`src/ide.c:1263-1274`）从不执行 → **0x1F0–0x1F7、0x3F6、0x170–0x177、
0x376 全部没有 handler**，`inb()` 返回 0xFF（`src/io.c:130-150` 的默认值）。

BIOS 探测：读 0x1F7 得 0xFF（BUSY 位看起来为 1），AMI BIOS 因此认定无 IDE 硬盘，
配置表显示 `Hard Disk C: Type : Not Installed`（ROM 字符串偏移 0xE73 有 `No Hard Disk Installed`）。
**裸机版 IDE 端口留空即可，`ide.c` 整文件可删。**

#### 2.6.2 FDC：保留 7 个端口的桩

`fdc_add()` 注册 `0x3F0–0x3F5`（`src/fdc.c:1375`）与 `0x3F7`（`src/fdc.c:1376`）。
`fdc_reset()`（`src/fdc.c:92-106`）只做：`fdc.stat = 0x80`、清 `pnum/ptot/st0/lock/head/abort`。

无盘时各端口读回值（来自 `fdc_read()` `src/fdc.c:690-799`）：

| 端口 | 读回 | 依据 |
|---|---|---|
| 0x3F1 | 0x70 或 0x50（取决于 `fdc.dor` bit0） | `src/fdc.c:700-715` |
| 0x3F2（DOR） | 写端口，不读 | `fdc_write` `src/fdc.c:329+` |
| 0x3F3 | 0x20（非 enhanced 模式） | `src/fdc.c:716-737` |
| 0x3F4（主状态） | `fdc.stat`，复位后 **0x80**（RQM=1） | `src/fdc.c:738-740`、`fdc_reset` `:94` |
| 0x3F5（数据） | `fdc.dat`（初值 0）+ `fdc.stat &= 0xf0` | `src/fdc.c:741-778` |
| 0x3F7（DIR） | **0x01**（`temp \|= 1`，介质不在） | `src/fdc.c:779-790` |
| 0x3F0 / 0x3F6 | 0xFF（switch default） | `src/fdc.c:791-796` |

**最小桩**：只处理 0x3F2（写，保存 DOR）、0x3F4（读回 0x80）、0x3F5（读回 0x00）、
0x3F7（读回 0x01）、0x3F0/0x3F1/0x3F3/0x3F6 返回 0xFF 即可覆盖"控制器存在但没有驱动器"的检测。
若希望更保险，可保留 `fdc_write()`（`src/fdc.c:329-688`，约 360 行）的状态机但让所有数据传输
停在"无介质"（`disc` 层返回错误）。**`fdc.c` 的 801-1356 行（`fdc_callback` 与传输）在无盘时不需要。**

#### 2.6.3 FDD：类型表即可

`fdd_set_type(0, type)` / `fdd_set_type(1, type)` 在 `src/pc.c:808-809` 由配置
`"drive_a_type"/"drive_b_type"` 设置，缺省值 7。`drive_types[]`（`src/fdd.c:41-75`）中
**type 0 = None**，type 7 = 3.5" ED。本项目把两个都设为 0（None）。
`fdd.c` 只有 224 行，可整删（`fdc.c` 需要的 `fdd_is_525/fdd_is_ed/fdd_get_type` 三个函数保留即可，
`src/fdd.c:199-224`）。

---

## 3. CGA 显卡：`vid_cga.c`（585 行）+ `video.c`（1335 行）

### 3.1 数据结构 `cga_t`（`src/vid_cga.h:1-35`）

```c
typedef struct cga_t {
        mem_mapping_t mapping;
        int crtcreg;                    // 0x3D4 索引
        uint8_t crtc[32];               // 0x3D5 数据（crtcmask 见 vid_cga.c:16-20）
        uint8_t cgastat;                // 0x3DA 状态
        uint8_t cgamode, cgacol;        // 0x3D8, 0x3D9
        int fontbase;                   // 字模基址（CGA 恒为 0）
        int linepos, displine;          // 半行标志 / 当前物理行
        int sc, vc;                     // 扫描行 / 字符行
        int cgadispon;                  // 是否在显示期
        int con, coff, cursoron, cgablink;  // 光标使能/关闭/闪烁
        int vsynctime, vadj;
        uint16_t ma, maback;            // 显存地址计数器
        int oddeven;
        uint64_t dispontime, dispofftime;   // 每半行时间（单位：CGA 时钟周期）
        pc_timer_t timer;
        int firstline, lastline;        // 一帧的可见行范围
        int drawcursor;
        uint8_t *vram;                  // 16 KB 显存
        uint8_t charbuffer[256];        // 文本行的字符/属性快照
        int revision, composite, snow_enabled;
} cga_t;
```

### 3.2 端口处理

`cga_standalone_init()` 注册 **整个 0x3D0–0x3DF 共 16 个端口**：
`io_sethandler(0x03d0, 0x0010, cga_in, NULL, NULL, cga_out, NULL, NULL, cga)`（`src/vid_cga.c:477`）。

| 端口 | 读写 | 实现 | 语义 |
|---|---|---|---|
| 0x3D0–0x3D3 | — | `cga_in` 返回 0xFF，`cga_out` 忽略 | 未使用（BIOS 可能写，忽略即可） |
| 0x3D4 | 读/写 | `src/vid_cga.c:31-33`、`:66-67` | CRTC 索引 `crtcreg = val & 31` |
| 0x3D5 | 读/写 | `src/vid_cga.c:34-45`、`:68-69` | CRTC 数据，写入受 `crtcmask[]` 掩码（`:16-20`） |
| 0x3D6 | — | 返回 0xFF | 未实现 |
| 0x3D7 | — | 返回 0xFF | 未实现 |
| 0x3D8 | 写 | `src/vid_cga.c:46-53` | **模式控制寄存器** → `cgamode` |
| 0x3D9 | 写 | `src/vid_cga.c:54-56` | **颜色控制寄存器** → `cgacol`（调色板/边界色） |
| 0x3DA | 读 | `src/vid_cga.c:70-71` | **状态寄存器** → `cgastat` |
| 0x3DB–0x3DF | — | 返回 0xFF | 未实现 |

**`cgamode`（0x3D8）位定义**（从 `cga_poll` 的使用反推）：

| 位 | 含义 | 引用 |
|---|---|---|
| 0 | 文本模式（1=文本，0=图形） | `src/vid_cga.c:111`、`:165`、`:170` |
| 1 | 图形模式（与 bit0 组合） | `:207`、`:246`、`:413` |
| 2 | 黑白模式（文本）/低分辨率 | `:246`、`:250` |
| 3 | 显示使能（video enable） | `:174`、`:211`、`:270`、`:289` |
| 4 | 40 列（0）/80 列（1） | `:168`、`:235`、`:241` |
| 5 | 属性模式（1 = 前景 16 色/背景 8 色 + 闪烁） | `:182`、`:219` |

**`cgastat`（0x3DA）位定义**：bit0 = 显示期标志（回扫时置 1、显示期清 0）；
bit3 = 垂直回扫（`src/vid_cga.c:326-327`、`:336-341`）。
BIOS 等 0x3DA 的位沿切模式/等回扫，所以 **0x3DA 需要持续变化，且位 0 与位 3 的相位要大致正确**。

**CRTC 索引（0x3D4）中 CGA 用到的寄存器**（`crtcmask[]` `src/vid_cga.c:16-20` 允许写入的掩码）：

| 索引 | 含义 | 引用 |
|---|---|---|
| 0x00 | 水平总字符数 | `:113`、`:118`、`:390` |
| 0x01 | 水平显示字符数 | `:114`、`:119`、`:166`、`:172` |
| 0x04 | 垂直总字符行 | `:373` |
| 0x05 | 垂直调整 | `:376` |
| 0x06 | 垂直显示字符行 | `:370` |
| 0x07 | 垂直同步位置 | `:326`、`:383`、`:388` |
| 0x08 | 交错模式 | `:149`、`:342`、`:347` |
| 0x09 | 最大扫描行（字符高度-1） | `:362`、`:410`、`:416` |
| 0x0A | 光标起始扫描行 | `:379`、`:443` |
| 0x0B | 光标结束扫描行 | `:342` |
| 0x0C/0x0D | 起始地址高/低（显存 MA） | `:358`、`:378` |
| 0x0E/0x0F | 光标位置高/低（CA） | `:133`、`:181`、`:218` |
| 0x0A–0x0F 之外的写入触发 `fullchange` | — | `:39-43` |

**文本模式的光标位置**：CA = `crtc[14] | (crtc[15] << 8)`（`src/vid_cga.c:133`），
字符行比较 `cga->ma == ca`（`:181`、`:218`）。

### 3.3 显存

```c
// src/vid_cga.c:471, 476
cga->vram = malloc(0x4000);                                            // 16 KB
mem_mapping_add(&cga->mapping, 0xb8000, 0x08000, cga_read, NULL, NULL,
                cga_write, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, cga); // B8000–BFFFF（32 KB）
```

- 实际 CGA 显存只有 16 KB（`0xB8000–0xBBFFF`），PCem 映射了 32 KB，超出部分被 `addr & 0x3fff` 折回
  （`src/vid_cga.c:80`、`:98`、`:213-214`）
- 读写等待周期：`cycles -= 4`（`:88`、`:94`），并累加 `egareads/egawrites` 统计（`:87`、`:101`）
- "雪花（snow）"模拟（`:81-86`、`:95-101`）可删，只影响画面噪点

### 3.4 把显存变成画面：`cga_poll()`

`cga_poll()`（`src/vid_cga.c:130-451`）是 `pc_timer_t` 回调（`timer_add(&cga->timer, cga_poll, cga, 1)`，
`src/vid_cga.c:455`、`:475`），**每半行触发一次**：`linepos==0` 的分支（143-331）表示"半个行周期结束、
画这一行"；`linepos==1` 的分支（332-450）表示"行显示时间结束、推进扫描行/帧状态"。两个分支交替完成一行。
流程：

1. **`linepos == 0`（143-331）：画当前物理行**
   - `timer_advance_u64(&cga->timer, cga->dispofftime)`（145）
   - `cgastat |= 1`（146，进入回扫），`linepos = 1`（147）
   - 显示期内逐行绘制到 `buffer32->line[displine]`（151-300）：
     - 先填 8 像素左边界（161-169），颜色 = `(cgamode & 0x12)==0x12 ? 0 : cgacol & 15`
     - **文本模式**（`cgamode & 1`，170-206）：
       - 字符/属性来源：优先 `charbuffer[x<<1]` / `charbuffer[(x<<1)+1]`（174-181，
         `charbuffer` 在每行显示期由 `vram` 复制，445-449），否则直接从 `vram[(ma<<1)]`（213-214）
       - 前景/背景：`cgamode & 0x20` 时 `cols[1]=attr&15`、`cols[0]=(attr>>4)&7`（182-188），
         否则 `cols[1]=attr&15`、`cols[0]=attr>>4`（189-193）
       - 闪烁：`(cgablink & 8) && (attr & 0x80)` 时前景=背景（186-187）
       - 字符点阵：`fontdat[chr + cga->fontbase][cga->sc & 7]`，位序 `1 << (c ^ 7)`（197、202）
       - 光标：`drawcursor = (ma == ca) && con && cursoron`（181/218）时颜色异或 `0xffffff`（197）
     - **图形模式**（246-300）：320×200 4 色（246-282）、640×200 2 色（283-300）
   - 合成/调色板：`cgapal[]`（16 色 RGB）映射（312-323），composite 路径（312-318）可删
   - `displine++`、`sc` 恢复、`cgastat` 置 vsync 标志（325-330）
2. **`linepos == 1`（332-450）：推进扫描行 / 帧状态**
   - `timer_advance_u64(&cga->timer, cga->dispontime)`（334），`linepos = 0`（335）
   - `vsynctime` 递减，清 `cgastat` bit3（336-341）
   - 字符行末处理（342-346）、垂直调整 `vadj`（349-361）
   - `sc == crtc[9]` 时推进 `vc`；到 `crtc[7]`（vsync）时 **`video_blit_memtoscreen(...)`（402）+ `frames++`（403）
     + 设置 `video_res_x/y/bpp`（405-427）→ 一帧结束**，然后清 `firstline/lastline`、`cgablink++`、
     `oddeven ^= 1`（429-432）
   - 其余情况 `sc++`（435-440）
   - `cgastat &= ~1`（441-442）、光标行比较置 `con`（443-444）
   - 文本模式下把当前行 2×`crtc[1]` 字节从 `vram` 拷进 `charbuffer`（445-449）

**时序换算** `cga_recalctimings()`（`src/vid_cga.c:106-128`）：

```c
disptime   = (cgamode & 1) ? crtc[0]+1     : (crtc[0]+1) << 1;   // 文本模式 ×2
_dispontime = (cgamode & 1) ? crtc[1]      : crtc[1] << 1;
_dispofftime = disptime - _dispontime;
cga->dispontime  = _dispontime * CGACONST;    // CGACONST = clock/(19687503/11) * 2^32
cga->dispofftime = _dispofftime * CGACONST;   //           = 16MHz / 1.789773MHz ≈ 8.94 CPU 周期/字符时钟
```

`CGACONST` 定义在 `src/pit.c:39`，由 `setpitclock()` 每次重算；`setpitclock()` 末尾的
`video_updatetiming()`（`src/pit.c:45`）会重新计算视频访问等待周期（`src/video.c:560-724`）。

### 3.5 刷新提交：`changeframecount` / `fullchange` / blit 机制

| 符号 | 定义 | 实际作用 |
|---|---|---|
| `buffer32` | `src/video.c:908`，`initvideo()` 里 `create_bitmap(2048,2048)`（`:1081`） | 32 位 ARGB 帧缓冲，每帧全量重绘 |
| `changeframecount` | `src/video.c:504`（`= 2`） | 只有 SVGA/VGA 的增量重绘逻辑使用；**CGA 路径不读它** |
| `fullchange` | `src/video.c:512` | `cga_out()` 在写非光标 CRTC 寄存器时置 `fullchange = changeframecount`（`src/vid_cga.c:41`），但 CGA 渲染不读它 |
| `frames` | `src/video.c:508` | `cga_poll` 每帧 `frames++`（`src/vid_cga.c:403`），供 `runpc` 统计 fps |
| `video_frames` | `src/video.c:509` | `video_blit_memtoscreen()` 里自增（`src/video.c:1169`） |
| `video_refresh_rate` | `src/video.c:510` | `onesec()` 里赋值（`src/pc.c:205`） |
| `video_blit_memtoscreen()` | `src/video.c:1167-1182` | 记录 blit 参数并唤醒 blit 线程；`video_frames++` |
| `blit_thread()` | `src/video.c:1134-1146` | 等待事件 → 调 `video_blit_memtoscreen_func(...)` |
| `video_blit_memtoscreen_func` | `src/video.c:731` | 平台函数指针，由 `src/wx-sdl2-video.c:238` 设为 `sdl_blit_memtoscreen` |
| `video_wait_for_blit()` / `video_wait_for_blit()` | `src/video.c:1154-1165` | 线程同步；**裸机版可整体删除** |

**结论**：CGA 的每帧都是"从 `vram` 重算整幅 320×200/640×200/640×400 图像"，没有脏矩形机制。
`changeframecount`/`fullchange` 在 CGA 路径上只写不读，**裸机移植不需要实现它们**。

### 3.6 字体 ROM 需求（必读）

`fontdat[2048][8]` 定义在 `src/video.c:910`，由 `loadfont()`（`src/video.c:920-1059`）填充。
CGA 使用的 8×8 字模来自 **`roms/mda.rom`**：

```c
// src/mem_bios.c:62（loadbios 开头，四个 loadfont 之一）
loadfont("mda.rom", FONT_MDA);
```

`FONT_MDA` 分支（`src/video.c:932-955`）：

```c
for (c=0;c<256;c++) for (d=0;d<8;d++)  fontdatm[c][d]   = getc(f);   // 8×14 MDA 字模
for (c=0;c<256;c++) for (d=0;d<8;d++)  fontdatm[c][d+8] = getc(f);
fseek(f, 4096+2048, SEEK_SET);                                      // 偏移 0x1800
for (c=0;c<256;c++) for (d=0;d<8;d++)  fontdat[c][d]    = getc(f);   // 8×8 CGA 字模
```

实测 `roms/mda.rom` 大小 8192 字节，8×8 字模在文件偏移 **0x1800–0x1FFF**（256×8 = 2048 字节），
例如 `'A'` = `30 78 CC CC FC CC CC 00`，`0x01`（笑脸）= `7E 81 A5 81 BD 99 81 7E`。
**裸机版需要把这 2048 字节作为常量数组编进固件**（或从同一个 `mda.rom` 预处理生成头文件）。
`fontbase` 在 CGA 路径恒为 0（`cga_standalone_init` 没有设置它），所以字模索引就是字符码 0–255。

> 注意：`opt495sx.ami` 本身**不含** 8×8 CGA 字模。在 `opt495sx.ami` 中搜 `'A'` 的典型点阵
> `18 3C 66 7E 66 66 66 00` / `7C 66 66 7C 66 66 7C 00` 均无命中；字模属于显卡 ROM 而非主板 BIOS。

### 3.7 裸机版 80×25 文本 → 串口（ANSI）方案

**需要读取的寄存器/内存**（每帧或每次变化时）：

| 数据 | 地址 | 用途 |
|---|---|---|
| `cgamode` | 0x3D8 写入值 | bit0/1/3/4/5 判定模式与 40/80 列、显示使能、属性模式 |
| `cgacol` | 0x3D9 写入值 | 边界色 + 图形模式调色板选择（文本模式基本不用） |
| `crtc[0x0A]`/`crtc[0x0B]` | 0x3D4 索引 0x0A/0x0B 后的 0x3D5 | 光标起始/结束扫描行（用于判断光标是否可见） |
| `crtc[0x0E]`/`crtc[0x0F]` | 索引 0x0E/0x0F | 光标位置高/低 → 光标所在 80×25 坐标 |
| `crtc[0x0C]`/`crtc[0x0D]` | 索引 0x0C/0x0D | 起始地址（文本滚屏时页偏移） |
| `crtc[0x09]` | 索引 0x09 | 字符高度-1（文本 80×25 = 7） |
| 显存 | 0xB8000–0xB8F9F（80×25×2 = 4000 字节） | 每 2 字节 = 字符 + 属性 |
| `fontdat[256][8]` | 固件常量 | 只有需要"画"光标/反色时才用；纯 ANSI 输出可不查表 |

**文本模式 0/1/2/3 与 80×25 的判定**：`cgamode & 1` 为文本，`cgamode & 0x04` 为黑白，
`cgamode & 0x10` 为 80 列（0 = 40 列），`cgamode & 0x08` 为显示使能。
BIOS 的 INT 10h 模式 3 会写 `cgamode = 0x29` 附近、`crtc[0]=0x71`、`crtc[1]=0x50`、`crtc[9]=7`，
光标 `crtc[0x0A]=0x06`、`crtc[0x0B]=0x07`。

**渲染步骤**（替代 `cga_poll` 的 161-300 + `video_blit_memtoscreen`）：

```
1. 若 (cgamode & 0x09) != 0x09（非文本或显示关闭）→ 走降级路径（3.8）
2. 每帧取 25×80 字符/属性：(char, attr) = vram[(row*80+col)*2 .. +1]
3. 文本颜色 = attr & 0x0F，背景 = (attr >> 4) & 0x07（cgamode & 0x20 时）
4. 与上一帧的 2000 个 (char, attr) 比较，只把变化的格子用 ANSI 定位（ESC[row;colH）重画
5. 光标位置由 crtc[0x0E/0x0F] 得到（MA = row*80+col），可见性由 crtc[0x0A]/[0x0B] 与
   cga->con/cursoron 逻辑近似判断
6. 整屏清屏用 ESC[2J + ESC[H（切换模式/滚屏时）
```

**带宽事实**：USART1 115200 8N1 的有效载荷约 11520 B/s；80×25 = 2000 个字符，
即使每字符只发 1 字节，全屏一帧也要 0.17 s（加上 ANSI 定位码约 0.3–0.5 s）。
因此 50 Hz 的"视频刷新"不可能整屏输出，只能做差分/限速；PCem 侧 CGA 的帧率（默认 CRTC 时序下约 60 Hz）
只用于驱动 `cga_poll` 的半行定时器与 `frames` 统计，与串口输出速率无关。

**颜色降级**：CGA 16 色可用标准 ANSI 前景 30–37 / 90–97 与背景 40–47 / 100–107 近似，
低亮度 8 色与高亮度 8 色正好对应 ANSI 基本色/亮色。

### 3.8 图形模式 4/5/6 的降级

图形模式判定：`cgamode & 1 == 0`（`src/vid_cga.c:207-300`）。三种图形格式：

| 模式 | cgamode 特征 | PCem 渲染分支 |
|---|---|---|
| 4（320×200 4 色） | `& 2` 且 `!(& 16)` | `src/vid_cga.c:246-282` |
| 5（320×200 4 色灰） | 同上，`cgacol & 4` 变调色板 | 同上 |
| 6（640×200 2 色） | `& 2` 且 `& 16` | `src/vid_cga.c:283-300` |

**降级方案**：不实现像素渲染。在检测到 `cgamode` 从文本切到图形时，向串口输出一行
`[CGA graphics mode N 640x200/320x200 - text console only]`，并保留最后一份文本画面。
AMI BIOS POST 与 SETUP 全程使用文本模式，只有 `INT 10h` 显式切模式（例如某些 ROM 的
"视频 BIOS 初始化"或外部程序）才会进入图形模式；本项目无外部程序，实际不会触发。

---

## 4. 键盘输入路径

### 4.1 完整链路（宿主按键 → BIOS INT 9）

```
宿主键盘
  └─ SDL/RAWINPUT 事件                   src/wx-sdl2-display-win.c:233-275（WM_INPUT）
       └─ rawinputkey[scancode & 0x1ff] = !break   src/wx-sdl2-display-win.c:273
            │  下标 = PC 扫描码 set 1；E0 扩展键 |= 0x80（:259-268）
            ▼
  keyboard_poll_host()                   src/wx-sdl2-keyboard.c:16-22
       └─ pcem_key[c] = rawinputkey[c] > 0
            ▼
  runpc() 每 10 ms 调一次：
    keyboard_poll_host();                src/pc.c:535
    keyboard_process();                  src/pc.c:536
            ▼
  keyboard_process()                     src/keyboard.c:411-465
       比较 pcem_key[] 与 oldkey[]（429-431）
       → 按下：keyboard_send(scancodes[c].scancodes_make[d])（440-442）
       → 松开：keyboard_send(scancodes[c].scancodes_break[d])（445-447）
       → 重复：keydelay[c] >= 30 时每 10 帧重发 make（451-464）
            ▼
  keyboard_send = keyboard_at_adddata_keyboard    src/keyboard_at.c:791
       └─ key_queue[key_queue_end++] = val         :238-239
            ▼
  keyboard_at_poll()  100 µs timer              src/keyboard_at.c:98-176, timer_add :799
       └─ out_new = key_queue[...]（163-168）；置 STAT_OFULL；picint(2)（127-128）
            ▼
  BIOS 读 0x60                                src/keyboard_at.c:721-726
       └─ 返回 keyboard_at.out；清 STAT_OFULL；picintc(last_irq)
            ▼
  PIC IRQ1 → 386.c:258 picinterrupt() → 向量 0x09 → BIOS INT 9
```

### 4.2 注入接口（裸机只需要这三个入口）

| 接口 | 定义 | 签名 | 说明 |
|---|---|---|---|
| `pcem_key[272]` | `src/wx-sdl2-keyboard.c:4`（声明 `src/keyboard.h:6`） | `uint8_t[272]` | **下标 = PC 扫描码 set 1（E0 键 = 0x80 \| code）** |
| `keyboard_process()` | `src/keyboard.c:411` | `void` | 对比 `pcem_key`/`oldkey`，自动发 make/break + 重复 |
| `keyboard_send_scancode(int code, int is_break)` | `src/keyboard.c:467-484` | `void` | 直接发一个键的 make/break；`code` 同为 set 1 下标 |
| `keyboard_send`（函数指针） | `src/keyboard.c:387` | `void (*)(uint8_t)` | 由 `keyboard_at_init()` 指向 `keyboard_at_adddata_keyboard` |
| `keyboard_poll`（函数指针） | `src/keyboard.c:388` | `void (*)()` | 由 `keyboard_at_init()` 指向 `keyboard_at_poll` |

`keyboard_send_scancode()` 的用法示例就是 PCem 自己的 Ctrl-Alt-Del：
`keyboard_send_scancode(29, 0)` / `(56, 0)` / `(83, 0)`（`src/pc.c:392-397`），
其中 29 = 0x1D（Ctrl）、56 = 0x38（左 Alt）、83 = 0x53（Del）。

**扫描码映射数据**：`at_scancodes` 指向 `scancode_set2[]`（`keyboard_at_init()` 在
`src/keyboard_at.c:796-797` 设置 `SCANCODE_SET_2`），表在 `src/keyboard.c:88-160`，
共 272 项，每项 `{make[8], break[8]}`。表下标是 **set 1 码**，值是 **set 2 码**（make/break）。
几个实测条目（用脚本解析该数组得到）：

| 下标（set1） | 键 | set 2 make | set 2 break |
|---|---|---|---|
| 0x01 | Esc | `0E` | `F0 0E` |
| 0x04 | 3 | `26` | `F0 26` |
| 0x1C | Enter | `5A` | `F0 5A` |
| 0x1D | 左 Ctrl | `14` | `F0 14` |
| 0x1E | A | `1C` | `F0 1C` |
| 0x2A | 左 Shift | `12` | `F0 12` |
| 0x38 | 左 Alt | `11` | `F0 11` |
| 0x3B | F1 | `05` | `F0 05` |
| 0x3C | F2 | `06` | `F0 06` |
| 0x44 | F10 | `09` | `F0 09` |
| 0x47 | KP7 / Home（小键盘） | `6C` | `F0 6C` |
| 0x48 | KP8 / Up（小键盘） | `75` | `F0 75` |
| 0x50 | KP2 / Down（小键盘） | `72` | `F0 72` |
| 0x53 | KP. / Del（小键盘） | `71` | `F0 71` |
| 0xC7 | Home（扩展） | `E0 6C` | `E0 F0 6C` |
| 0xC8 | Up（扩展） | `E0 75` | `E0 F0 75` |
| 0xC9 | PgUp（扩展） | `E0 7D` | `E0 F0 7D` |
| 0xCB | Left（扩展） | `E0 6B` | `E0 F0 6B` |
| 0xCD | Right（扩展） | `E0 74` | `E0 F0 74` |
| 0xCF | End（扩展） | `E0 69` | `E0 F0 69` |
| 0xD0 | Down（扩展） | `E0 72` | `E0 F0 72` |
| 0xD1 | PgDn（扩展） | `E0 7A` | `E0 F0 7A` |
| 0xD2 | Insert（扩展） | `E0 70` | `E0 F0 70` |
| 0xD3 | Delete（扩展） | `E0 71` | `E0 F0 71` |

**执行路径**：`keyboard_at_adddata_keyboard()` 若 `keyboard_at.translate` 为 1（BIOS 写 0x60
命令字节 bit6 后），会把收到的 set 2 码经 `at_translation[]`（`src/keyboard_at.c:68-86`）
转成 set 1 码再入队（`:223-237`）；否则原样入队。两条路径都已实现，串口输入无需关心。

### 4.3 串口字符 → 扫描码的映射

**事件语义**：字符到达 USART1 时视为"按键按下"，随后需产生"松开"，否则 BIOS 的击键缓冲会卡键。
两种做法：

- **做法 A（推荐，复用 PCem 的重复逻辑）**：
  1. 用一张 `char → set1 码` 表把 ASCII 转成下标 `k`
  2. `pcem_key[k] = 1`，调用一次 `keyboard_process()`（或让主循环的 `keyboard_process()` 处理）
  3. 下一帧 `pcem_key[k] = 0`，再调 `keyboard_process()`
  - 优点：自动获得 make/break、重复延迟、与 PCem 行为一致
  - 缺点：按下期间若主循环阻塞（例如串口发送整屏），make/break 会被延迟
- **做法 B（直接注入）**：
  ```c
  keyboard_send_scancode(k, 0);   // make
  keyboard_send_scancode(k, 1);   // break
  ```
  `keyboard_send_scancode()`（`src/keyboard.c:467`）内部直接遍历 `scancodes[k]` 并调用
  `keyboard_send()`，**不经过 `pcem_key`**，不受 `keyboard_scan` 关闭影响（`keyboard.c:472` 检查
  `keyboard_scan`，正常为 1）。缺点：连续两个 scancode 立即入队，`keyboard_at_poll` 每 100 µs 取一个，
  BIOS 侧看到的是正常 AT 键盘时序。

**最小 ASCII 映射表**（set 1 下标）：

| 字符 | 下标 | 字符 | 下标 | 字符 | 下标 |
|---|---|---|---|---|---|
| `a`–`z` | 0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x03,0x2D,0x2C | `0`–`9` | 0x0B,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A | Enter | 0x1C |
| Esc | 0x01 | Backspace | 0x0E | Tab | 0x0F |
| Space | 0x39 | `-`/`=` | 0x0C/0x0D | `[`/`]` | 0x1A/0x1B |
| `;`/`'` | 0x27/0x28 | `` ` `` | 0x29 | `\` | 0x2B |
| `,`/`.`/`/` | 0x33/0x34/0x35 | 左 Shift | 0x2A | 左 Ctrl | 0x1D |
| 左 Alt | 0x38 | F1–F10 | 0x3B–0x44 | Delete | 0xD3（扩展）/ 0x53（小键盘） |
| Up/Down/Left/Right | 0xC8/0xD0/0xCB/0xCD | Home/End/PgUp/PgDn | 0xC7/0xCF/0xC9/0xD1 | Ins | 0xD2 |

（大写字母 = 左 Shift 的 make + 字母 make + 两个 break，即先 `keyboard_send_scancode(0x2A,0)`；
SETUP 里方向键/Enter/Esc 足够，大小写不敏感。）

### 4.4 BIOS 进 SETUP / 响应按键所需的最小可行实现

1. **8042 自检需要通过**（否则 BIOS 报 `Keyboard error.` / `KB/Interface error.` 并停下）：
   - 0x64 写 `0xAA` → 读 0x60 得 `0x55`（`src/keyboard_at.c:522-544`）
   - 0x64 写 `0xAB` → 读 0x60 得 `0x00`（`src/keyboard_at.c:546-548`）
   - 0x64 写 `0x60` + 0x60 写命令字节（`mem[0]`，`src/keyboard_at.c:494-503` / `:278-288`）
   - 0x64 写 `0xAE`（使能键盘，`src/keyboard_at.c:554-556`）
   - 键盘命令 `0xF4` → 回 `0xFA`（`src/keyboard_at.c:433-436`）
2. **IRQ1 路径**：`picint(2)` → PIC 的 `pic_interrupt()` 返回 0x09（PIC1 vector 基址由 ICW2 设定，
   BIOS 通常写 0x08）→ `exec386` 在 `I_FLAG` 开时派发（`src/386.c:256-285`）→ BIOS INT 9 读 0x60。
3. **进 SETUP 的键**：AMI BIOS POST 检测 `Del`。真实键盘的 Del 是扩展键（set1 `E0 53`），
   对应下标 0xD3；小键盘 Del 是 0x53。文档 ROM 中提示字符串为
   `Enter Setup by Pressing the <DEL> key`（偏移 0x0C40）与 `Hit <DEL>, If you want to run SETUP`（0x74BB）。
   串口输入时 `keyboard_send_scancode(0xD3, 0/1)` 与 `keyboard_send_scancode(0x53, 0/1)` 都应尝试；
   若 BIOS 只接受无 E0 前缀的 0x53，用之。
4. **键盘中断使能**：`keyboard_at.mem[0]` bit0 需要为 1（`src/keyboard_at.c:281-283` 的 `wantirq`），
   BIOS 的命令字节写入会设置它；初始 `mem[0]=0x11` 已含 bit0。
5. **`keyboard_scan`**：`0xF4`/0xF5 控制（`src/keyboard_at.c:434`、`:438`），
   `keyboard_at_reset()` 置 1（`:776`）。

---

## 5. 主循环与时序

### 5.1 `runpc()` 逐行（`src/pc.c:513-591`）

```c
void runpc()
{
        char s[200];
        int done=0;
        int cycles_to_run = cpu_get_speed() / 100;              // 517  16MHz → 160000
        override_drive_a = override_drive_b = 0;                // 519
        startblit();                                            // 521  平台互斥锁
        if (is386)                                              // 523
        {
                if (cpu_use_dynarec)                            // 525
                        exec386_dynarec(cycles_to_run);         // 526
                else
                        exec386(cycles_to_run);                 // 528  本项目路径
        }
        else if (AT) exec386(cycles_to_run);                    // 531
        else         execx86(cycles_to_run);                    // 533
        keyboard_poll_host();                                   // 535  平台层：rawinputkey → pcem_key
        keyboard_process();                                     // 536  按键变化 → 扫描码
        pollmouse();                                            // 538  本项目可删（无鼠标）
        joystick_poll();                                        // 539  可删
        endblit();                                              // 540
        framecountx++;                                          // 542
        framecount++;                                           // 543
        if (framecountx>=100)                                   // 544
        {
                // 每 100 次 runpc（≈1 秒）统计一次：mips/flops/各种 codegen 计数（546-583）
                // 然后 updatestatus=1; emu_fps = frames; frames = 0;（576-582）
        }
        if (win_title_update) { ... set_window_title(...); }    // 584-589  可删
        done++;                                                 // 590
}
```

**逐项说明**：

| 项 | 位置 | 说明 |
|---|---|---|
| `cycles_to_run` | `src/pc.c:517` | `cpu_get_speed()/100`；`cpu_get_speed()` 返回 `cpu_turbo ? turbo_speed : nonturbo_speed`（`src/cpu.c:2190-2195`）。本机型 16 MHz → 每次 `runpc()` 预算 160000 个 CPU 周期 = 10 ms |
| `exec386(cycs)` | `src/386.c:148-306` | `cycles += cycs`（156）；内层循环按 `timer_target - tsc + 1` 分批执行指令（160、166）；每执行一条 `ins_cycles -= cycles; tsc += ins_cycles`（290-291）；到 `timer_target` 时 `timer_process()`（303-304） |
| `cpuspeed2` | `src/pc.c:163`、`:299`、`:595` | **遗留变量**：`initpc()` 设 `cpuspeed2 = AT ? 2 : 1`，`fullspeed()` 设 `cpuspeed2 = cpuspeed`；`runpc()` 不读它。可删 |
| `atfullspeed` | `src/pc.c:84`、`:301`、`:596-606` | 同上，只在 `fullspeed()` 内部作为"是否已切全速"的门闩；`runpc()` 不读。可删 |
| `fullspeed()` | `src/pc.c:593-607` | 首次调用（`initpc` 358 行）设置 PIT 时钟为 CPU `rspeed` |
| `speedchanged()` | `src/pc.c:609-615` | CPU 频率变化时重设 PIT 时钟，平台层在设置界面调用 |
| frame 计时 | 无 | `runpc()` 内部**没有帧计时**；100 Hz 节拍是平台层的 `drawits` 循环（`src/wx-sdl2.c:191-217`，每 10 ms 一次）。真实的"帧"由 CGA 在 `cga_poll` 的 vsync 处 `frames++`（`src/vid_cga.c:403`） |
| `onesec()` | `src/pc.c:201-208` | `fps=framecount; framecount=0; video_refresh_rate=video_frames; video_frames=0; win_title_update=1`。**由平台 `SDL_AddTimer(1000, timer_onesec, NULL)` 调用**（`src/wx-sdl2.c:291-293`、`:678`），不在 `runpc()` 里 |
| `framecount` / `framecountx` | `src/pc.c:542-543` | `framecountx` 每 100 次 `runpc()` 触发统计块；`framecount` 只在 `onesec()` 里读到并清零 |

**`exec386()` 的关键行**（`src/386.c:148-306`）：

```c
cycles += cycs;                                             // 156
while (cycles>0)                                            // 158
{
        int cycle_period = (timer_target - (uint32_t)tsc) + 1;   // 160
        x86_was_reset = 0;                                  // 162
        while (cycdiff < cycle_period)                      // 166
        {
                ... 取指/译码/执行 ...                       // 176-189
                if (cpu_state.abrt) { ... }                 // 194-216
                if (cpu_state.smi_pending) {...}            // 218-222
                else if (trap) {...}                        // 223-243
                else if (nmi && nmi_enable && nmi_mask) {...}   // 244-255
                else if ((cpu_state.flags & I_FLAG) && pic_intpending)  // 256
                        temp = picinterrupt();              // 258
                ins++; insc++;                              // 287-288
                ins_cycles -= cycles;                       // 290
                tsc += ins_cycles;                          // 291
                cycdiff = oldcyc - cycles;                  // 293
        }
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc))   // 303
                timer_process();                            // 304
}
```

要点：
- CPU 周期账本只有 `cycles`（剩余预算）与 `tsc`（累计周期）两个变量
- **所有设备定时器在 `tsc` 追上 `timer_target` 时由 `timer_process()` 批量执行**（`src/timer.c:97-114`）
- 中断检查与定时器处理在同一层循环里，`pic_intpending` 是纯软件标志
- 双/三重故障路径会 `softresetx86()`（`src/386.c:211`），键盘控制器复位命令也走 `softresetx86()`

### 5.2 `timer.c` 的 `pc_timer_t` 机制（`src/timer.c` 134 行 + `src/timer.h` 142 行）

**数据结构**（`src/timer.h:18-28`）：

```c
typedef struct pc_timer_t {
        uint32_t ts_integer;            // 到期时刻的 tsc 整数部分（CPU 周期）
        uint32_t ts_frac;               // 32 位小数部分
        int enabled;
        void (*callback)(void *p);
        void *p;
        struct pc_timer_t *prev, *next;
} pc_timer_t;
```

**核心机制**：

| 元素 | 位置 | 说明 |
|---|---|---|
| `timer_head` | `src/timer.c:10` | 按到期时间升序的单向/双向链表（`prev/next` 构成双向，但只从 head 弹出） |
| `timer_target` | `src/timer.c:6` | = `timer_head->ts_integer`，即最近的到期时刻，供 `exec386` 判断何时调 `timer_process()` |
| `TIMER_USEC` | `src/timer.c:5` | 1 µs 对应的 32:32 CPU 周期数，由 `setpitclock()` 计算（`src/pit.c:54`） |
| `timer_enable()` | `src/timer.c:12-64` | 按 `TIMER_LESS_THAN` 插入有序链表（39 行宏，`src/timer.h:53`） |
| `timer_disable()` | `src/timer.c:65-83` | 摘链 |
| `timer_remove_head()` | `src/timer.c:84-95` | 弹头 |
| `timer_process()` | `src/timer.c:97-114` | 循环弹出所有 `ts_integer <= tsc` 的定时器并调 callback；最后更新 `timer_target` |
| `timer_reset()` | `src/timer.c:116-122` | `timer_target=0; tsc=0; timer_head=NULL` |
| `timer_add()` | `src/timer.c:124-134` | `memset` 定时器、设 callback、`start_timer` 非 0 时 `timer_set_delay_u64(timer, 0)` |
| `timer_advance_u64()` | `src/timer.h:61-72` | 续期：加 delay 并重新 `timer_enable` |
| `timer_set_delay_u64()` | `src/timer.h:76-85` | 设 `ts = tsc + delay` 并 `timer_enable` |
| `timer_get_remaining_u64()` | `src/timer.h:117-129` | 剩余时间（32:32），PIT 读回用 |
| `TIMER_LESS_THAN` / `TIMER_LESS_THAN_VAL` / `TIMER_VAL_LESS_THAN_VAL` | `src/timer.h:53-57` | 用 **int32 差值**比较，依赖 32 位回绕，因此单个定时器周期 ≤ 2^31 个 CPU 周期（约 134 s @16MHz） |

**已知隐患（移植时要注意）**：

- `timer_remove_head()`（`src/timer.c:84-95`）在弹出最后一个定时器后，`timer_head` 变成 `NULL`，
  紧接着第 91 行 `timer_head->prev = NULL` **空指针解引用**；`timer_process()` 第 113 行
  `timer_target = timer_head->ts_integer` 同样。PCem 里因为 PIT 通道 0/1、RTC 等定时器几乎总有一个
  常驻（`timer_add(..., start_timer=1)`）才不触发。裸机版移植时应补上 `if (timer_head)` 判断。
- `timer_enable()` 第 21 行 `fatal("timer_enable - timer->next\n")` 依赖"重复 enable 会先 disable"的约定。
- `timer_process()` 只在 `exec386` 里被调用；若某轮 `cycles_to_run` 为 0（`cpu_get_speed()<100`），
  定时器不会推进——16 MHz 下不会发生。

**定时器使用者清单**（本机型）：

| 设备 | 定时器 | 周期 | 定义位置 |
|---|---|---|---|
| PIT 通道 0/1/2 | `pit.timer[0..2]` | 由通道模式决定 | `src/pit.c:652-654` |
| RTC 周期中断 | `nvr->rtc_timer` | REGA.RS 决定 | `src/nvr.c:485` |
| RTC 1 Hz 计时 | `nvr->onesec_timer` | 10 ms | `src/nvr.c:486`、`:171` |
| RTC 更新结束 | `nvr->update_end_timer` | 2228 µs | `src/nvr.c:487`、`:167` |
| 8042 轮询 | `keyboard_at.send_delay_timer` | 100 µs | `src/keyboard_at.c:799`、`:100` |
| CGA 半行 | `cga->timer` | `dispofftime`/`dispontime` | `src/vid_cga.c:455`、`:475` |
| FDC 传输 | `fdc.timer` | 无盘时不启动 | `src/fdc.c:1360` |

### 5.3 裸机版定时域设计（STM32F429）

| 时钟域 | 频率 | 实现方式 | 说明 |
|---|---|---|---|
| 虚拟 CPU 周期 `tsc` | 16 MHz | **纯软件计数器**，`exec386` 内每指令累加（`src/386.c:291`） | 不需要硬件定时器；`cycles_to_run = 16 000 000/100 = 160 000` |
| 主循环节拍 | 100 Hz（10 ms） | 1 个 STM32 定时器中断（或主循环轮询），每次调用 `runpc()` 等价逻辑 | 对应 `src/wx-sdl2.c:197-204` |
| PIT 1.193182 MHz | 派生 | `PITCONST = 16000000/1193182 * 2^32`（`src/pit.c:38`） | 硬件上不存在；PIT 只是 `tsc` 上的定时器 |
| RTC 32768 Hz / 1 Hz | 派生 | `RTCCONST = clock/32768*2^32`（`src/pit.c:53`），`onesec_timer` 10 ms×100 | 同 PIT |
| CGA 像素时钟 | 1.789773 MHz（`19687503/11`） | `CGACONST = clock/(19687503/11)*2^32`（`src/pit.c:39`） | CGA 行/帧时序由 `cga_poll` 的半行定时器驱动 |
| `onesec` | 1 Hz | 平台定时器（PCem 用 `SDL_AddTimer(1000)`） | 只用于 fps 统计/标题，裸机可删 |
| 串口帧率 | ≤ 50 Hz（越低越稳） | 软件节流 | 见 3.7 的带宽说明 |

**换算示例**（`clock = 16 000 000`）：

```
PITCONST  = 16000000 / 1193182      = 13.4095   CPU 周期 / PIT tick
CGACONST  = 16000000 / 1789773      = 8.9397    CPU 周期 / CGA 字符时钟
RTCCONST  = 16000000 / 32768        = 488.28125 CPU 周期 / RTC tick
TIMER_USEC= 16000000 / 1000000      = 16        CPU 周期 / µs
PIT 默认 65536 计数 → 65536 * 13.4095 ≈ 878,880 CPU 周期 ≈ 54.93 ms（≈18.2 Hz，BIOS 会设成 0xFFFF 或 0）
```

裸机最小硬件配置：**1 个 10 ms 周期中断 + 1 个 USART1 收发中断**。其余全部由软件 `tsc` 推进。
若想减少中断抖动，可用 DWT->CYCCNT 做微秒级延时（例如 8042 的 100 µs 轮询可以合并进 10 ms/1 ms 节拍）。

### 5.4 `resetpchard()` 的设备 reset 顺序（照抄清单）

`src/pc.c:400-494` 的完整顺序（去掉与设备无关的 CD-ROM/声音分支）：

```
 1. device_close_all();                              // 402  关闭全部设备
 2. mouse_emu_close();                               // 403  可删
 3. device_init();                                   // 404  清空设备表
 4. timer_reset();                                   // 406  tsc=0、清定时器链表
 5. sound_reset();                                   // 407  可删（空实现）
 6. io_init();                                       // 408  清 65536 个端口 handler
 7. cpu_set();                                       // 409  选 CPU 型号、定 cpuspeed/is386/isa_cycles
 8. mem_alloc();                                     // 410  分配 RAM、页表、查找表
 9. fdc_init();                                      // 411  FDC 定时器/默认参数
10. disc_reset();                                    // 412  空盘列表
11. disc_load(0, discfns[0]); disc_load(1, ...);     // 413-414  本项目跳过
12. model_init();                                    // 418  → at_opti495_init() → 本文第 1 节全部
13. mouse_emu_init();                                // 419  可删
14. video_init();                                    // 420  → device_add(&cga_device) → cga_standalone_init()
15. speaker_init();                                  // 421  可删（或留空）
16. lpt1_device_init();                              // 422  可删
17. sound_card_init(...);                            // 429  可删
18. [GUS/GAMEBLASTER/SSI2001/voodoo 的条件 device_add]  // 430-437  全删
19. hdd_controller_init(hdd_controller_name);        // 438  "none" → null_hdd_device
20. pc_reset();                                      // 439  → resetx86/dma_reset/fdc_reset/pic_reset/
                                                     //      serial_reset/setpitclock/ali1429_reset
21. resetide();                                      // 441  IDE 设备签名（无 IDE 时仅清结构）
22. loadnvr();                                       // 443  CMOS 读入（无文件 → 全 0xFF）
23. ali1429_reset();                                 // 449  486 芯片组，可删
24. keyboard_at_reset();                             // 451  8042 复位到初始状态
25. cpu_cache_int_enabled = cpu_cache_ext_enabled = 0; // 453
26. image_close(); ... cdrom ...                     // 457-488  全删
27. sound_update_buf_length();                       // 490  可删
28. cpu_set_turbo(1);                                // 491  → setpitclock(turbo_speed)
29. cycles = cycles_main = 0;                        // 493
```

设备自身的 reset 顺序（第 20 步展开，`src/pc.c:210-228`）：

```
resetx86()  → dma_reset() → fdc_reset() → pic_reset() → serial_reset()
→ setpitclock(16000000) → ali1429_reset()
```

---

## 6. 无盘 BIOS POST 期望行为（`opt495sx.ami` 实证）

### 6.1 ROM 实证数据（直接读文件得到）

| 项目 | 实测值 |
|---|---|
| 文件大小 | 65536 字节（0x10000） |
| `biosmask` | 0xFFFF（`src/mem_bios.c:67` 初值，AMI386DX 分支不覆盖） |
| ROM 加载 | `romfread(rom, 65536, 1, f)`（`src/mem_bios.c:328-333`） |
| 复位向量（偏移 0xFFF0） | `EA 5B E0 00 F0` = `JMP F000:E05B` |
| BIOS 日期（偏移 0xFFFF5） | `"06/06/92"` |
| 机型 ID（偏移 0xFFFFA） | `00 FC` |
| 55AA 签名 | 未出现在 0xFFFFE（该处为 `FC 00`）；文件内 55AA 出现在 0x27BF、0x27D0、0x321B、0x322B、0x3232、0x323F、0x36E4、0x36FF、0xF6B6、0xF6DF、0xF7A6、0xF7DE |
| 首 0x5F 字节 | `"0123"` + `"AMIBIOS(C)AMI06/06/1992"` 的每字符 4 次展开（4 片 ROM 的标识区格式，不影响执行） |

**F 段映射**：`mem_add_bios()`（`src/mem.c:1345-1369`）建 8 个 4 KB 段：
`0xF0000→rom[0x0000]`、`0xF4000→rom[0x4000]`、`0xF8000→rom[0x8000]`、`0xFC000→rom[0xC000]`
（`mem_read_bios()` 用 `rom[addr & biosmask]`，`src/mem.c:1093-1106`；`0x30000 & 0xFFFF = 0`）。
高位映射 `0xFFFE0000..0xFFFFFFFF` 同理（`src/mem.c:1359-1366`）。
AT 分支额外映射 `0xE0000–0xEFFFF`（`src/mem.c:1349-1352`），因 `biosmask=0xFFFF`，
E 段读到的其实是 F 段同一份内容（`0x20000 & 0xFFFF = 0`）——这是 PCem 对 64 KB BIOS 的实际行为。

**POST/SETUP 关键字符串偏移**（在 ROM 内的线性偏移）：

| 偏移 | 字符串 |
|---|---|
| 0x0005 | `AMIBIOS(C)AMI06/06/1992`（4×展开） |
| 0x005F | ` Date:-06/06/92 (C)1985-1992,AMI` |
| 0x0080 | `American Megatrends Inc.,All Rights Reserved.All Product names are trademarks of their respective Companies.` |
| 0x03FB | `AMIBIOS System Configuration (C) 1985-1992, American Megatrends Inc.,   ` |
| 0x040A | `AMIBIOS System Configuration`（配置表标题，同上） |
| 0x04C8 | `Floppy Drive A:    :` |
| 0x0528 | `Base Memory Size   :` |
| 0x0558 | `Hard Disk C: Type  :` |
| 0x06D6 | `Color 80x25` |
| 0x0761 | `STANDARD CMOS SETUP` |
| 0x0B7A | `BIOS SETUP UTILITIES` |
| 0x0BC7 | `NO CMOS SETUP PRESENT` |
| 0x0BF1 | `Improper Use of Setup may Cause Problems !!` |
| 0x0C40 | `Enter Setup by Pressing the <DEL> key` |
| 0x0CF7 | `Hit <ESC> to Stop now, Any other Key to Continue` |
| 0x0E73 | `No Hard Disk Installed` |
| 0x6BF6 | `SYSTEM HALTED` |
| 0x6C40 | `Base Memory :`（SETUP 主菜单） |
| 0x6C84 | `Ext. Memory :` |
| 0x6D0B | `Keyboard`（SETUP 项） |
| 0x712C | `CH-2 timer error` |
| 0x713D | `INTR #1 error` |
| 0x7159 | `CMOS battery state low` |
| 0x718C | `CMOS checksum failure` |
| 0x71F8 | `Keyboard error.` |
| 0x7207 | `KB/Interface error.` |
| 0x721A | `CMOS memory size mismatch.` |
| 0x7234 | `FDD controller failure` |
| 0x724B | `HDD controller failure` |
| 0x72A2 | `CMOS time & date not set` |
| 0x72E3 | `RUN SETUP UTILITY` |
| 0x72F5 | `Press <F1> to RESUME` |
| 0x730A | `8042 GATE-A20 ERROR` |
| 0x7334 | ` KB OK`（内存测试计数） |
| 0x733B | `DMA #2 ERROR` |
| 0x7348 | `DMA #1 ERROR` |
| 0x736D | `NO ROM BASIC` |
| 0x737C | `DISKETTE BOOT FAILURE` |
| 0x7394 | `INVALID BOOT DISKETTE` |
| 0x73C2 | `Insert BOOT diskette in A:` |
| 0x73DE | `Press any key when ready` |
| 0x74BB | `Hit <DEL>, If you want to run SETUP` |
| 0x74DF | `WAIT` |

### 6.2 预期屏幕（1 MB 内存、无软驱、无硬盘、CMOS 无效）

内存配置依据：机型 `min_ram = 1`、`ram_granularity = 1`（`src/model.c:217`），
AT 且 granularity < 128 时下限按 `min_ram * 1024` 计（`src/pc.c:752-754`），
即 `mem_size = 1024`（KB）→ 常规 640 KB + 扩展 384 KB。

**上电冷启动（CMOS = 0xFF）时 AMI POST 的两个阶段**：

1. **POST 自检阶段**：屏幕左上角先出现内存测试计数（`... KB OK`，偏移 0x7334），
   该阶段依赖 CPU 正常运行、PIC/PIT/DMA/RTC/8042 自检通过。
   - 任一自检失败会打印对应错误行（`CH-2 timer error`、`DMA #1 ERROR`、`CMOS battery state low`、
     `Keyboard error.`、`FDD controller failure` …）
   - 若 `CMOS battery state low` / `CMOS checksum failure` / `CMOS system options not set` 之一出现，
     后面会跟 `RUN SETUP UTILITY` + `Press <F1> to RESUME`
2. **配置表阶段**：标题 `AMIBIOS System Configuration (C) 1985-1992, American Megatrends Inc.,`
   （0x3FB），下面是固定宽度表格（字符串均可在 ROM 中找到）：

```
 Main Processor     : 80386DX
 Numeric Processor  : None                ← fpu=none
 Floppy Drive A:    : None                ← CMOS 默认 Not Installed
 Floppy Drive B:    : None
 Display Type       : Color 80x25         ← CGA
 AMIBIOS Date       : 06/06/92
 Base Memory Size   : 640 KB
 Ext. Memory Size   : 384 KB              ← 1 MB 总内存
 Hard Disk C: Type  : Not Installed       ← 无 IDE
 Hard Disk D: Type  : Not Installed
 Serial Port(s)     : None                ← 串口端口未实现时（若保留 serial.c 则为 3F8/2F8）
 Parallel Port(s)   : None                ← LPT 未实现时
Hit <DEL>, If you want to run SETUP
```

（`80386DX`、`Color 80x25`、`Base Memory Size`、`Ext. Memory Size`、`Floppy Drive A:`、
`Hard Disk C: Type`、`Serial Port(s)`、`Parallel Port(s)` 等字符串均在 ROM 0x4C8–0x6D6 区间。）

3. **CMOS 确认失败时**：屏幕出现 `CMOS battery state low` / `CMOS checksum failure` 等，
   然后 `RUN SETUP UTILITY` + `Press <F1> to RESUME`；按 F1 继续启动，按 Del 进 SETUP。
   若在 SETUP 中改完并 `WRITE TO CMOS AND EXIT`（或 `AUTO CONFIGURATION WITH BIOS DEFAULTS`），
   下一次启动（CMOS 有效）就只显示配置表 + `Hit <DEL>`。
4. **无盘启动阶段**：硬盘不存在、软驱无盘时，AMI BIOS 会走到 INT 19h：
   - 优先 A: → `DISKETTE BOOT FAILURE` / `DRIVE NOT READY ERROR` / `Insert BOOT diskette in A:`
     `Press any key when ready`（0x737C/0x7394/0x73C2/0x73DE）
   - 或 `NO ROM BASIC`（0x736D）后 `SYSTEM HALTED`（0x6BF6）
   - 具体走向取决于 SETUP 里的 `System Boot Up Sequence`（ROM 0xB400 区间有该选项字符串）

### 6.3 判据字符串（证明模拟器跑对的最小集合）

按出现顺序，屏幕上依次应能抓到（ASCII 直出串口）：

1. `KB OK`（内存测试，0x7334）—— 证明 CPU、内存、PIT、PIC、DMA、RTC 基本工作
2. `AMIBIOS System Configuration (C) 1985-1992, American Megatrends Inc.,`（0x3FB）—— 证明 CGA 文本输出工作
3. `80386DX`、`Color 80x25`、`Base Memory Size`、`Ext. Memory Size`（0x4C8–0x6D6）—— 证明 CMOS/配置表解析工作
4. `Hit <DEL>, If you want to run SETUP`（0x74BB）—— 证明 POST 完成
5. `CMOS battery state low` / `CMOS checksum failure` / `RUN SETUP UTILITY` / `Press <F1> to RESUME`
   （0x7159/0x718C/0x72E3/0x72F5）—— 证明 RTC/CMOS 端口正确（这是首次上电的**预期**路径）
6. 按键 Enter/F1 后 `DISKETTE BOOT FAILURE` / `Insert BOOT diskette in A:` / `SYSTEM HALTED` —— 证明 8042→IRQ1→BIOS 键盘链路工作
7. 按 Del 后出现 SETUP 主菜单（`BIOS SETUP UTILITIES` 0xB7A 之后、`STANDARD CMOS SETUP` 0x761 等）
   —— 证明完整键盘输入 + SETUP 可用

### 6.4 各设备需要工作到什么程度

| 设备 | 最低要求 | 失败时的 POST 表现 |
|---|---|---|
| PIC 8259 双片 | ICW1-4/OCW1-3 正确；IRQ0（PIT）与 IRQ1（键盘）能派发；读 IRR/ISR | `INTR #1 error` / `INTR #2 error` |
| PIT 8254 | 通道 0 产生 IRQ0；通道 2 输出可在 0x61 bit5 读到翻转；通道 1 翻转 0x61 bit4；计数读回 | `CH-2 timer error` |
| DMA 8237 | 主/从片寄存器读写、状态位、掩码、页寄存器 | `DMA #1 ERROR` / `DMA #2 ERROR` |
| RTC/CMOS | 0x70/0x71 可读写、REGA 的 UIP 位会周期性置 1、REGD bit7（VRT）=1、REGC 读后清 0 | `CMOS battery state low` / `CMOS checksum failure` / `CMOS time & date not set` |
| 8042 | 0xAA→0x55、0xAB→0x00、0x60/0x64 寄存器、0xAE 使能、IRQ1 与读 0x60 清中断、0xD1 写 A20 | `Keyboard error.` / `KB/Interface error.` / `8042 GATE-A20 ERROR` |
| FDC | 0x3F4 读回 0x80、0x3F7 读回 0x01，其余端口有响应 | `FDD controller failure`（若 CMOS 里软驱类型非 None 且无 FDC 控制器） |
| IDE | 无（端口不注册、读 0xFF） | 无专用提示；配置表显示 `Not Installed` |
| OPTi 495 | 0x22/0x24 索引-数据对；索引 0x22 写决定 F000 段 shadow | 写错会导致 POST 代码取指异常/跑飞 |
| CGA | 0x3D4/0x3D5/0x3D8/0x3D9 可读写；0x3DA bit0/bit3 会变化；0xB8000 显存可读写 | 无输出/花屏 |

**A20 的关键点**：`opt495.c` 没有实现快速 A20（端口 0x92 在本机型**未注册**——`at_opti495_init`
没有对应 handler，`grep` 全源码确认 `0x92` 只出现在 `acc2168/headland/intel/piix/ps1/ps2` 等机型）。
本机型的 A20 由 **8042 输出口 bit1** 控制：`0x64 0xD1` + `0x60 bit1`（`src/keyboard_at.c:301-311`），
以及 `0xAA` 自检时输出口被置 0xCF（`:543`）。所以 8042 的 0xD1/A20 逻辑需要实现，
否则 BIOS 在保护模式/高端内存测试时会报 `8042 GATE-A20 ERROR`（0x730A）。

---

## 7. 宿主依赖清单（设备 / 视频 / 键盘 / 主循环路径）

### 7.1 日志与致命错误

| 依赖 | 出现位置（示例） | 处置 |
|---|---|---|
| `pclog()` | 几乎所有文件；**`#define printf pclog`（`src/ibm.h:14`）使所有 `printf` 也进日志** | 裸机改为写 USART 调试通道（注意与 CGA 输出共用 USART1，需加前缀/缓冲）；也可整体空实现 |
| `fatal()` | `src/pc.c:112-134`：写日志 + `savenvr()` + `dumppic()` + `dumpregs()` + `exit(-1)` | 裸机改为死循环/复位；`savenvr`/`dumppic`/`dumpregs`/`exit` 不可用 |
| `warning()` | 少量文件 | 可空实现 |
| `timetolive` / `cycles -= 99999999` | `src/386.c:295-300`、`src/wx-sdl2.c:230` | 可删 |

### 7.2 文件 IO

| 依赖 | 位置 | 必需性 |
|---|---|---|
| `romfopen()` / `fopen()` / `fread()` / `fclose()` | `src/rom.c:9-25`、`src/mem_bios.c:57-1192`、`src/video.c:920-1059` | **必需语义，实现替换**：ROM 与字模改为编进固件的 `const uint8_t[]` |
| `loadbios()` 的 4 次 `loadfont` | `src/mem_bios.c:62-65`：`mda.rom`、`wy700.rom`、`8x12.bin`、`im1024font.bin` | **只保留 `mda.rom`**（CGA 8×8 字模）；其余删 |
| `loadnvr()` / `savenvr()` / `nvrfopen()` | `src/nvr.c:34-63`、`:274-477` | 改为内存数组 + 可选 Flash 备份 |
| `config_load()` / `config_save()` | `src/config.c:139-233`、`:469-497` | 全部删；配置改编译期常量 |
| `paths.c` 的路径串 | `src/paths.c:8-26`（`pcem_path`、`roms_paths`、`nvr_path`、`logs_path`、`configs_path`、`screenshots_path`） | 全删 |
| `screenshot_*` | `src/wx-sdl2.c:265-284` | 删 |

### 7.3 内存分配

| 依赖 | 位置 | 处置 |
|---|---|---|
| `malloc/free`（`ram`、`rom`、`vram`、页表、`readlookup2/writelookup2`、`buffer32`、设备私有结构） | `src/mem.c:1421-1423`、`:1435-1448`、`src/mem_bios.c:70`、`src/vid_cga.c:462/471/488`、`src/video.c:1081/1105/1109`、`src/device.c:19-43`（`d->init()` 内） | 改为静态数组或 SDRAM 预分配；注意 `mem.c:1421-1423` 的 3 × 4 MB（32 位目标 12 MB）在 8 MB SDRAM 上放不下，需要换数据结构（另一份文档已指出） |
| `memset` | 各处 | 保留 |

### 7.4 线程 / 事件

| 依赖 | 位置 | 处置 |
|---|---|---|
| `thread_create/kill/wait_event/set_event/reset_event/destroy_event` | `src/video.c:1061-1182`（blit 线程）、`src/thread.h`、`src/thread-pthread.c` | **全删**；`video_blit_memtoscreen()` 改为直接调用渲染输出函数（串口/帧缓冲） |
| `SDL_*` | `src/wx-sdl2*.c` 全部 | 全删，由 STM32 HAL 替换 |
| `startblit()` / `endblit()` | `src/pc.c:521/540` 调用；实现在 `src/wx-sdl2.c:154-162`（`SDL_LockMutex`） | 空实现或删 |
| `get_ticks()` / `delay_ms()` / `timer_read()` | `src/wx-sdl2.c:144-152`、`:286-288`（`SDL_GetTicks`/`SDL_Delay`/`SDL_GetPerformanceCounter`） | 用 HAL_GetTick / DWT |

### 7.5 视频显示 / 窗口

| 依赖 | 位置 | 处置 |
|---|---|---|
| `video_blit_memtoscreen_func` | `src/video.c:731`，由 `src/wx-sdl2-video.c:238` 赋值 | 替换为「CGA 文本→串口」函数 |
| `create_bitmap()` / `destroy_bitmap()` / `hline()` | `src/video.c`（`buffer32`、`cga_poll` 的 `hline` 调用 `src/vid_cga.c:305-306`） | 可改为静态二维数组；纯文本方案可不分配 `buffer32` |
| `updatewindowsize()` / `set_window_title()` | `src/pc.c:588`、`src/vid_cga.c:399` | 删 |
| `cgapal_rebuild()` / `cgapal[]` | `src/video.c:1184-1334`、`src/vid_cga.c:322` | 保留 16 色常量表；RGB 值可直接映射 ANSI 颜色 |
| `Composite_Process` / `update_cga16_color` | `src/vid_cga.c:50/317`、`src/dosbox/vid_cga_comp.c` | 删（composite 显示模式不需要） |
| `display_resize` / SDL 显示层 | `src/wx-sdl2-display*.c`、`src/wx-sdl2-video*.c` | 全删 |

### 7.6 键盘 / 鼠标 / 摇杆平台层

| 依赖 | 位置 | 处置 |
|---|---|---|
| `rawinputkey[272]` | `src/wx-sdl2-keyboard.c:5` | 改为串口字符解析缓冲区 |
| `keyboard_poll_host()` | `src/wx-sdl2-keyboard.c:16-22`，被 `src/pc.c:535` 调用 | 改为「串口接收 → pcem_key[]」 |
| `keyboard_init()` / `keyboard_close()` | `src/wx-sdl2-keyboard.c:7-14` | 可删 |
| SDL 键盘事件 | `src/wx-sdl2-display.c:520-540`、`src/wx-sdl2-display-win.c:233-275` | 全删 |
| `mouse_poll_host` / `mouse_get_mickeys` / `pollmouse` | `src/pc.c:139-150`、`mouse.c` | 删 |
| `joystick_poll` / `plat-joystick` | `src/pc.c:539`、`joystick_*.c`、`plat-joystick.h` | 删 |
| `plat-midi` / `plat-mouse` | `src/pc.c:35-38` 的 include | 删 |
| `keyboard_send` / `keyboard_poll` 指针赋值 | `src/keyboard_at.c:791-792` | **保留**（核心链路） |
| `pcem_key[]` | `src/keyboard.c:421/429`、`src/keyboard_at.c:202/608` | **保留**（T3100e/XI8088 引用可删） |

### 7.7 配置读取

| 依赖 | 位置 | 处置 |
|---|---|---|
| `config_get_int` / `config_get_string` | `src/config.c:299-357`；调用点 `src/pc.c:682-862`（约 60 处）、`src/device.c:120-146`、`src/video.c`（CGA 配置 `src/vid_cga.c:462-469`） | 全部改为常量；`device_get_config_*` 可保留（返回固定值） |
| `config_load` / `config_save` / `config_new` | `src/config.c:139-233`、`:469-497` | 删 |
| `model_get_model_from_internal_name` / `video_get_video_from_internal_name` | `src/model.c:299-311`、`src/video.c:345-360` | 可保留（无 IO） |
| `CFG_GLOBAL` / `CFG_MACHINE` 枚举 | `src/config.h` | 删 |

### 7.8 时间函数

| 依赖 | 位置 | 处置 |
|---|---|---|
| `time()` / `localtime()` | `src/rtc.c:232-233`（`time_internal_sync()`） | 用固定时间或自维护计数器；`enable_sync=1` 时不会走到（`src/nvr.c:379-380` 只在有 `.nvr` 时才调） |
| `timer_read()` / `timer_freq` | `src/ibm.h:410-411`、`src/wx-sdl2.c:286-288` | 仅平台统计用，可删 |

### 7.9 声音

| 依赖 | 位置 | 处置 |
|---|---|---|
| `speaker_update()` | `src/pit.c:621`、`src/keyboard_at.c:461` | 空实现 |
| `speaker_init()` / `speakval` / `speakon` / `ppispeakon` / `speaker_gated` / `speaker_enable` / `was_speaker_enable` | `src/sound_speaker.c`（59 行）、`src/pc.c:421` | 只保留 `ppispeakon` 变量（0x61 bit5 读回用，`src/keyboard_at.c:730-731`） |
| `sound_reset()` / `sound_card_init()` / `sound_speed_changed()` / `sound_update_buf_length()` | `src/pc.c:313/407/429/490`、`src/device.c:87` | 空实现 |
| `GUS` / `GAMEBLASTER` / `SSI2001` / `voodoo_enabled` 条件设备 | `src/pc.c:430-437` | 删 |

### 7.10 汇总：必需 / 可删

| 类别 | 必需（语义照搬，实现替换） | 可删 |
|---|---|---|
| 日志 | `pclog`（→串口调试） | `fatal`（改死循环）、`dumpregs`、`dumppic` |
| ROM/字模 | 64 KB BIOS、2048 B CGA 字模 | 其余 `loadfont` 资源 |
| 时间基准 | `tsc`、`pc_timer_t`（修正空指针）、`setpitclock` 常数 | `SDL_*Timer`、`timer_read` |
| 设备 | PIC/PIT/DMA/RTC/8042/CGA/FDC 桩/OPTi495 | IDE、串口、LPT、Gameport、NMI 端口、ali1429 |
| 视频 | `cgamode/cgacol/crtc/vram` 语义、文本渲染 | `buffer32`、blit 线程、SDL 显示、composite、`changeframecount/fullchange` |
| 键盘 | `pcem_key`/`keyboard_process`/`keyboard_send_scancode`/`keyboard_at_*` | SDL 事件层、鼠标、摇杆 |
| 配置 | 常量 | `config.c`、`paths.c` |
| 内存 | 静态分配 | `malloc/free` 调用点 |

---

## 附录 A：关键函数 / 行号总表

| 功能 | 文件:行 |
|---|---|
| 机型表项 ami386dx | `src/model.c:217` |
| `model_init()` | `src/model.c:870-879` |
| `at_opti495_init()` | `src/model.c:656-660` |
| `at_init()` | `src/model.c:482-494` |
| `common_init()` | `src/model.c:327-336` |
| `opti495_init()` | `src/opti495.c:52-57` |
| `pic_init()` / `pic2_init()` | `src/pic.c:179-182` / `:280-283` |
| `picint()` / `picinterrupt()` | `src/pic.c:330-347` / `:400-446` |
| `pit_init()` | `src/pit.c:638-659` |
| `pit_write()` / `pit_read()` | `src/pit.c:346-467` / `:469-524` |
| `setpitclock()` | `src/pit.c:34-56` |
| `dma_init()` / `dma16_init()` | `src/dma.c:480-485` / `:487-491` |
| `nvr_init()` / `nvr_device` | `src/nvr.c:479-490` / `:499-510` |
| `loadnvr()` / `savenvr()` | `src/nvr.c:274-386` / `:387-477` |
| `rtc_tick()` / `time_update()` | `src/rtc.c:81-85` / `:88-125` |
| `keyboard_at_init()` | `src/keyboard_at.c:785-800` |
| `keyboard_at_poll()` | `src/keyboard_at.c:98-176` |
| `keyboard_at_adddata_keyboard()` | `src/keyboard_at.c:190-242` |
| `keyboard_at_reset()` | `src/keyboard_at.c:759-777` |
| `keyboard_process()` | `src/keyboard.c:411-465` |
| `keyboard_send_scancode()` | `src/keyboard.c:467-484` |
| `scancode_set2[]` | `src/keyboard.c:88-160` |
| `fdc_add()` / `fdc_init()` / `fdc_reset()` | `src/fdc.c:1373-1379` / `:1358-1371` / `:92-106` |
| `fdc_read()` / `fdc_write()` | `src/fdc.c:690-799` / `:329-688` |
| `fdd_set_type()` | `src/fdd.c:199-210` |
| `cga_standalone_init()` | `src/vid_cga.c:459-482` |
| `cga_out()` / `cga_in()` | `src/vid_cga.c:24-58` / `:60-74` |
| `cga_poll()` | `src/vid_cga.c:130-451` |
| `cga_recalctimings()` | `src/vid_cga.c:106-128` |
| `fontdat[]` | `src/video.c:910` |
| `loadfont()` | `src/video.c:920-1059` |
| `video_blit_memtoscreen()` | `src/video.c:1167-1182` |
| `video_init()` | `src/video.c:733-905` |
| `video_updatetiming()` | `src/video.c:560-724` |
| `runpc()` | `src/pc.c:513-591` |
| `pc_reset()` | `src/pc.c:210-228` |
| `resetpchard()` | `src/pc.c:400-494` |
| `onesec()` | `src/pc.c:201-208` |
| `fullspeed()` / `speedchanged()` | `src/pc.c:593-607` / `:609-615` |
| `exec386()` | `src/386.c:148-306` |
| `timer_*` | `src/timer.c:12-134`、`src/timer.h:18-142` |
| `io_sethandler()` / `inb()` / `outb()` | `src/io.c:41-76` / `:130-150` / `:154-164` |
| `mem_add_bios()` | `src/mem.c:1345-1369` |
| `mem_read_bios()` | `src/mem.c:1093-1106` |
| `loadbios()` | `src/mem_bios.c:57-1192`（AMI386DX 分支 `:328-333`） |
| `device_add()` / `device_close_all()` | `src/device.c:19-43` / `:45-58` |
| `resetx86()` / `softresetx86()` | `src/808x.c:600-646` / `:648-` |
| `cpu_get_speed()` / `cpu_set_turbo()` | `src/cpu.c:2190-2195` / `:2166-2183` |
| i386DX/16 表项 | `src/cpu_tables.c:168` |
| `hdd_controller_init()` | `src/hdd.c:170-186` |
| `mainthread()`（10 ms 节拍） | `src/wx-sdl2.c:181-224` |
| `keyboard_poll_host()` | `src/wx-sdl2-keyboard.c:16-22` |

## 附录 B：端口分配速查（本机型实际注册的端口）

| 端口范围 | 设备 | 注册位置 | 裸机必需 |
|---|---|---|---|
| 0x00–0x0F | 8237 主 | `src/dma.c:482` | 是 |
| 0x20–0x21 | 8259 主 | `src/pic.c:181` | 是 |
| 0x22 / 0x24 | OPTi 495 | `src/opti495.c:54-55` | 是 |
| 0x40–0x43 | 8254 | `src/pit.c:642` | 是 |
| 0x60–0x64 | 8042 | `src/keyboard_at.c:789` | 是 |
| 0x70–0x71 | MC146818 | `src/nvr.c:484` | 是 |
| 0x80–0x87 | DMA 页（主） | `src/dma.c:483` | 是 |
| 0x88–0x8F | DMA 页（从） | `src/dma.c:490` | 是 |
| 0xA0–0xA1 | 8259 从 | `src/pic.c:282` | 是 |
| 0xC0–0xDF | 8237 从 | `src/dma.c:489` | 是 |
| 0x200–0x207 | Gameport | `src/gameport.c:195` | 否 |
| 0x278–0x27A | LPT2 | `src/lpt.c:128` | 否 |
| 0x2F8–0x2FF | COM2 | `src/serial.c:280` | 否 |
| 0x378–0x37A | LPT1 | `src/lpt.c:127` | 否 |
| 0x3D0–0x3DF | CGA | `src/vid_cga.c:477` | 是 |
| 0x3F0–0x3F5、0x3F7 | FDC | `src/fdc.c:1375-1376` | 保留更稳 |
| 0x3F8–0x3FF | COM1 | `src/serial.c:254` | 否 |
| 0xB8000–0xBFFFF（内存） | CGA 显存 | `src/vid_cga.c:476` | 是 |
| 0xE0000–0xFFFFF、0xFFFE0000–0xFFFFFFFF（内存） | BIOS ROM | `src/mem.c:1345-1369` | 是（F 段必需） |
