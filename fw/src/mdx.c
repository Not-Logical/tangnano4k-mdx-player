/* MDX sequencer, playing from a HyperRAM copy of the file. See mdx.h. */
#include <string.h>
#include "mdx.h"
#include "opm.h"
#include "ff.h"
#include "pcm.h"
#include "pdx.h"
#include "hram.h"
#include "seq.h"

/*------------------------------------------------------------------------
 * File access: per-track window buffers
 *----------------------------------------------------------------------*/
#define WIN_SIZE    48u

typedef struct {
    uint32_t base;          /* file offset of buf[0] */
    uint32_t len;           /* valid bytes in buf (0 = empty) */
    uint8_t  buf[WIN_SIZE];
} win_t;

static FIL      fil;
static int      file_open;      /* a song is loaded */
static int      in_hram;        /* the whole file is in the HyperRAM (SD file closed) */
static uint32_t file_size;
static int      io_err;

/* Windows are filled from the HyperRAM only: the sequencer runs in the
 * PendSV handler and must never touch the card (FatFs is used by the main
 * loop meanwhile). */
static int win_fill(win_t *w, uint32_t ofs)
{
    w->len = 0;
    if (!in_hram) {
        io_err = 1;
        return -1;
    }
    uint32_t n = ofs < file_size ? file_size - ofs : 0;
    if (n > WIN_SIZE)
        n = WIN_SIZE;
    pcm_mem_read(MDX_HRAM_BASE + ofs, w->buf, n);
    w->base = ofs;
    w->len = n;
    return n ? 0 : -1;
}

static uint8_t win_rd8(win_t *w, uint32_t ofs)
{
    uint32_t d = ofs - w->base;     /* wraps to a huge value when ofs < base */
    if (d >= w->len) {
        if (ofs >= file_size || win_fill(w, ofs) != 0)
            return 0;
        d = 0;
    }
    return w->buf[d];
}

static uint16_t win_rd16(win_t *w, uint32_t ofs)
{
    return (uint16_t)((win_rd8(w, ofs) << 8) | win_rd8(w, ofs + 1));
}

/*------------------------------------------------------------------------
 * Repeat counters
 *
 * MXDRV keeps the [ ] repeat counter inside the MML data (the second
 * parameter byte of the 0xF6 command). The file is read-only here, so the
 * counters live in a small table keyed by that file offset. An entry is
 * freed when its repeat finishes, so only active repeats use slots.
 *----------------------------------------------------------------------*/
#define REP_SLOTS   32

static struct { uint32_t ofs; uint8_t cnt; } rep[REP_SLOTS];   /* ofs 0 = free */

static int rep_find(uint32_t ofs)
{
    for (int i = 0; i < REP_SLOTS; i++)
        if (rep[i].ofs == ofs)
            return i;
    return -1;
}

static void rep_set(uint32_t ofs, uint8_t cnt)
{
    int i = rep_find(ofs);
    if (i < 0)
        i = rep_find(0);
    if (i < 0)
        i = 0;                      /* table full: recycle (should not happen) */
    rep[i].ofs = ofs;
    rep[i].cnt = cnt;
}

static uint8_t rep_get(uint32_t ofs)
{
    int i = rep_find(ofs);
    return i < 0 ? 0 : rep[i].cnt;  /* the file holds 0 there */
}

static void rep_free(uint32_t ofs)
{
    int i = rep_find(ofs);
    if (i >= 0)
        rep[i].ofs = 0;
}

/*------------------------------------------------------------------------
 * Song state
 *----------------------------------------------------------------------*/
typedef struct {
    uint8_t  enable, waveform;
    uint16_t period, phase;
    int16_t  amplitude;
    int32_t  value;
} lfo_t;

typedef struct {
    win_t    win;
    uint32_t pos, end;              /* absolute file offsets */

    int32_t  pitch;                 /* (note * 64 + detune + 5) << 8 */
    int16_t  detune, portamento;
    int16_t  ticks, gate;           /* ticks_remaining, staccato counter */

    uint8_t  used, ended, waiting;
    uint8_t  skip_off, skip_on;
    int8_t   note;                  /* -1 = not sounding */
    uint8_t  loops;

    uint8_t  volume, opm_volume;
    uint8_t  staccato;
    uint8_t  kon_delay, kon_counter;
    uint8_t  pan;

    /* current voice (FM tracks): only what is needed after loading */
    uint8_t  has_voice;
    uint8_t  v_flcon, v_mask;
    uint8_t  v_tl[4];

    uint8_t  lfo_delay, lfo_counter;
    lfo_t    plfo, alfo;

    uint8_t  mhon, keysync, pms_ams;
    uint8_t  adpcm_freq;            /* ADPCM tracks: PCM8 frequency number (F) */
} track_t;

