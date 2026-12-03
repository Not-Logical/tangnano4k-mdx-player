#ifndef HRAM_H
#define HRAM_H

/* In-package 64 Mbit (8 MB) HyperRAM of the GW1NSR-4C, through the FPGA
 * controller fpga/rtl/hram_ctrl.v (4 bytes per bus access, ~1 us each).
 *
 * The address register is shared: while PCM rendering is enabled only the
 * PendSV handler may access the HyperRAM (call pcm_enable(0) first). */

#include <stdint.h>

#define HRAM_SIZE   (8u * 1024u * 1024u)

int  hram_init(void);           /* reset + write latency calibration; 0 = OK */
void hram_read(uint32_t addr, void *buf, uint32_t len);
void hram_write(uint32_t addr, const void *buf, uint32_t len);
uint32_t hram_test(uint32_t len);   /* pattern test of the first len bytes; returns errors */
void hram_bench(void);          /* logs read cycles/byte to the UART */

#endif
