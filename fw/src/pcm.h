#ifndef PCM_H
#define PCM_H

/* 8-channel PCM8-style software mixer: ADPCM (MSM6258), 16-bit and 8-bit PCM.
 *
 * Samples are rendered at 15.625 kHz into a RAM ring buffer by the PendSV
 * handler (lowest priority, so it pre-empts long SD / OLED operations in the
 * main loop) and moved to the FPGA PCM FIFO by the SysTick handler, which runs
 * at exactly the same rate. ADPCM data is read from the in-package HyperRAM.
 *
 * While rendering is enabled the PendSV handler owns the HyperRAM: call
 * pcm_enable(0) before the main loop uses hram_read()/hram_write(). */

#include <stdint.h>

#define PCM_CHANNELS    8

/* PCM8 frequency numbers */
#define PCM_FREQ_3K9    0
#define PCM_FREQ_5K2    1
#define PCM_FREQ_7K8    2
#define PCM_FREQ_10K4   3
#define PCM_FREQ_15K6   4
#define PCM_FREQ_PCM16  5               /* PCM8 F5: 16-bit signed big-endian PCM, 15.6 kHz */
#define PCM_FREQ_PCM8   6               /* PCM8 F6: 8-bit signed PCM, 15.6 kHz */

void pcm_init(void);
void pcm_enable(int on);
void pcm_isr(void);                 /* called from SysTick_Handler */

/* channel control (callable from the main loop while rendering runs) */
void pcm_keyon(int ch, uint32_t mem_addr, uint32_t len, int freq, int vol, int pan);
void pcm_keyoff(int ch);
void pcm_all_off(void);
void pcm_set_vol(int ch, int vol);  /* PCM8 volume 0..15 (MXDRV/PCM8 gain table) */
void pcm_set_pan(int ch, int pan);
/* Fade-out of the whole PCM mix in OPM TL steps (0.75 dB, 0 = off, >= 72
 * silent); unlike the PCM8 volume table it really reaches silence. */
void pcm_set_fade(int att);
/* Output gain of the whole PCM mix (x1..x8, saturating), on top of the PCM8
 * volume table; balances ADPCM against the OPM. */
#define PCM_BOOST_DEFAULT 6
#define PCM_BOOST_MAX     8
void pcm_set_boost(int x);
int  pcm_get_boost(void);  /* 0 off, 1 left, 2 right, 3 both */

/* two-note test tone through the PCM path: hz1 for ms, then hz2 for ms */
void pcm_tone(uint32_t hz1, uint32_t hz2, uint32_t ms);

/* HyperRAM read that is safe while rendering runs (interrupts off; keep it short). */
void pcm_mem_read(uint32_t addr, void *buf, uint32_t len);
void pcm_mem_write(uint32_t addr, const void *buf, uint32_t len);  /* same, keeps PendSV out */
uint32_t pcm_underruns(void);       /* FPGA FIFO underruns since the previous call (mod 256) */


#endif
