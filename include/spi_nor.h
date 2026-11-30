#ifndef PCEM4_SPI_NOR_H
#define PCEM4_SPI_NOR_H

#include <stdint.h>

#define NOR_PAGE_SIZE      256u
#define NOR_SECTOR_SIZE    4096u
#define NOR_SIZE_BYTES     (16u * 1024u * 1024u)

void spi_nor_init(void);
uint32_t spi_nor_read_id(void);
uint8_t spi_nor_read_status(void);
void spi_nor_write_enable(void);
void spi_nor_read(uint32_t addr, uint8_t *buf, uint32_t len);
void spi_nor_erase_sector(uint32_t addr);
void spi_nor_write(uint32_t addr, const uint8_t *data, uint32_t len);

#endif /* PCEM4_SPI_NOR_H */
