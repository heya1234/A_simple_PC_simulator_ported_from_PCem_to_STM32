/* PCem-M4: 模拟器初始化与时间片入口
 *
 * 初始化顺序照 PCem V17 的 initpc/resetpchard（去掉宿主/文件/声音部分）：
 *   device_init → mem_init → timer_reset → io_init → cpu_set → mem_alloc
 *   → model_init(at_opti495_init) → video_init(CGA) → loadnvr → pc_reset
 *   → keyboard_at_reset → cycles=0
 */
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "model.h"
#include "device.h"
#include "mem.h"
#include "io.h"
#include "timer.h"
#include "pic.h"
#include "pit.h"
#include "dma.h"
#include "nmi.h"
#include "nvr.h"
#include "keyboard.h"
#include "keyboard_at.h"
#include "video.h"
#include "x86.h"
#include "fdc.h"
#include "fdd.h"
#include "disc.h"
#include "serial.h"

#include "uart.h"
#include "board.h"
#include "pcem_port.h"
#include "cga_console.h"

extern void pcem4_video_load_font(void);

static uint8_t s_cga_text[4000];
static uint32_t s_display_ms;
static uint32_t s_display_counter;

void pcem4_pc_reset(void)
{
    resetx86();
    dma_reset();
    pic_reset();
    fdc_reset();
    serial_reset();

    if (AT) {
        setpitclock(models[model].cpu[cpu_manufacturer].cpus[cpu].rspeed);
    }
}

void pcem4_init(void)
{
    /* 机型/CPU/显卡：来自 PC.cfg（ami386dx + i386DX/16 + CGA + 1024KB） */
    mem_size = 1024;
    cpu_manufacturer = 0;
    cpu = 0;
    fpu_type = FPU_NONE;
    cpu_use_dynarec = 0;
    cpuspeed = 0;
    gfxcard = GFX_CGA;
    is386 = 1;
    hasfpu = 0;
    enable_sync = 1;
    pcem4_loadbios(pcem4_rom_image, 65536);

    device_init();
    mem_init();
    timer_reset();
    io_init();
    fdc_init();
    disc_init();
    cpu_set();
    mem_alloc();
    model_init();
    initvideo();
    video_init();
    loadnvr();
    if (pcem4_image_len > 0) {
        memdisk_attach((uint8_t *)PCEM4_IMG_ADDR, pcem4_image_len);
    }
    pcem4_pc_reset();
    keyboard_at_reset();
    cycles = 0;

    if (memdisk_attached()) {
        uart_printf("PCem-M4: floppy image %u bytes attached (A:)\n",
                    (unsigned)pcem4_image_len);
    }
    uart_printf("PCem-M4: model=%s cpu=%s mem=%uK\n",
                model_getname(),
                models[model].cpu[cpu_manufacturer].cpus[cpu].name,
                (unsigned)mem_size);
    cga_console_init();
}

/* 从模拟内存的 CGA 文本显存（B8000）取 80x25 字符+属性，增量刷到串口。
 * 串口 115200 下整屏约 2000 字符 ≈ 180ms，因此限制刷新频率。 */
void pcem4_display_frame(void)
{
    int i;
    int changed = 0;

    s_display_counter++;
    if ((s_display_counter & 0x0F) != 0) {
        return;
    }
    for (i = 0; i < 4000; i++) {
        uint8_t b = mem_readb_phys(0xB8000u + (uint32_t)i);
        if (b != s_cga_text[i]) {
            s_cga_text[i] = b;
            changed = 1;
        }
    }
    if (changed) {
        cga_console_update(s_cga_text, 24, 0, 0);
    }
}

void pcem4_run_slice(int cycle_count)
{
    exec386(cycle_count);
    pcem4_display_frame();
    pcem4_keyboard_tick();
}