static track_t  trk[MDX_MAX_TRACKS];
static int      num_tracks;
static int      tempo;
static int      ended;
static int      fade_rate, fade_counter, fade_value;
static int      max_loops = 2;
static uint32_t unknown_cmds;

static uint32_t voice_start;
static uint8_t  voice_idx[256];     /* voice ID -> index in the voice table, 0xFF = none */

static uint32_t title_len;
static char     title_ascii[44];
static char     pdx_name[16];

static win_t    hdr;                /* header / voice reads (sequencer side) */
static win_t    twin;               /* title reads by the main loop (display, UART) */

/*------------------------------------------------------------------------
 * OPM helpers
 *----------------------------------------------------------------------*/
static const uint8_t vol_tbl[16] = {
    0x2A, 0x28, 0x25, 0x22, 0x20, 0x1D, 0x1A, 0x18,
    0x15, 0x12, 0x10, 0x0D, 0x0A, 0x08, 0x05, 0x02,
};

static uint8_t volume_to_opm(uint8_t v)
{
    if (v <= 15)
        return vol_tbl[v];
    if (v >= 128)
        return (uint8_t)(v - 128);
    return 0;
}

static uint8_t adpcm_volume(int opm_att)
{
    static const uint8_t pcm_vol[43] = {
        0x0f, 0x0f, 0x0f, 0x0e, 0x0e, 0x0e, 0x0d, 0x0d,
        0x0d, 0x0c, 0x0c, 0x0b, 0x0b, 0x0b, 0x0a, 0x0a,
        0x0a, 0x09, 0x09, 0x08, 0x08, 0x08, 0x07, 0x07,
        0x07, 0x06, 0x06, 0x05, 0x05, 0x05, 0x04, 0x04,
        0x04, 0x03, 0x03, 0x02, 0x02, 0x02, 0x01, 0x01,
        0x01, 0x00, 0x00,
    };
    if (opm_att < 0)
        opm_att = 0;
    return opm_att < 43 ? pcm_vol[opm_att] : 0;
}

/* MDX note 0 is o0d+; on the 4 MHz X68000 OPM it is played with key code
 * C# (0), which together with the +5/64 offset gives the right pitch. */
static const uint8_t kc_tbl[12] = {
    0x0, 0x1, 0x2, 0x4, 0x5, 0x6, 0x8, 0x9, 0xA, 0xC, 0xD, 0xE,
};

static void set_pitch(int ch, int32_t p)
{
    int32_t n = p >> 14;
    uint8_t kf = (uint8_t)((p >> 6) & 0xFC);
    if (n < 0) {
        n = 0;
        kf = 0;
    } else if (n > 95) {
        n = 95;
        kf = 0xFC;
    }
    opm_write((uint8_t)(0x28 + ch), (uint8_t)((n / 12) * 16 + kc_tbl[n % 12]));
    opm_write((uint8_t)(0x30 + ch), kf);
}

static void set_tl(int ch, const track_t *t, int vol)
{
    static const uint8_t carriers[8] = { 0x08, 0x08, 0x08, 0x08, 0x0C, 0x0E, 0x0E, 0x0F };
    uint8_t mask = carriers[t->v_flcon & 7];
    if (vol < 0)
        vol = 0;
    for (int i = 0; i < 4; i++) {
        int tl = t->v_tl[i] & 0x7F;
        if (mask & (1u << i)) {
            tl += vol;
            if (tl > 0x7F)
                tl = 0x7F;
        }
        opm_write((uint8_t)(0x60 + i * 8 + ch), (uint8_t)tl);
    }
}

static void set_pan(int ch, const track_t *t)
{
    opm_write((uint8_t)(0x20 + ch), (uint8_t)((t->pan << 6) | (t->v_flcon & 0x3F)));
}

