/* PCem-M4: FMC SDRAM 初始化（IS42S16400J-7TLI，8MB）
 *
 * 核心板 SDRAM 接 FMC bank2：SDNE1 = PH6，SDCKE1 = PH7，基址 0xD0000000。
 * 器件参数：4 bank x 4096 行（A0-A11）x 256 列（A0-A7）x 16 位 = 8MB。
 * SDCLK = HCLK / 2 = 90 MHz（HCLK 180 MHz）。
 *
 * SDCLK 周期 11.1ns，器件 7ns/143MHz 上限：
 *   tRCD 20ns -> 2, tRP 20ns -> 2, tWR 15ns -> 2,
 *   tRAS 45ns -> 5, tRC 65ns -> 7, tXSR 70ns -> 7, tMRD 2
 * 刷新计数 64ms/4096 行 @90MHz - 20 = 1386
 */
#include "board.h"
#include "fmc_sdram.h"

#define SDCMR_MODE_CLOCK_ENABLE   (0x1u << 0)
#define SDCMR_MODE_PALL           (0x2u << 0)
#define SDCMR_MODE_AUTOREFRESH    (0x3u << 0)
#define SDCMR_MODE_LOAD_MODEREG   (0x4u << 0)
#define SDCMR_CTB2                (0x1u << 3)
#define SDCMR_MRD_SHIFT           9u

/* 模式寄存器：burst 长度 1、顺序、CAS=3、单次写 */
#define SDRAM_MODEREG  ((uint32_t)(0u << 0) | (0u << 3) | (3u << 4) | \
                        (0u << 7) | (1u << 9))   /* burst=1, CAS=3, single write */

#define REFRESH_COUNT  683u    /* 45MHz: (64ms/4096)*45MHz-20 */

static void gpio_af12(GPIO_TypeDef *port, uint32_t pin)
{
    uint32_t idx = pin * 2u;
    uint32_t afr_idx = (pin < 8u) ? 0u : 1u;
    uint32_t afr_shift = (pin < 8u) ? (pin * 4u) : ((pin - 8u) * 4u);

    port->MODER = (port->MODER & ~(3u << idx)) | (2u << idx);
    /* 中速 + 上拉：实测 OSPEEDR=3/无上拉时 FMC 不启动 SDRAM 时钟 */
    port->OSPEEDR = (port->OSPEEDR & ~(3u << idx)) | (2u << idx);
    port->PUPDR = (port->PUPDR & ~(3u << idx)) | (1u << idx);
    port->OTYPER &= ~(1u << pin);
    port->AFR[afr_idx] = (port->AFR[afr_idx] & ~(0xFu << afr_shift)) |
                         (12u << afr_shift);
}

static void sdram_gpio_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOCEN | RCC_AHB1ENR_GPIODEN |
                    RCC_AHB1ENR_GPIOEEN | RCC_AHB1ENR_GPIOFEN |
                    RCC_AHB1ENR_GPIOGEN | RCC_AHB1ENR_GPIOHEN;
    (void)RCC->AHB1ENR;

    /* PC0 = SDNWE */
    gpio_af12(GPIOC, 0);

    /* PD0/PD1 = D2/D3，PD8/PD9/PD10 = D13/D14/D15，PD14/PD15 = D0/D1 */
    gpio_af12(GPIOD, 0);
    gpio_af12(GPIOD, 1);
    gpio_af12(GPIOD, 8);
    gpio_af12(GPIOD, 9);
    gpio_af12(GPIOD, 10);
    gpio_af12(GPIOD, 14);
    gpio_af12(GPIOD, 15);

    /* PE0/PE1 = NBL0/NBL1，PE7..PE15 = D4..D12 */
    gpio_af12(GPIOE, 0);
    gpio_af12(GPIOE, 1);
    for (uint32_t p = 7; p <= 15; p++) {
        gpio_af12(GPIOE, p);
    }

    /* PF0..PF5 = A0..A5，PF11 = SDNRAS，PF12..PF15 = A6..A9 */
    for (uint32_t p = 0; p <= 5; p++) {
        gpio_af12(GPIOF, p);
    }
    gpio_af12(GPIOF, 11);
    for (uint32_t p = 12; p <= 15; p++) {
        gpio_af12(GPIOF, p);
    }

    /* PG0/PG1 = A10/A11，PG4/PG5 = BA0/BA1，PG8 = SDCLK，PG15 = SDNCAS */
    gpio_af12(GPIOG, 0);
    gpio_af12(GPIOG, 1);
    gpio_af12(GPIOG, 4);
    gpio_af12(GPIOG, 5);
    gpio_af12(GPIOG, 8);
    gpio_af12(GPIOG, 15);

    /* PH6 = SDNE1，PH7 = SDCKE1 */
    gpio_af12(GPIOH, 6);
    gpio_af12(GPIOH, 7);
}

