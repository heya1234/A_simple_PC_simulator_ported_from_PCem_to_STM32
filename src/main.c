/* PCem-M4: STM32F429 启动入口
 *
 * 顺序：时钟/FPU → LED/串口 → SDRAM 自检与段初始化 → （可选）软盘镜像上传
 * → PCem 初始化 → 主循环按 10ms 时间片驱动 exec386。
 *
 * 软盘镜像上传协议（115200 8N1）：
 *   主机：'I' + 4 字节长度(LE) + 数据 + 4 字节 CRC32(LE)
 *   板端：复位后 15 秒内接受；成功回 "IMAGE  : OK"，数据常驻 SDRAM 0xD0600000
 *   发送脚本：tools/send_image.py
 */
#include "board.h"
#include "uart.h"
#include "fmc_sdram.h"
#include "cga_console.h"

#include "pcem_port.h"

#include <stdint.h>

extern const uint8_t _rom_image_start[];
extern const uint8_t _rom_image_end[];

/* SDRAM 段（见 ld/stm32f429.ld） */
extern uint32_t _ssdram_data[];
extern uint32_t _esdram_data[];
extern const uint32_t _sidata_sdram[];
extern uint32_t _ssdram_bss[];
extern uint32_t _esdram_bss[];

/* 上传的软盘镜像长度（0 = 无盘启动） */
uint32_t pcem4_image_len = 0;

static void led_init(void)
{
    RCC->AHB1ENR |= D4_GPIOEN;
    (void)RCC->AHB1ENR;
    D4_GPIO->MODER = (D4_GPIO->MODER & ~(3u << (D4_PIN * 2u))) |
                     (1u << (D4_PIN * 2u));
    D4_GPIO->BSRR = (1u << (D4_PIN + 16u));   /* 灭 */
}

void led_on(int on)
{
    if (on) {
        D4_GPIO->BSRR = (1u << (D4_PIN + 16u));   /* PD12 低电平点亮 */
    } else {
        D4_GPIO->BSRR = (1u << D4_PIN);
    }
}

static void dwt_init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void sdram_sections_init(void)
{
    uint32_t *src = (uint32_t *)_sidata_sdram;
    uint32_t *dst = _ssdram_data;

    while (dst < _esdram_data) {
        *dst++ = *src++;
    }
    for (dst = _ssdram_bss; dst < _esdram_bss; ) {
        *dst++ = 0;
    }

    /* 清 PCem 堆与帧缓冲（sdram_test 在整片 SDRAM 上写过测试模式） */
    {
        volatile uint32_t *p = (volatile uint32_t *)0xD0580000u;
        while (p < (volatile uint32_t *)0xD0600000u) {
            *p++ = 0;
        }
        p = (volatile uint32_t *)0xD0400000u;
        while (p < (volatile uint32_t *)0xD0580000u) {
            *p++ = 0;
        }
    }
}

static uint32_t crc32_buf(const uint8_t *p, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFu;

    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
        }
    }
    return ~crc;
}

static int getc_timeout(uint32_t ms)
{
    uint32_t t0 = DWT->CYCCNT;
    uint32_t limit = ms * 180000u;

    for (;;) {
        int c = uart_getc_nonblock();
        if (c >= 0) {
            return c;
        }
        if ((uint32_t)(DWT->CYCCNT - t0) > limit) {
            return -1;
        }
    }
}

static int image_upload(void)
{
    uint32_t t0 = DWT->CYCCNT;
    uint8_t *dst = (uint8_t *)PCEM4_IMG_ADDR;

    uart_puts("IMAGE  : send floppy image with tools/send_image.py within 15s\n");
    uart_puts("IMAGE  : (skip to boot from SPI flash image)\n");
    while ((uint32_t)(DWT->CYCCNT - t0) < 15u * 180000000u) {
        int c = uart_getc_nonblock();
        uint32_t len, i, crc_rx;
        uint8_t hdr[4];

        if (c != 'I' && c != 'i') {
            continue;
        }
        uart_puts("IMAGE  : receiving...\n");
        for (i = 0; i < 4; i++) {
            int b = getc_timeout(3000);
            if (b < 0) goto fail;
            hdr[i] = (uint8_t)b;
        }
        len = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
              ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
        if (len < 512 || len > PCEM4_IMG_MAX) goto fail;
        for (i = 0; i < len; i++) {
            int b = getc_timeout(3000);
            if (b < 0) goto fail;
            dst[i] = (uint8_t)b;
        }
        for (i = 0; i < 4; i++) {
            int b = getc_timeout(3000);
            if (b < 0) goto fail;
            hdr[i] = (uint8_t)b;
        }
        crc_rx = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
                 ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
        if (crc_rx != crc32_buf(dst, len)) goto fail;
        pcem4_image_len = len;
        uart_printf("IMAGE  : OK (%u bytes, crc %08x)\n", (unsigned)len, (unsigned)crc_rx);
        uart_puts("IMAGE  : saving to SPI flash...\n");
        if (imgstore_save(dst, len)) {
            uart_puts("IMAGE  : SPI flash updated\n");
        } else {
            uart_puts("IMAGE  : SPI flash write failed (using SDRAM copy)\n");
        }
        return 1;
fail:
        uart_puts("IMAGE  : ERR\n");
        return 0;
    }
    uart_puts("IMAGE  : none (diskless boot)\n");
    return 0;
}

int main(void)
{
    int r;
    int t;

    led_init();
    dwt_init();
    uart_init(CONSOLE_BAUD);

    uart_puts("\n\n=== PCem-M4 ===\n");
    uart_printf("SYSCLK : %u Hz\n", (unsigned)SystemCoreClock);
    uart_printf("BIOS   : %u bytes @ %p\n",
                (unsigned)(_rom_image_end - _rom_image_start),
                (const void *)_rom_image_start);

    r = sdram_init();
    uart_printf("SDRAM  : init=%d", r);
    if (r == 0) {
        t = sdram_test();
        uart_printf(" test=%d", t);
        sdram_sections_init();
    }
    uart_puts("\n");

    if (r == 0) {
        imgstore_init();
        {
            int n = imgstore_load((uint8_t *)PCEM4_IMG_ADDR);
            if (n > 0) {
                pcem4_image_len = (uint32_t)n;
                uart_printf("SPI image: loaded %d bytes into SDRAM\n", n);
            } else {
                uart_puts("SPI image: none\n");
            }
        }
        if (pcem4_image_len == 0) {
            /* 首次使用：等串口上传镜像，成功后写入 SPI Flash 固化 */
            image_upload();
        } else {
            uart_puts("IMAGE  : using SPI flash image (no upload wait)\n");
        }
    }

    uart_puts("PCem   : initialising (ami386dx / i386DX-16 / CGA / 1024KB)\n");
    pcem4_init();
    uart_puts("PCem   : running\n");

    for (;;) {
        /* 16MHz / 100 = 160000 周期 ≈ 10ms 模拟时间 */
        pcem4_run_slice(160000);
        led_on(1);
        led_on(0);
    }
}
