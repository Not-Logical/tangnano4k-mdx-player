#ifndef SRAM_H
#define SRAM_H

#include <stdint.h>

/* 4 x 23A512 (64 KB each) on a shared bit-banged SPI bus, seen as one
 * linear 256 KB space: address bits [17:16] select the chip. */
#define SRAM_CHIPS      4u
#define SRAM_CHIP_SIZE  0x10000u
#define SRAM_SIZE       (SRAM_CHIPS * SRAM_CHIP_SIZE)

void sram_init(void);
void sram_read(uint32_t addr, void *buf, uint32_t len);
void sram_write(uint32_t addr, const void *buf, uint32_t len);
void sram_fill(uint32_t addr, uint8_t val, uint32_t len);

/* Returns a bit mask of chips that passed (bit n = chip n). Destroys contents. */
uint32_t sram_selftest(void);

#endif