static void load_voice(int ch, track_t *t, uint8_t id)
{
    uint8_t v[27];
    if (voice_idx[id] == 0xFF) {
        t->has_voice = 0;
        return;
    }
    uint32_t a = voice_start + (uint32_t)voice_idx[id] * 27u;
    for (int i = 0; i < 27; i++)
        v[i] = win_rd8(&hdr, a + (uint32_t)i);

    t->has_voice = 1;
    t->v_flcon = v[1];
    t->v_mask = v[2];
    for (int i = 0; i < 4; i++)
        t->v_tl[i] = v[7 + i];

    for (int i = 0; i < 4; i++)
        opm_write((uint8_t)(0x40 + i * 8 + ch), v[3 + i]);     /* DT1/MUL */
    set_tl(ch, t, t->opm_volume);
    for (int i = 0; i < 4; i++)
        opm_write((uint8_t)(0x80 + i * 8 + ch), v[11 + i]);    /* KS/AR */
    for (int i = 0; i < 4; i++)
        opm_write((uint8_t)(0xA0 + i * 8 + ch), v[15 + i]);    /* AME/D1R */
    for (int i = 0; i < 4; i++)
        opm_write((uint8_t)(0xC0 + i * 8 + ch), v[19 + i]);    /* DT2/D2R */
    for (int i = 0; i < 4; i++)
        opm_write((uint8_t)(0xE0 + i * 8 + ch), v[23 + i]);    /* D1L/RR */
    set_pan(ch, t);
}

static void opm_init_regs(void)
{
    opm_reset();
    for (int r = 0x00; r < 0x60; r++)
        opm_write_force((uint8_t)r, 0x00);
    for (int r = 0x60; r < 0x80; r++)
        opm_write_force((uint8_t)r, 0x7F);
    for (int r = 0x80; r < 0xE0; r++)
        opm_write_force((uint8_t)r, 0x00);
    for (int r = 0xE0; r <= 0xFF; r++)
        opm_write_force((uint8_t)r, 0x0F);
    for (int ch = 0; ch < 8; ch++)
        opm_write_force(0x08, (uint8_t)ch);
}

/*------------------------------------------------------------------------
 * Software LFOs (MP / MA)
 *----------------------------------------------------------------------*/
static void lfo_init(lfo_t *l, uint8_t wave, uint16_t period, int16_t amp)
{
    l->enable = 1;
    l->waveform = wave;
    l->period = period;
    l->amplitude = amp;
}

static void lfo_start(lfo_t *l)
{
    l->phase = 0;
    l->value = 0;
    if (l->waveform == 0 || l->waveform == 2)
        l->phase = (uint16_t)(l->period / 2);
    if (l->waveform == 2)
        l->value = (int32_t)l->amplitude * 2;
}

static void lfo_tick(lfo_t *l)
{
    if (!l->enable || l->period == 0)
        return;
    int reset = 0;
    if (++l->phase >= l->period) {
        reset = 1;
        l->phase = 0;
    }
    switch (l->waveform) {
    case 0:     /* sawtooth */
        if (reset)
            l->value = -(int32_t)l->amplitude * l->period / 2;
        else
            l->value += l->amplitude;
        break;
    case 1:     /* square */
        l->value = l->amplitude;
        if (reset)
            l->amplitude = (int16_t)-l->amplitude;
        break;
    case 2:     /* triangle */
        if (reset)
            l->amplitude = (int16_t)-l->amplitude;
        l->value += l->amplitude;
        break;
    default:
        break;
    }
}

/*------------------------------------------------------------------------
 * Sequencer
 *----------------------------------------------------------------------*/
static void check_ended(void)
{
    for (int i = 0; i < num_tracks; i++)
        if (trk[i].used && !trk[i].ended)
            return;
    ended = 1;
}

static void end_track(track_t *t)
{
    t->ended = 1;
    check_ended();
}

/* level meter: peak (1..8) of the last key-on and the keys held, per voice */
static uint8_t  meter_peak[16];
static uint16_t meter_keys, meter_hits;

static void meter_on(int ch, int att)
{
    int lvl = 8 - att / 5;          /* opm attenuation 0..42 -> 8..0 */
    if (lvl < 1) lvl = 1;
    if (lvl > 8) lvl = 8;
    meter_peak[ch] = (uint8_t)lvl;
    meter_keys |= (uint16_t)(1u << ch);
    meter_hits |= (uint16_t)(1u << ch);
}

void mdx_meter(uint8_t *peak, uint32_t *keys, uint32_t *hits)
{
    __asm volatile ("cpsid i" ::: "memory");    /* the sequencer runs in PendSV */
    for (int i = 0; i < 16; i++)
        peak[i] = meter_peak[i];
    *keys = meter_keys;
    *hits = meter_hits;
    meter_hits = 0;
    __asm volatile ("cpsie i" ::: "memory");
}

