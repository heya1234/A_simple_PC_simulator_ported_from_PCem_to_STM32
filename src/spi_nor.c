/* PCem-M4: W25Q128 SPI NOR 驱动（SPI5）
 *
 * 核心板 W25Q128FVSG 接 SPI5：
 *   PF6 = CS#(NCS)，PF7 = SCK，PF8 = MISO(DO)，PF9 = MOSI(DIO)，AF5，11.25MHz
 * 提供读 ID / 读状态 / 随机读 / 4KB 扇区擦除 / 页编程。
 */
#include "board.h"
#include "spi_nor.h"

#define NOR_CMD_READ_STATUS   0x05u
#define NOR_CMD_READ_DATA     0x03u
#define NOR_CMD_READ_ID       0x9Fu
#define NOR_CMD_WRITE_ENABLE  0x06u
#define NOR_CMD_SECTOR_ERASE  0x20u
#define NOR_CMD_PAGE_PROGRAM  0x02u
#define NOR_SR_BUSY           0x01u

static void nor_cs_delay(void)
{
    /* W25Q128 tSHSL >= 30ns；180MHz 下 20 次空循环给足余量 */
    for (volatile int i = 0; i < 20; i++) {
        __asm volatile ("nop");
    }
}

static void nor_cs(int active)
{
    if (active) {
        GPIOF->BSRR = (1u << (6 + 16));     /* PF6 拉低 */
    } else {
        GPIOF->BSRR = (1u << 6);            /* PF6 拉高 */
        nor_cs_delay();                     /* 保证 tSHSL，否则 WREN 不锁存 */
    }
}

void spi_nor_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOFEN;
    RCC->APB2ENR |= RCC_APB2ENR_SPI5EN;
    (void)RCC->APB2ENR;

    /* PF6 = GPIO 输出（CS），PF7/PF8/PF9 = AF5（SPI5） */
    GPIOF->MODER &= ~((3u << 12) | (3u << 14) | (3u << 16) | (3u << 18));
    GPIOF->MODER |=  ((1u << 12) | (2u << 14) | (2u << 16) | (2u << 18));
    GPIOF->OSPEEDR |= ((2u << 12) | (2u << 14) | (2u << 16) | (2u << 18));
    GPIOF->PUPDR &= ~((3u << 12) | (3u << 14) | (3u << 16) | (3u << 18));
    GPIOF->PUPDR |= (1u << 12);             /* CS 上拉，防止误选中 */
    GPIOF->OTYPER &= ~((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9));

    /* PF7 在 AFR[0]；PF8/PF9 在 AFR[1]（注意别动 PF5，它属于 FMC_A5） */
    GPIOF->AFR[0] = (GPIOF->AFR[0] & ~(0xFu << 28)) | (5u << 28);
    GPIOF->AFR[1] = (GPIOF->AFR[1] & ~((0xFu << 0) | (0xFu << 4))) |
                    ((5u << 0) | (5u << 4));

    nor_cs(0);

    /* SPI5：主模式、软件 NSS、模式 0、PCLK2/8 = 11.25MHz */
    SPI5->CR1 = 0;
    SPI5->CR2 = 0;
    SPI5->CR1 = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI |
                SPI_CR1_BR_0 | SPI_CR1_BR_1;
    SPI5->CR1 |= SPI_CR1_SPE;
}

static uint8_t spi5_xfer(uint8_t d)
{
    while (!(SPI5->SR & SPI_SR_TXE)) {
    }
    *(volatile uint8_t *)&SPI5->DR = d;
    while (!(SPI5->SR & SPI_SR_RXNE)) {
    }
    return *(volatile uint8_t *)&SPI5->DR;
}

uint32_t spi_nor_read_id(void)
{
    uint32_t id = 0;

    nor_cs(1);
    spi5_xfer(NOR_CMD_READ_ID);
    id |= (uint32_t)spi5_xfer(0xFF) << 16;
    id |= (uint32_t)spi5_xfer(0xFF) << 8;
    id |= (uint32_t)spi5_xfer(0xFF);
    nor_cs(0);
    return id;
}

uint8_t spi_nor_read_status(void)
{
    uint8_t v;

    nor_cs(1);
    spi5_xfer(NOR_CMD_READ_STATUS);
    v = spi5_xfer(0xFF);
    nor_cs(0);
    return v;
}

void spi_nor_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    nor_cs(1);
    spi5_xfer(NOR_CMD_READ_DATA);
    spi5_xfer((uint8_t)(addr >> 16));
    spi5_xfer((uint8_t)(addr >> 8));
    spi5_xfer((uint8_t)addr);
    for (uint32_t i = 0; i < len; i++) {
        buf[i] = spi5_xfer(0xFF);
    }
    nor_cs(0);
}

void spi_nor_write_enable(void)
{
    nor_cs(1);
    spi5_xfer(NOR_CMD_WRITE_ENABLE);
    nor_cs(0);
    nor_cs_delay();
}

static void nor_wait_ready(void)
{
    uint32_t stable = 0;
    uint32_t guard = 500000u;

    /* W25Q128 擦除最长 400ms、页编程最长 3ms。
     * 状态读可能因 SPI 时序出现假空闲，因此要求连续多次读到非 BUSY。 */
    while (guard--) {
        if (spi_nor_read_status() & NOR_SR_BUSY) {
            stable = 0;
        } else if (++stable >= 4u) {
            return;
        }
        for (volatile int i = 0; i < 200; i++) {
            __asm volatile ("nop");
        }
    }
}

void spi_nor_erase_sector(uint32_t addr)
{
    spi_nor_write_enable();
    nor_cs(1);
    spi5_xfer(NOR_CMD_SECTOR_ERASE);
    spi5_xfer((uint8_t)(addr >> 16));
    spi5_xfer((uint8_t)(addr >> 8));
    spi5_xfer((uint8_t)addr);
    nor_cs(0);
    nor_wait_ready();
}

void spi_nor_write(uint32_t addr, const uint8_t *data, uint32_t len)
{
    while (len) {
        uint32_t page_off = addr & (NOR_PAGE_SIZE - 1u);
        uint32_t chunk = NOR_PAGE_SIZE - page_off;
        if (chunk > len) {
            chunk = len;
        }
        spi_nor_write_enable();
        nor_cs(1);
        spi5_xfer(NOR_CMD_PAGE_PROGRAM);
        spi5_xfer((uint8_t)(addr >> 16));
        spi5_xfer((uint8_t)(addr >> 8));
        spi5_xfer((uint8_t)addr);
        for (uint32_t i = 0; i < chunk; i++) {
            spi5_xfer(data[i]);
        }
        nor_cs(0);
        nor_wait_ready();
        addr += chunk;
        data += chunk;
        len -= chunk;
    }
}