static void sdram_delay(volatile uint32_t n)
{
    while (n--) {
        __asm volatile ("nop");
    }
}

static int sdram_wait_ready(uint32_t timeout)
{
    while (FMC_Bank5_6->SDSR & FMC_SDSR_BUSY) {
        if (--timeout == 0) {
            return -1;
        }
    }
    return 0;
}

int sdram_init(void)
{
    RCC->AHB3ENR |= RCC_AHB3ENR_FMCEN;
    (void)RCC->AHB3ENR;

    sdram_gpio_init();

    /* SDCR1：SDCLK 分频实际由 SDCR1 的 bit10-15 控制（SDCR2 中写入被忽略） */
    FMC_Bank5_6->SDCR[0] = FMC_SDCR2_SDCLK_1;   /* HCLK/3 = 60MHz */

    /* SDCR2（bank2）：8 位列（NC=0）、13 位行（NR=1）、16 位（MWID=1）、
       4 bank（NB=1）、CAS=3 */
    FMC_Bank5_6->SDCR[1] = (0u << FMC_SDCR2_NC_Pos) |
                           (1u << FMC_SDCR2_NR_Pos) |
                           (1u << FMC_SDCR2_MWID_Pos) |
                           (1u << FMC_SDCR2_NB_Pos) |
                           (3u << FMC_SDCR2_CAS_Pos) |
                           (2u << FMC_SDCR2_SDCLK_Pos);   /* HCLK/4 = 45MHz */

    /* SDTR（bank2）：TRCD=2, TRP=2, TWR=2, TRAS=5, TRC=7, TXSR=7, TMRD=2 */
    FMC_Bank5_6->SDTR[1] = (2u << FMC_SDTR2_TRCD_Pos) |
                           (2u << FMC_SDTR2_TRP_Pos) |
                           (2u << FMC_SDTR2_TWR_Pos) |
                           (5u << FMC_SDTR2_TRAS_Pos) |
                           (7u << FMC_SDTR2_TRC_Pos) |
                           (7u << FMC_SDTR2_TXSR_Pos) |
                           (2u << FMC_SDTR2_TMRD_Pos);

    /* 1. 使能 SDRAM 时钟 */
    FMC_Bank5_6->SDCMR = SDCMR_MODE_CLOCK_ENABLE | SDCMR_CTB2;
    if (sdram_wait_ready(0xFFFFu) != 0) {
        return -1;
    }
    sdram_delay(2000000);   /* 上电等待 >100us，这里约 40ms */

    /* 2. 预充电所有 bank */
    FMC_Bank5_6->SDCMR = SDCMR_MODE_PALL | SDCMR_CTB2;
    if (sdram_wait_ready(0xFFFFu) != 0) {
        return -2;
    }
    sdram_delay(100000);

    /* 3. 自动刷新 8 次（NRB=8） */
    FMC_Bank5_6->SDCMR = SDCMR_MODE_AUTOREFRESH | SDCMR_CTB2 | (8u << 5);
    if (sdram_wait_ready(0xFFFFu) != 0) {
        return -3;
    }
    sdram_delay(100000);

    /* 4. 加载模式寄存器 */
    FMC_Bank5_6->SDCMR = SDCMR_MODE_LOAD_MODEREG | SDCMR_CTB2 |
                         (SDRAM_MODEREG << SDCMR_MRD_SHIFT);
    if (sdram_wait_ready(0xFFFFu) != 0) {
        return -4;
    }
    sdram_delay(100000);

    /* 5. 设置刷新计数 */
    FMC_Bank5_6->SDRTR = (REFRESH_COUNT << 1);

    return 0;
}

int sdram_test(void)
{
    volatile uint32_t *base = (volatile uint32_t *)SDRAM_BASE_ADDR;
    const uint32_t words = 2u * 1024u * 1024u;   /* 全部 8MB */

    for (uint32_t i = 0; i < words; i++) {
        base[i] = i ^ 0xA5A5A5A5u;
    }
    for (uint32_t i = 0; i < words; i++) {
        if (base[i] != (i ^ 0xA5A5A5A5u)) {
            return (int)i;
        }
    }

    base[0] = 0x12345678u;
    base[words - 1u] = 0x9ABCDEF0u;
    if (base[0] != 0x12345678u) {
        return -1;
    }
    if (base[words - 1u] != 0x9ABCDEF0u) {
        return -2;
    }
    return 0;
}