static void note_on(int ch)
{
    track_t *t = &trk[ch];
    if (ch >= 8) {                  /* ADPCM: note number = PDX sample number */
        uint32_t a, l;
        if (t->note >= 0 && pdx_sample(t->note, &a, &l))
        {
            pcm_keyon(ch - 8, a, l, t->adpcm_freq,
                      adpcm_volume(t->opm_volume), t->pan);   /* fade: pcm_set_fade() */
            meter_on(ch, t->opm_volume + fade_value);
        }
        return;
    }
    if (!t->has_voice)
        return;

    set_pitch(ch, t->pitch);
    set_tl(ch, t, t->opm_volume + fade_value);
    if (t->skip_on) {               /* legato: keep the previous key-on */
        t->skip_on = 0;
        return;
    }
    if (t->mhon) {
        opm_write((uint8_t)(0x38 + ch), t->pms_ams);
        if (t->keysync) {
            opm_write_force(0x01, 0x02);    /* LFO reset */
            opm_write_force(0x01, 0x00);
        }
    }
    if (t->lfo_delay) {
        t->lfo_counter = t->lfo_delay;
    } else {
        if (t->plfo.enable)
            lfo_start(&t->plfo);
        if (t->alfo.enable)
            lfo_start(&t->alfo);
    }
    opm_write_force(0x08, (uint8_t)(((t->v_mask & 0x0F) << 3) | ch));
    meter_on(ch, t->opm_volume + fade_value);
}

static void note_off(int ch)
{
    track_t *t = &trk[ch];
    if (t->note < 0)
        return;
    if (ch < 8) {
        if (t->skip_off) {
            t->skip_on = 1;
            t->skip_off = 0;
        } else {
            opm_write_force(0x08, (uint8_t)ch);
        }
    } else {
        pcm_keyoff(ch - 8);         /* as mdxtools: key-off stops the sample */
    }
    meter_keys &= (uint16_t)~(1u << ch);
    t->note = -1;
}

static void set_fm_volume(int ch, track_t *t)
{
    t->opm_volume = volume_to_opm(t->volume);
    if (ch < 8 && t->has_voice)
        set_tl(ch, t, t->opm_volume + fade_value);
    else if (ch >= 8)
        pcm_set_vol(ch - 8, adpcm_volume(t->opm_volume));
}

static void loop_reached(track_t *t)
{
    t->loops++;
    if (fade_rate != 0 || max_loops <= 0)
        return;
    for (int i = 0; i < num_tracks; i++) {
        const track_t *u = &trk[i];
        if (u->used && !u->ended && u->loops < max_loops)
            return;
    }
    fade_rate = 26;
    fade_counter = fade_rate;
    fade_value = 0;
}

static int cmd_len(uint8_t c, uint8_t p1)
{
    if (c <= 0x7F) return 1;
    if (c <= 0xDF) return 2;
    if (c == 0xEA || c == 0xEB || c == 0xEC)
        return (p1 == 0x80 || p1 == 0x81) ? 2 : 6;
    switch (c) {
    case 0xFE: case 0xF6: case 0xF5: case 0xF4: case 0xF3:
    case 0xF2: case 0xF1: case 0xE7:
        return 3;
    case 0xFF: case 0xFD: case 0xFC: case 0xFB: case 0xF8:
    case 0xF0: case 0xEF: case 0xED: case 0xE9:
        return 2;
    default:
        return 1;
    }
}

