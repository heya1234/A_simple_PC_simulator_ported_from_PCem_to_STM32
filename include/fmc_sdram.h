#ifndef PCEM4_FMC_SDRAM_H
#define PCEM4_FMC_SDRAM_H

#include <stdint.h>

#define SDRAM_BASE_ADDR     0xD0000000u     /* FMC SDRAM bank 2 (SDNE1/SDCKE1) */
#define SDRAM_SIZE_BYTES    (8u * 1024u * 1024u)

int sdram_init(void);
int sdram_test(void);

#endif /* PCEM4_FMC_SDRAM_H */
