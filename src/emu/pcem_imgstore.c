/* PCem-M4: 软盘镜像的 SPI Flash 存储层
 *
 * W25Q128 16MB 布局：
 *   0x000000  4KB 扇区：镜像头（magic/version/length/crc32）
 *   0x001000  起：镜像数据（最大 1,474,560 B，占 361 个 4KB 扇区）
 *
 * 上电时 imgstore_load() 把镜像读回 SDRAM 并校验 CRC；串口上传成功后
 * imgstore_save() 擦除并写入 SPI Flash，之后复位也能直接挂 A: 启动。
 */
#include <string.h>

#include "spi_nor.h"
#include "pcem_port.h"
#include "uart.h"

#define IMG_MAGIC      0x4D495043u   /* "CPIM" */
#define IMG_VERSION    1u
#define IMG_HDR_ADDR   0x000000u
#define IMG_DATA_ADDR  0x001000u
#define IMG_HDR_SIZE   16u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t length;
    uint32_t crc;
} img_hdr_t;

static uint32_t img_crc32(const uint8_t *p, uint32_t len)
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

uint32_t imgstore_crc32(const uint8_t *p, uint32_t len)
{
    return img_crc32(p, len);
}

void imgstore_init(void)
{
    uint32_t id;

    spi_nor_init();
    id = spi_nor_read_id();
    uart_printf("SPI NOR: JEDEC id %06x", (unsigned)id);
    if (id == 0xEF4018u) {
        uart_puts(" (W25Q128 16MB)");
    }
    uart_puts("\n");
}

/* 返回镜像长度（0 = SPI Flash 中没有有效镜像） */
int imgstore_load(uint8_t *dst)
{
    img_hdr_t h;

    spi_nor_read(IMG_HDR_ADDR, (uint8_t *)&h, IMG_HDR_SIZE);
    if (h.magic != IMG_MAGIC || h.version != IMG_VERSION) {
        return 0;
    }
    if (h.length < 512u || h.length > PCEM4_IMG_MAX) {
        return 0;
    }
    spi_nor_read(IMG_DATA_ADDR, dst, h.length);
    if (img_crc32(dst, h.length) != h.crc) {
        uart_puts("SPI image: CRC mismatch, ignored\n");
        return 0;
    }
    return (int)h.length;
}

/* 把 SDRAM 中的镜像写入 SPI Flash（含头部与回读校验）。返回 1 成功。 */
int imgstore_save(const uint8_t *src, uint32_t len)
{
    img_hdr_t h;
    uint32_t nsec, i;
    static uint8_t chunk[256];
    uint32_t off;
    uint32_t crc_check = 0xFFFFFFFFu;

    if (len < 512u || len > PCEM4_IMG_MAX) {
        return 0;
    }
    nsec = (len + NOR_SECTOR_SIZE - 1u) / NOR_SECTOR_SIZE;

    uart_printf("SPI write: erase %u sectors...\n", (unsigned)(nsec + 1u));
    spi_nor_erase_sector(IMG_HDR_ADDR);
    for (i = 0; i < nsec; i++) {
        spi_nor_erase_sector(IMG_DATA_ADDR + i * NOR_SECTOR_SIZE);
        if ((i & 0x1Fu) == 0) {
            uart_putc('.');
        }
    }
    uart_puts("\n");

    uart_puts("SPI write: programming...\n");
    spi_nor_write(IMG_DATA_ADDR, src, len);

    h.magic = IMG_MAGIC;
    h.version = IMG_VERSION;
    h.length = len;
    h.crc = img_crc32(src, len);
    spi_nor_write(IMG_HDR_ADDR, (const uint8_t *)&h, IMG_HDR_SIZE);

    /* 回读校验（分块读，累积 CRC） */
    uart_puts("SPI write: verify...\n");
    off = 0;
    while (off < len) {
        uint32_t n = len - off;
        uint32_t j;
        if (n > sizeof(chunk)) {
            n = sizeof(chunk);
        }
        spi_nor_read(IMG_DATA_ADDR + off, chunk, n);
        for (j = 0; j < n; j++) {
            crc_check ^= chunk[j];
            for (int b = 0; b < 8; b++) {
                crc_check = (crc_check >> 1) ^
                            (0xEDB88320u & (uint32_t)(-(int32_t)(crc_check & 1u)));
            }
        }
        off += n;
    }
    if (~crc_check != h.crc) {
        uart_puts("SPI write: verify FAILED\n");
        return 0;
    }
    uart_printf("SPI write: OK (%u bytes, crc %08x)\n",
                (unsigned)len, (unsigned)h.crc);
    return 1;
}