/* Executes one command. */
static void advance(int ch)
{
    track_t *t = &trk[ch];
    win_t *w = &t->win;
    uint32_t p = t->pos;

    if (p >= t->end || io_err) {
        end_track(t);
        return;
    }
    uint8_t c = win_rd8(w, p);

    note_off(ch);

    if (c <= 0x7F) {                            /* rest */
        t->note = -1;
        t->ticks = (int16_t)(c + 1);
        t->pos = p + 1;
        return;
    }
    if (c <= 0xDF) {                            /* note */
        t->ticks = (int16_t)(win_rd8(w, p + 1) + 1);
        t->kon_counter = 0;
        t->pos = p + 2;
        t->note = (int8_t)(c & 0x7F);
        t->pitch = (5 + t->note * 64 + t->detune) * 256;
        if (t->staccato <= 8) {
            t->gate = (int16_t)(t->staccato * t->ticks / 8);
        } else {
            t->gate = (int16_t)(t->ticks - (256 - t->staccato));
            if (t->gate < 0)
                t->gate = 0;
        }
        if (t->kon_delay)
            t->kon_counter = t->kon_delay;
        else
            note_on(ch);
        return;
    }

    uint8_t p1 = win_rd8(w, p + 1);
    switch (c) {
    case 0xFF:                                  /* @t tempo */
        tempo = p1;
        opm_write_force(0x12, p1);              /* Timer B value, as MXDRV does */
        t->pos = p + 2;
        break;
    case 0xFE:                                  /* y reg,data */
        opm_write(p1, win_rd8(w, p + 2));
        t->pos = p + 3;
        break;
    case 0xFD:                                  /* @ voice */
        if (ch < 8)
            load_voice(ch, t, p1);
        t->pos = p + 2;
        break;
    case 0xFC:                                  /* p pan */
        t->pan = p1 & 3;
        if (ch < 8) {
            if (t->has_voice)
                set_pan(ch, t);
        } else {
            pcm_set_pan(ch - 8, t->pan);
        }
        t->pos = p + 2;
        break;
    case 0xFB:                                  /* @v volume */
        t->volume = p1;
        set_fm_volume(ch, t);
        t->pos = p + 2;
        break;
    case 0xFA:                                  /* ( volume down */
        if (t->volume < 16 && t->volume > 0) t->volume--;
        else if (t->volume >= 128 && t->volume < 255) t->volume++;
        set_fm_volume(ch, t);
        t->pos = p + 1;
        break;
    case 0xF9:                                  /* ) volume up */
        if (t->volume < 15) t->volume++;
        else if (t->volume > 128) t->volume--;
        set_fm_volume(ch, t);
        t->pos = p + 1;
        break;
    case 0xF8:                                  /* q gate time */
        t->staccato = p1;
        t->pos = p + 2;
        break;
    case 0xF7:                                  /* & legato */
        if (ch < 8)
            t->skip_off = 1;
        t->pos = p + 1;
        break;
    case 0xF6:                                  /* [ repeat start */
        rep_set(p + 2, p1);
        t->pos = p + 3;
        break;
    case 0xF5: {                                /* ] repeat end */
        int16_t ofs = (int16_t)win_rd16(w, p + 1);
        uint32_t q = p + 3;
        uint32_t cnt_ofs = q + (uint32_t)(int32_t)ofs - 1u;
        uint8_t cnt = rep_get(cnt_ofs);
        if (cnt > 1) {
            rep_set(cnt_ofs, (uint8_t)(cnt - 1));
            q += (uint32_t)(int32_t)ofs;
        } else {
            rep_free(cnt_ofs);
        }
        t->pos = q;
        break;
    }
    case 0xF4: {                                /* / repeat escape */
        int16_t ofs = (int16_t)win_rd16(w, p + 1);
        uint32_t q = p + 3;
        uint32_t end_par = q + (uint32_t)(int32_t)ofs;          /* parameter word of the ] */
        int16_t start_ofs = (int16_t)win_rd16(&hdr, end_par);
        uint32_t cnt_ofs = end_par + (uint32_t)(int32_t)start_ofs + 1u;
        if (rep_get(cnt_ofs) <= 1) {
            rep_free(cnt_ofs);
            q = end_par + 2u;
        }
        t->pos = q;
        break;
    }
    case 0xF3:                                  /* D detune */
        if (ch < 8)
            t->detune = (int16_t)win_rd16(w, p + 1);
        t->pos = p + 3;
        break;
    case 0xF2:                                  /* _ portamento */
        if (ch < 8)
            t->portamento = (int16_t)win_rd16(w, p + 1);
        t->pos = p + 3;
        break;
    case 0xF1:                                  /* end / L loop */
        if (p1 == 0) {
            t->pos = p + 2;
            end_track(t);
        } else {
            int16_t ofs = (int16_t)win_rd16(w, p + 1);
            loop_reached(t);
            t->pos = p + 3 + (uint32_t)(int32_t)ofs;
        }
        break;
    case 0xF0:                                  /* k key-on delay */
        t->kon_delay = p1;
        t->pos = p + 2;
        break;
    case 0xEF:                                  /* S sync send */
        if (p1 < num_tracks)
            trk[p1].waiting = 0;
        t->pos = p + 2;
        break;
    case 0xEE:                                  /* W sync wait */
        t->waiting = 1;
        t->pos = p + 1;
        break;
    case 0xED:                                  /* F noise / ADPCM frequency */
        if (ch < 8)
            opm_write_force(0x0F, (uint8_t)((p1 & 0x80) | (p1 & 0x1F)));
        else
            t->adpcm_freq = p1 <= 6 ? p1 : 4;   /* PCM8: 0-4 ADPCM rates, 5 = 16-bit PCM, 6 = 8-bit PCM */
        t->pos = p + 2;
        break;
    case 0xEC:                                  /* MP pitch LFO */
    case 0xEB: {                                /* MA amplitude LFO */
        lfo_t *l = (c == 0xEC) ? &t->plfo : &t->alfo;
        if (p1 == 0x80) {
            if (ch < 8) l->enable = 0;
            t->pos = p + 2;
        } else if (p1 == 0x81) {
            if (ch < 8) l->enable = 1;
            t->pos = p + 2;
        } else {
            if (ch < 8)
                lfo_init(l, p1, win_rd16(w, p + 2), (int16_t)win_rd16(w, p + 4));
            t->pos = p + 6;
        }
        break;
    }
    case 0xEA:                                  /* MH OPM hardware LFO */
        if (p1 == 0x80) {
            t->mhon = 0;
            t->pos = p + 2;
        } else if (p1 == 0x81) {
            t->mhon = 1;
            t->pos = p + 2;
        } else {
            uint8_t freq = win_rd8(w, p + 2);
            uint8_t pmd = win_rd8(w, p + 3);
            uint8_t amd = win_rd8(w, p + 4);
            t->keysync = p1 & 0x40;
            t->pms_ams = win_rd8(w, p + 5);
            t->mhon = 1;
            opm_write_force(0x19, 0x00);
            opm_write_force(0x1B, p1 & 0x03);
            opm_write_force(0x18, freq);
            if (pmd & 0x7F)
                opm_write_force(0x19, pmd);
            if (amd)
                opm_write_force(0x19, amd);
            t->pos = p + 6;
        }
        break;
    case 0xE9:                                  /* MD LFO delay */
        t->lfo_delay = p1;
        t->pos = p + 2;
        break;
    case 0xE7:                                  /* extended: 0x01 n = fade-out */
        if (p1 == 0x01)
            mdx_fadeout(win_rd8(w, p + 2));
        t->pos = p + 3;
        break;
    default:                                    /* 0xE8 PCM8 enable, 0xE6 ... */
        unknown_cmds++;
        t->pos = p + (uint32_t)cmd_len(c, p1);
        break;
    }
}

