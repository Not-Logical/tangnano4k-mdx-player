#ifndef SEQ_H
#define SEQ_H

#include <stdint.h>

/* Sequencer clock: the MDX Timer-B ticks run in the PendSV handler (same
 * priority as the PCM renderer), paced by the OPM sample counter. SysTick
 * pends PendSV as soon as a tick is due, so SD card access and OLED updates
 * in the main loop no longer delay the music.
 *
 * While the sequencer runs, the PendSV handler owns mdx_tick() and the OPM
 * write path: call seq_stop() before the main loop calls mdx_open/close or
 * opm_*(). mdx_close() does that itself. */

void seq_start(uint32_t first_tick);    /* OPM sample count of the first tick */
void seq_stop(void);                    /* no tick runs after this returns */
void seq_resume(uint32_t delay);        /* restart, ticks shifted by delay samples */

void seq_isr(void);                     /* SysTick: pends PendSV when a tick is due */
void seq_poll(void);                    /* PendSV: runs the due ticks */

#endif
