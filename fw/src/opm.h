#ifndef OPM_H
#define OPM_H

#include <stdint.h>

/* Thin layer over the FPGA write FIFO. Writes to 0x20-0xFF are skipped when
 * the value is unchanged (a shadow copy is kept); 0x00-0x1F always go out
 * because KON, timers, LFO PMD/AMD etc. are command-like registers. */
int  opm_init(void);                /* returns 0 if the FPGA bridge answers */
void opm_reset(void);               /* hardware reset of the YM2151 + shadow clear */
void opm_write(uint8_t reg, uint8_t val);
void opm_write_force(uint8_t reg, uint8_t val);
uint8_t opm_shadow(uint8_t reg);
void opm_flush(void);               /* wait until every queued write reached the chip */

#endif