static void track_tick(int ch)
{
    track_t *t = &trk[ch];
    if (!t->used || t->ended || t->waiting)
        return;

    if (t->kon_counter > 0) {
        if (--t->kon_counter == 0 && t->gate > 0)
            note_on(ch);
    }
    if (--t->gate <= 0 && t->kon_counter == 0)
        note_off(ch);

    if (--t->ticks == 0)
        t->portamento = 0;

    if (ch < 8) {
        t->pitch += t->portamento;
        int32_t p = t->pitch;
        if (t->lfo_counter) {
            if (--t->lfo_counter == 0) {
                if (t->plfo.enable) lfo_start(&t->plfo);
                if (t->alfo.enable) lfo_start(&t->alfo);
            }
        }
        if (t->plfo.enable && t->lfo_counter == 0) {
            p += t->plfo.value;
            lfo_tick(&t->plfo);
        }
        set_pitch(ch, p);

        int vol = t->opm_volume + fade_value;
        if (t->alfo.enable && t->lfo_counter == 0) {
            lfo_tick(&t->alfo);
            vol += t->alfo.value;
        }
        if (t->has_voice)
            set_tl(ch, t, vol);
    }

    /* A loop without any rest or note would never advance time: give up on
     * the track instead of hanging (e.g. a lone "L" at the end of a track). */
    for (int guard = 0; t->ticks <= 0 && !t->ended; guard++) {
        if (guard >= 1000) {
            end_track(t);
            break;
        }
        advance(ch);
    }
}

void mdx_tick(void)
{
    if (!file_open || ended)
        return;
    if (fade_rate > 0 && --fade_counter == 0) {
        fade_counter = fade_rate;
        if (++fade_value > 72) {
            ended = 1;
            return;
        }
        pcm_set_fade(fade_value);   /* PCM follows the FM fade step by step */
    }
    for (int i = 0; i < num_tracks; i++)
        track_tick(i);
    if (io_err)
        ended = 1;
}

