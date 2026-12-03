/* 8-channel ADPCM software mixer, see pcm.h. */
#include "pcm.h"
#include "hw.h"
#include "hram.h"
#include "timer.h"
#include "uart.h"
#include "pcm_tab.h"
#include <arm_acle.h>

#define RING_SIZE   128u            /* 8.2 ms at 15.625 kHz */
#define RING_MASK   (RING_SIZE - 1u)
#define CHUNK       32u             /* samples rendered per step */
#define CH_BUF      32u             /* HyperRAM bytes fetched per refill (64 nibbles) */
#define MIX_SHIFT   10              /* 12-bit sample * gain / 1024, as mdxtools mixes it */

#define MODE_ADPCM  0
#define MODE_PCM16  1               /* PCM8 F5: 16-bit signed, big endian, 15.6 kHz */
#define MODE_PCM8   2               /* PCM8 F6: 8-bit signed, 15.6 kHz */

typedef struct {
    uint32_t addr, end;             /* next HyperRAM fetch address, end of sample */
    uint32_t frac, step;            /* 16.16 position at 15.625 kHz */
    int32_t  gain;                  /* PCM8 gain, /1024 */
    int16_t  smp;                   /* ADPCM predictor, 12 bit */
    int16_t  out;                   /* current output value, 16-bit scale */
    uint8_t  mode;                  /* MODE_ADPCM / MODE_PCM16 / MODE_PCM8 */
    uint8_t  hold;                  /* ADPCM: high nibble of the current byte */
    uint8_t  index, nib, pan, active, bpos, blen;
    uint8_t  buf[CH_BUF];
} pcm_ch_t;

static pcm_ch_t ch_tab[PCM_CHANNELS];
static uint32_t ring[RING_SIZE];
static volatile uint32_t ring_rd, ring_wr;   /* rd: SysTick, wr: PendSV */
static volatile int enabled;
static volatile uint32_t tone_left;
static volatile int32_t boost = PCM_BOOST_DEFAULT;     /* output gain of the PCM mix */
static uint32_t tone_ph;
static uint32_t mem_bytes;                  /* benchmark statistics */

/* 3.9, 5.2, 7.8, 10.4, 15.6 kHz relative to 15.625 kHz, 16.16 */
static const uint32_t freq_step[5] = { 0x4000u, 0x5555u, 0x8000u, 0xAAABu, 0x10000u };

/* PCM8 volume 0..15 -> gain (/1024), the MXDRV/PCM8 table as used by mdxtools
 * (adpcm_pcm_mix_driver.c: vol_40_a0[vol_00_0f[v] - 0x40]). */
static const uint16_t vol_tab[16] = {
     267,  410,  492,  656,  799, 1045, 1270, 1536,
    2048, 2479, 2991, 3994, 5325, 6431, 8561, 10363,
};

static inline void irq_off(void) { __asm volatile ("cpsid i" ::: "memory"); }
static inline void irq_on(void)  { __asm volatile ("cpsie i" ::: "memory"); }

/*------------------------------------------------------------------------
 * decoder / mixer. Channel-major: every active channel adds a whole chunk
 * into acc_l/acc_r with its state held in registers, and tables replace the
 * per-nibble arithmetic. Code runs from the (slow) on-chip flash, so the
 * instruction count is what matters.
 *----------------------------------------------------------------------*/
static int32_t acc_l[CHUNK], acc_r[CHUNK];

/* Refills the channel buffer from the HyperRAM; 0 at the end of the sample. */
static int refill(pcm_ch_t *c)
{
    if (c->addr >= c->end)
        return 0;
    uint32_t n = c->end - c->addr;
    if (n > CH_BUF)
        n = CH_BUF;
    hram_read(c->addr, c->buf, n);
    mem_bytes += n;
    c->addr += n;
    c->blen = (uint8_t)n;
    c->bpos = 0;
    return 1;
}

/* Next sample byte, -1 at the end. */
static inline int fetch(pcm_ch_t *c)
{
    if (c->bpos >= c->blen && !refill(c))
        return -1;
    return c->buf[c->bpos++];
}

static void stop_ch(pcm_ch_t *c)
{
    c->active = 0;
    c->smp = 0;
    c->out = 0;
}

/* ADPCM (MSM6258, low nibble first as on the X68000). Adds 12-bit sample *
 * gain for n output samples. step <= 1.0, so at most one nibble per sample. */
