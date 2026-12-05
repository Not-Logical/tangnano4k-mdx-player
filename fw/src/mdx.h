#ifndef MDX_H
#define MDX_H

#include <stdint.h>

/* MDX (MXDRV) sequencer for the YM2151.
 *
 * The EMPU has only 8 KB of SRAM: mdx_open() copies the MDX file to the
 * HyperRAM and every track reads its data through its own small window
 * buffer (re-filled from the HyperRAM when the track moves out of it).
 * Voices are read when an @ command selects them. mdx_tick() runs in the
 * PendSV handler (see seq.h) and never touches the SD card.
 *
 * Behaviour follows MXDRV as documented/implemented by mdxtools
 * (ext/mdxtools/mdx_driver.c). ADPCM tracks (P..W, up to 8 with PCM8) play
 * samples of the PDX loaded by pdx_load() through the software mixer (pcm.c):
 * note = sample number, F = frequency, p = pan, v/@v = volume. */

#define MDX_MAX_TRACKS  16

enum mdx_err {
    MDX_OK = 0,
    MDX_ERR_OPEN,       /* f_open failed */
    MDX_ERR_IO,         /* read error on the card */
    MDX_ERR_FORMAT,     /* header broken (no title terminator / PDX name) */
    MDX_ERR_LZX,        /* LZX-compressed MDX: not supported */
    MDX_ERR_SIZE,       /* larger than MDX_HRAM_MAX */
};

int  mdx_open(const char *path);        /* parse header, reset OPM state; returns enum mdx_err */
void mdx_close(void);                   /* silence the OPM and close the file */

void mdx_tick(void);                    /* advance one Timer-B tick */
uint32_t mdx_tick_samples(void);        /* length of one tick in OPM samples (62.5 kHz) */

int  mdx_ended(void);                   /* all tracks finished or fade-out completed */
int  mdx_io_error(void);                /* the card stopped answering during playback */
int  mdx_faded(void);                   /* a fade-out was started (looping song) */
void mdx_fadeout(int rate);             /* start a fade-out (ignored if already fading) */
void mdx_set_max_loops(int loops);      /* fade out after this many loops (default 2, 0 = forever) */

/* Information about the loaded file */
const char *mdx_title_ascii(void);      /* printable ASCII part of the Shift_JIS title */
const char *mdx_pdx_name(void);         /* "" when the song uses no PDX */
int  mdx_num_tracks(void);
int  mdx_tempo(void);                   /* current OPM Timer-B value */
int  mdx_loop_count(void);              /* loops completed by the slowest looping track */
uint32_t mdx_unknown_cmds(void);        /* number of unknown commands skipped */

/* Raw title (Shift_JIS) streamed to a callback, e.g. the UART. */
void mdx_title_raw(void (*put)(char c));
/* level meter: peak 1..8 of the last key-on per voice (FM 0-7, PCM 8-15),
 * bit masks of held keys and of key-ons since the previous call */
void     mdx_meter(uint8_t *peak, uint32_t *keys, uint32_t *hits);
uint32_t mdx_title_len(void);           /* bytes of the Shift_JIS title, 0 if no song */
int      mdx_title_byte(uint32_t k);    /* title byte k */

#endif