/*------------------------------------------------------------------------
 * Loading
 *----------------------------------------------------------------------*/
static void track_reset(track_t *t)
{
    memset(t, 0, sizeof(*t));
    t->staccato = 8;
    t->volume = 8;
    t->opm_volume = volume_to_opm(8);
    t->note = -1;
    t->pan = 3;
    t->adpcm_freq = 4;              /* 15.6 kHz */
}

int mdx_open(const char *path)
{
    uint32_t i;

    mdx_close();
    io_err = 0;
    ended = 0;
    fade_rate = fade_counter = fade_value = 0;
    unknown_cmds = 0;
    num_tracks = 0;
    title_ascii[0] = 0;
    pdx_name[0] = 0;
    memset(rep, 0, sizeof(rep));
    memset(voice_idx, 0xFF, sizeof(voice_idx));
    for (int k = 0; k < MDX_MAX_TRACKS; k++)
        track_reset(&trk[k]);
    hdr.len = 0;
    twin.len = 0;

    if (f_open(&fil, path, FA_READ) != FR_OK)
        return MDX_ERR_OPEN;
    file_open = 1;
    file_size = (uint32_t)f_size(&fil);

    /* Copy the whole file to the HyperRAM, then read only from there: the
     * sequencer runs in an interrupt handler and cannot use the card.
     * Real MDX files are far smaller (16-bit offsets). */
    in_hram = 0;
    if (file_size > MDX_HRAM_MAX) {
        mdx_close();
        return MDX_ERR_SIZE;
    }
    {
        uint8_t tmp[64];
        uint32_t a = 0;
        while (a < file_size) {
            UINT br = 0;
            if (f_read(&fil, tmp, sizeof tmp, &br) != FR_OK || br == 0) {
                io_err = 1;
                goto io_fail;
            }
            pcm_mem_write(MDX_HRAM_BASE + a, tmp, br);
            a += br;
        }
        f_close(&fil);
        in_hram = 1;
    }

    /* Title: Shift_JIS text terminated by CR LF EOF (0x0D 0x0A 0x1A). */
    uint32_t limit = file_size < 4096u ? file_size : 4096u;
    uint8_t a = 0, b = 0, c;
    uint32_t n = 0;
    int dbcs = 0;
    for (i = 0; i < limit; i++) {
        c = win_rd8(&hdr, i);
        if (io_err)
            goto io_fail;
        if (a == 0x0D && b == 0x0A && c == 0x1A)
            break;
        a = b;
        b = c;
    }
    if (i >= limit)
        goto fmt_fail;
    title_len = i >= 2 ? i - 2 : 0;
    for (uint32_t k = 0; k < title_len; k++) {
        c = win_rd8(&hdr, k);
        if (dbcs) {
            dbcs = 0;
            continue;
        }
        if ((c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC)) {
            dbcs = 1;                   /* first byte of a 2-byte character */
            continue;
        }
        if (c == '\t')
            c = ' ';
        if (c < 0x20 || c > 0x7E)
            continue;
        if (c == ' ' && (n == 0 || title_ascii[n - 1] == ' '))
            continue;                   /* squeeze spaces */
        if (n < sizeof(title_ascii) - 1)
            title_ascii[n++] = (char)c;
    }
    while (n && title_ascii[n - 1] == ' ')
        n--;
    title_ascii[n] = 0;

    /* PDX file name, NUL terminated */
    i++;
    n = 0;
    for (; i < file_size; i++) {
        c = win_rd8(&hdr, i);
        if (c == 0)
            break;
        if (n < sizeof(pdx_name) - 1)
            pdx_name[n++] = (char)c;
    }
    pdx_name[n] = 0;
    if (i >= file_size || io_err)
        goto fmt_fail;
    i++;

    /* Offset table: voices + up to 16 tracks, relative to 'base' */
    uint32_t base = i;
    if (win_rd8(&hdr, base + 4) == 'L' && win_rd8(&hdr, base + 5) == 'Z' &&
        win_rd8(&hdr, base + 6) == 'X') {
        mdx_close();
        return MDX_ERR_LZX;
    }

    uint32_t ofs[17], len[17];
    uint32_t span = file_size > base ? file_size - base : 0;
    uint32_t min_ofs = span;
    for (int k = 0; k < 17; k++) {
        ofs[k] = win_rd16(&hdr, base + (uint32_t)k * 2u);
        if (ofs[k] >= span) {
            len[k] = 0;
        } else {
            len[k] = span - ofs[k];
            if (k < 10 && ofs[k] < min_ofs)
                min_ofs = ofs[k];
        }
    }
    if (io_err)
        goto io_fail;
    num_tracks = min_ofs >= 2 ? (int)((min_ofs - 2) / 2) : 0;
    if (num_tracks > MDX_MAX_TRACKS)
        num_tracks = MDX_MAX_TRACKS;

    /* a chunk ends where the next chunk (by offset) starts */
    for (int k = 0; k < 17; k++) {
        if (!len[k])
            continue;
        if (k > num_tracks + 1) {
            len[k] = 0;
            continue;
        }
        for (int j = 0; j <= num_tracks; j++) {
            if (!len[j])
                continue;
            if (ofs[k] < ofs[j] && len[k] > ofs[j] - ofs[k])
                len[k] = ofs[j] - ofs[k];
        }
    }
    /* chunks starting inside another chunk are invalid */
    for (int k = 0; k <= num_tracks; k++) {
        if (!len[k])
            continue;
        for (int j = 0; j <= num_tracks; j++) {
            if (len[j] && ofs[k] > ofs[j] && ofs[k] < ofs[j] + len[j]) {
                len[k] = 0;
                break;
            }
        }
    }

    /* voices: 27 bytes each, the first byte is the voice number */
    voice_start = base + ofs[0];
    uint32_t nv = len[0] / 27u;
    if (nv > 255)
        nv = 255;
    for (uint32_t k = 0; k < nv; k++)
        voice_idx[win_rd8(&hdr, voice_start + k * 27u)] = (uint8_t)k;

    for (int k = 0; k < num_tracks; k++) {
        trk[k].used = 1;
        trk[k].pos = base + ofs[k + 1];
        trk[k].end = trk[k].pos + len[k + 1];
    }
    if (io_err)
        goto io_fail;

    /* default tempo: 120 BPM */
    tempo = 256 - (78125 / (16 * 120));
    opm_init_regs();
    opm_write_force(0x12, (uint8_t)tempo);
    return MDX_OK;

io_fail:
    mdx_close();
    return MDX_ERR_IO;
fmt_fail:
    mdx_close();
    return MDX_ERR_FORMAT;
}