static void mix_adpcm(pcm_ch_t *c, uint32_t n)
{
    uint32_t frac = c->frac;
    const uint32_t step = c->step;
    int32_t smp = c->smp;
    uint32_t idx = c->index, nib = c->nib, hold = c->hold;
    const int32_t g = c->gain;
    int32_t *pl = (c->pan & 1u) ? acc_l : 0;
    int32_t *pr = (c->pan & 2u) ? acc_r : 0;

    for (uint32_t k = 0; k < n; k++) {
        frac += step;
        if (frac >= 0x10000u) {
            frac -= 0x10000u;
            uint32_t code;
            if (nib) {
                code = hold;
                nib = 0;
            } else {
                int b = fetch(c);
                if (b < 0) {
                    stop_ch(c);
                    return;
                }
                code = (uint32_t)b & 15u;
                hold = (uint32_t)b >> 4;
                nib = 1;
            }
            smp = __ssat(smp + adpcm_diff[idx * 16u + code], 12);
            idx = adpcm_next[idx * 8u + (code & 7u)];
        }
        int32_t v = smp * g;
        if (pl) pl[k] += v;
        if (pr) pr[k] += v;
    }
    c->frac = frac;
    c->smp = (int16_t)smp;
    c->index = (uint8_t)idx;
    c->nib = (uint8_t)nib;
    c->hold = (uint8_t)hold;
}

/* PCM8 F5 (16-bit BE) / F6 (8-bit), 15.6 kHz. 16-bit value * gain / 16. */
static void mix_pcm(pcm_ch_t *c, uint32_t n)
{
    uint32_t frac = c->frac;
    const uint32_t step = c->step;
    int32_t out = c->out;
    const int32_t g = c->gain;
    const int m16 = c->mode == MODE_PCM16;
    int32_t *pl = (c->pan & 1u) ? acc_l : 0;
    int32_t *pr = (c->pan & 2u) ? acc_r : 0;

    for (uint32_t k = 0; k < n; k++) {
        frac += step;
        if (frac >= 0x10000u) {
            frac -= 0x10000u;
            if (m16) {
                int hi = fetch(c), lo = fetch(c);
                if (lo < 0) {
                    stop_ch(c);
                    return;
                }
                out = (int16_t)(uint16_t)((hi << 8) | lo);
            } else {
                int b = fetch(c);
                if (b < 0) {
                    stop_ch(c);
                    return;
                }
                out = (int8_t)b * 256;
            }
        }
        int32_t v = (out * g) >> 4;
        if (pl) pl[k] += v;
        if (pr) pr[k] += v;
    }
    c->frac = frac;
    c->out = (int16_t)out;
}

/* Renders n stereo samples into ring[pos..] (wrapping), without publishing them. */
static void render(uint32_t pos, uint32_t n)
{
    while (n) {
        uint32_t m = n < CHUNK ? n : CHUNK;
        for (uint32_t k = 0; k < m; k++)
            acc_l[k] = acc_r[k] = 0;
        for (int i = 0; i < PCM_CHANNELS; i++) {
            pcm_ch_t *c = &ch_tab[i];
            if (!c->active)
                continue;
            if (c->mode == MODE_ADPCM)
                mix_adpcm(c, m);
            else
                mix_pcm(c, m);
        }
        const int32_t b = boost;
        for (uint32_t k = 0; k < m; k++) {
            int32_t l = (acc_l[k] * b) >> MIX_SHIFT;
            int32_t r = (acc_r[k] * b) >> MIX_SHIFT;
            if (tone_left) {
                tone_left--;
                tone_ph += 3691u;                   /* 880 Hz at 15.625 kHz, 16-bit phase */
                int32_t t = (int32_t)(tone_ph & 0x7FFFu);
                if (tone_ph & 0x8000u) t = 0x7FFF - t;
                t = (t - 0x4000) >> 2;              /* triangle, +-4096 */
                l += t;
                r += t;
            }
            l = __ssat(l, 16);
            r = __ssat(r, 16);
            ring[(pos + k) & RING_MASK] = ((uint32_t)r << 16) | ((uint32_t)l & 0xFFFFu);
        }
        pos += m;
        n -= m;
    }
}

static uint32_t ring_free(void)
{
    return (ring_rd - ring_wr - 1u) & RING_MASK;
}

/*------------------------------------------------------------------------
 * interrupt side
 *----------------------------------------------------------------------*/
void pcm_isr(void)
{
    uint32_t rd = ring_rd, wr = ring_wr;
    if (rd != wr) {
        uint32_t lvl = PCM_STATUS & 7u;
        while (lvl < PCM_FIFO_DEPTH && rd != wr) {
            PCM_DATA = ring[rd];
            rd = (rd + 1u) & RING_MASK;
            lvl++;
        }
        ring_rd = rd;
    }
    if (enabled && ring_free() >= CHUNK)
        SCB_ICSR = SCB_ICSR_PENDSVSET;
}

void PendSV_Handler(void)
{
    while (enabled && ring_free() >= CHUNK) {
        uint32_t wr = ring_wr;
        render(wr, CHUNK);
        ring_wr = (wr + CHUNK) & RING_MASK;
    }
}

/*------------------------------------------------------------------------
 * control
 *----------------------------------------------------------------------*/
void pcm_init(void)
{
    enabled = 0;
    for (int i = 0; i < PCM_CHANNELS; i++)
        ch_tab[i].active = 0;
    ring_rd = ring_wr = 0;
}

void pcm_enable(int on)
{
    enabled = on;       /* a pending PendSV runs before the caller continues */
    __asm volatile ("dsb\n isb" ::: "memory");
}

