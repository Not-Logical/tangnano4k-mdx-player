#ifndef HRAM_H
#define HRAM_H

/* In-package 64 Mbit (8 MB) HyperRAM of the GW1NSR-4C, through the FPGA
 * controller fpga/rtl/hram_ctrl.v (4 bytes per bus access, ~1 us each).
 *
 * The address register is shared: while PCM rendering is enabled only the
 * PendSV handler may access the HyperRAM (call pcm_enable(0) first). */

#include <stdint.h>

#define HRAM_SIZE   (8u * 1024u * 1024u)

/* Memory map: the PDX is copied to address 0, the playing MDX file to the
 * top 128 KB (MDX files are at most ~64 KB: 16-bit offsets). */
#define MDX_HRAM_MAX    (128u * 1024u)
#define MDX_HRAM_BASE   (HRAM_SIZE - MDX_HRAM_MAX)
/* 16-pixel Shift_JIS font (FONT16.FNT, 286864 bytes) just below the MDX */
#define FONT_HRAM_MAX   (512u * 1024u)
#define FONT_HRAM_BASE  (MDX_HRAM_BASE - FONT_HRAM_MAX)
/* item list of the folder on the selection screen (main.c), below the font */
#define DIR_HRAM_MAX    (64u * 1024u)
#define DIR_HRAM_BASE   (FONT_HRAM_BASE - DIR_HRAM_MAX)
/* the PDX may use everything below DIR_HRAM_BASE */

int  hram_init(void);           /* reset + write latency calibration; 0 = OK */
void hram_read(uint32_t addr, void *buf, uint32_t len);
void hram_write(uint32_t addr, const void *buf, uint32_t len);
uint32_t hram_test(uint32_t len);   /* pattern test of the first len bytes; returns errors */

#endif