void mdx_close(void)
{
    seq_stop();                     /* no tick may run while we reset the state */
    if (file_open) {
        if (!in_hram)
            f_close(&fil);
        file_open = 0;
        in_hram = 0;
        opm_init_regs();            /* silence everything */
    }
    pcm_all_off();
    pcm_set_fade(0);
    meter_keys = 0;
    ended = 1;
}

/*------------------------------------------------------------------------
 * Queries
 *----------------------------------------------------------------------*/
uint32_t mdx_tick_samples(void)
{
    /* Timer B period = 1024 * (256 - NB) / phiM, one OPM sample = 64 / phiM */
    return 16u * (uint32_t)(256 - tempo);
}

int mdx_ended(void)             { return ended; }
int mdx_io_error(void)          { return io_err; }
int mdx_faded(void)             { return fade_rate != 0; }
const char *mdx_title_ascii(void) { return title_ascii; }
const char *mdx_pdx_name(void)  { return pdx_name; }
int mdx_num_tracks(void)        { return num_tracks; }
int mdx_tempo(void)             { return tempo; }
uint32_t mdx_unknown_cmds(void) { return unknown_cmds; }

void mdx_set_max_loops(int loops) { max_loops = loops; }

void mdx_fadeout(int rate)
{
    if (fade_rate != 0)
        return;
    fade_rate = rate / 2 + 1;
    fade_counter = fade_rate;
    fade_value = 0;
}

int mdx_loop_count(void)
{
    int m = -1;
    for (int i = 0; i < num_tracks; i++) {
        const track_t *t = &trk[i];
        if (t->used && !t->ended && (m < 0 || t->loops < m))
            m = t->loops;
    }
    return m < 0 ? 0 : m;
}

void mdx_title_raw(void (*put)(char c))
{
    if (!file_open)
        return;
    for (uint32_t k = 0; k < title_len; k++)
        put((char)win_rd8(&twin, k));
}

uint32_t mdx_title_len(void)
{
    return file_open ? title_len : 0;
}

int mdx_title_byte(uint32_t k)
{
    return win_rd8(&twin, k);
}