void pcm_keyon(int ch, uint32_t mem_addr, uint32_t len, int freq, int vol, int pan)
{
    if ((unsigned)ch >= PCM_CHANNELS)
        return;
    pcm_ch_t *c = &ch_tab[ch];
    irq_off();
    c->addr = mem_addr;
    c->end = mem_addr + len;
    c->frac = 0;
    c->mode = freq == 5 ? MODE_PCM16 : freq == 6 ? MODE_PCM8 : MODE_ADPCM;
    c->step = freq_step[(unsigned)freq <= 4u ? freq : 4];   /* PCM modes: 15.6 kHz */
    c->gain = vol_tab[vol & 15];
    c->pan = (uint8_t)(pan & 3);
    c->smp = 0;
    c->out = 0;
    c->hold = 0;
    c->index = 0;
    c->bpos = c->blen = 0;
    c->nib = 0;
    c->active = len != 0;
    irq_on();
}

void pcm_keyoff(int ch)
{
    if ((unsigned)ch < PCM_CHANNELS)
        ch_tab[ch].active = 0;
}

void pcm_all_off(void)
{
    for (int i = 0; i < PCM_CHANNELS; i++)
        ch_tab[i].active = 0;
}

void pcm_set_vol(int ch, int vol)
{
    if ((unsigned)ch < PCM_CHANNELS)
        ch_tab[ch].gain = vol_tab[vol & 15];
}

void pcm_set_pan(int ch, int pan)
{
    if ((unsigned)ch < PCM_CHANNELS)
        ch_tab[ch].pan = (uint8_t)(pan & 3);
}

void pcm_tone(uint32_t ms)
{
    tone_left = ms * 125u / 8u;         /* 15.625 samples per ms */
}

void pcm_mem_read(uint32_t addr, void *buf, uint32_t len)
{
    irq_off();                      /* PendSV must not move the HyperRAM address meanwhile */
    hram_read(addr, buf, len);
    irq_on();
}

uint32_t pcm_underruns(void)
{
    static uint32_t last;
    uint32_t now = (PCM_STATUS >> 8) & 0xFFu;
    uint32_t d = (now - last) & 0xFFu;
    last = now;
    return d;
}

/*------------------------------------------------------------------------
 * benchmark (rendering must be disabled; samples are rendered into the
 * ring but never published, so nothing reaches the DAC)
 *----------------------------------------------------------------------*/
static void log_val(const char *name, uint32_t v, const char *unit)
{
    uart_puts(name);
    uart_putdec((int32_t)v);
    uart_puts(unit);
}

void pcm_bench(void)
{
    const uint32_t N = 512;
    uint32_t t0, t1;

    pcm_enable(0);
    uart_puts("PCM bench (");
    uart_puts(cycles_source_dwt() ? "DWT" : "SysTick");
    uart_puts(" cycles)\n");

    t0 = cycles_now();
    for (uint32_t a = 0; a < 256u; a += CH_BUF)   /* same block size as rendering */
        hram_read(a, ch_tab[0].buf, CH_BUF);
    t1 = cycles_now();
    log_val("  hram_read 8x32 B: ", t1 - t0, " cyc");
    log_val(" = ", (t1 - t0) / 256u, " cyc/byte\n");

    t0 = cycles_now();
    render(ring_wr, N);
    t1 = cycles_now();
    log_val("  idle mix: ", (t1 - t0) / N, " cyc/sample\n");

    for (int i = 0; i < PCM_CHANNELS; i++)
        pcm_keyon(i, (uint32_t)i * 0x8000u, 0x8000u, PCM_FREQ_15K6, 8, 3);
    mem_bytes = 0;
    t0 = cycles_now();
    render(ring_wr, N);
    t1 = cycles_now();
    pcm_all_off();
    uint32_t per = (t1 - t0) / N;
    log_val("  8ch ADPCM: ", per, " cyc/sample");
    log_val(" (", per * 100u / (SYSCLK_HZ / PCM_RATE), "% CPU)");
    log_val(", HRAM ", mem_bytes, " B\n");

    for (int i = 0; i < PCM_CHANNELS; i++)
        pcm_keyon(i, (uint32_t)i * 0x8000u, 0x8000u, 5, 8, 3);    /* F5: 16-bit PCM */
    mem_bytes = 0;
    t0 = cycles_now();
    render(ring_wr, N);
    t1 = cycles_now();
    pcm_all_off();
    per = (t1 - t0) / N;
    log_val("  8ch PCM16: ", per, " cyc/sample");
    log_val(" (", per * 100u / (SYSCLK_HZ / PCM_RATE), "% CPU)");
    log_val(", HRAM ", mem_bytes, " B\n");
}

void pcm_set_boost(int x)
{
    if (x < 1) x = 1;
    if (x > PCM_BOOST_MAX) x = PCM_BOOST_MAX;
    boost = x;
}

int pcm_get_boost(void)
{
    return (int)boost;
}
