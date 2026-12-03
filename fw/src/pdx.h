#ifndef PDX_H
#define PDX_H

/* PDX (ADPCM sample bank) loader.
 *
 * The whole file is copied from the SD card to the HyperRAM at address 0,
 * unchanged. The header (96 entries of big-endian offset + length) is read
 * back from the HyperRAM on every key-on, so it needs no RAM here. */

#include <stdint.h>

#define PDX_SAMPLES     96

enum pdx_err {
    PDX_OK = 0,
    PDX_ERR_OPEN = -1,      /* file not found */
    PDX_ERR_IO = -2,        /* read error */
    PDX_ERR_SIZE = -3,      /* empty, too small for a header, or larger than the HyperRAM */
};

/* Loads name (".PDX" is added if it has no extension) unless it is already
 * loaded. Stops PCM rendering while copying. Returns enum pdx_err. */
int pdx_load(const char *name, const char *song_path);   /* PDX is searched in the song's folder */

int      pdx_loaded(void);          /* 1 if a PDX is in the HyperRAM */
uint32_t pdx_size(void);

/* Sample n (0..95): HyperRAM address and length in bytes. 0 = no sample. */
int pdx_sample(int n, uint32_t *addr, uint32_t *len);

#endif
