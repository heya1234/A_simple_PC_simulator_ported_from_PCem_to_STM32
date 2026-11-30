#ifndef PCEM4_PORT_H
#define PCEM4_PORT_H

#include <stdint.h>

/* PCem-M4 适配层公共定义
 *
 * SDRAM（0xD0000000..0xD0800000，8MB）分区：
 *   0xD0000000  512KB   opcode/查询表（链接脚本 .sdram_data/.sdram_bss）
 *   0xD0100000  1MB     模拟 RAM（PCem ram[]）
 *   0xD0200000  64KB    page_t 数组 / 小对象
 *   0xD0300000  64KB    CGA 显存（16KB 使用）
 *   0xD0400000  1.5MB   帧缓冲（800x480x4）
 *   0xD0600000  1.9MB   堆（malloc / 设备结构）
 * 注意：SDRAM 只有 8MB（0xD07FFFFF 为上限），绝不能用到 0xD0800000 以上，
 *       否则 FMC 访问会返回总线错误（HardFault）。
 */
#define PCEM4_RAM_ADDR      0xD0100000u
#define PCEM4_PAGES_ADDR    0xD0200000u
#define PCEM4_CGA_VRAM_ADDR 0xD0300000u
#define PCEM4_FB_ADDR       0xD0400000u
#define PCEM4_HEAP_ADDR     0xD0580000u
#define PCEM4_HEAP_END      0xD0600000u
#define PCEM4_IMG_ADDR      0xD0600000u
#define PCEM4_IMG_MAX       (1474560u)

/* BIOS ROM（放在 Flash，链接脚本 .rom_image 段） */
extern const uint8_t *pcem4_rom_image;
extern const uint32_t pcem4_rom_size;

/* 平台 */
void pcem4_platform_init(void);
void pcem4_loadbios(const uint8_t *image, uint32_t size);
void pcem4_heap_init(void);

/* 主循环 */
void pcem4_init(void);
void pcem4_run_slice(int cycle_count);
void pcem4_time_tick(void);

/* 软盘镜像（SDRAM 常驻 + SPI Flash 固化） */
extern uint32_t pcem4_image_len;
void memdisk_attach(uint8_t *img, uint32_t len);
int memdisk_attached(void);

/* SPI Flash 镜像存储 */
void imgstore_init(void);
int imgstore_load(uint8_t *dst);
int imgstore_save(const uint8_t *src, uint32_t len);
uint32_t imgstore_crc32(const uint8_t *p, uint32_t len);

/* 串口显示（CGA 文本） */
void pcem4_display_init(void);
void pcem4_display_frame(void);

/* 键盘输入 */
void pcem4_keyboard_tick(void);

#endif /* PCEM4_PORT_H */
