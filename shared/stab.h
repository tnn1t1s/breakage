/* SPDX-License-Identifier: MPL-2.0 */
/* stab: dub chord stabs, an analog synth's way, after "Beautiful Chords with Analog & Roar" (sonfx, YouTube
 * BnMMM1lM-Tw): two oscillators an octave apart (the low one with a sub, the high one hard-synced), a little drift
 * between them ("stretch and error"), short and plucky so a delay can breathe, a low-pass with its envelope per note,
 * then on the chord a notch moved by smoothed noise (not an LFO), tanh saturation; the top note of each chord a
 * random velocity (its filter and level move with it). The delay and reverb are the app's sends.
 *
 * And its sequencer: a pattern of chords on 32 16ths (two bars), each a root (semitones from the key's), a chord and
 * a length, played from the clock like shared/bass.c's lines.
 *
 *   stab_init(&v)                  once
 *   v.p = sound                    the sound (from the main loop at any time: the render reads it every 16 samples)
 *   stab_line(&v, ev, n)           the pattern (from the render, between blocks)
 *   stab_clock(&v, tick, spt)      every sample, from the render: the 16ths' chords (tick -1: stopped, all released)
 *   stab_chord(&v, notes, n, vel, samples)   a chord now, held that long
 *   stab_block(&v, out, n)         n samples into out (written), about -1..1 (mono sum of stereo render)
 *   stab_block_stereo(&v, l, r, n) n stereo samples into l, r (written), about -1..1 (n even; the voices are rendered
 *                                  at half the rate, 22.05 kHz, air-lifted and interpolated up)
 *   stab_vary(src, n, var, out)    a pattern's variation (offbeat, push, half, echo, legato, ...)
 *
 * Needs, before it in the unity build: fastmath.h, fx.h, bass.c (its oscillators, envelopes, b_mtof). Float, no libm,
 * no malloc, C99. */
#pragma once
#include <stdint.h>
#include "fx.h"
#include "bass.h"

#define STAB_MAXN 5                       /* a chord's notes */
#define STAB_SLOTS 3                      /* chords sounding: the one playing, the one before in its release, and one
                                           * more let go fast (2 ms) when a third comes */
#define STAB_ENS_N 128u                   /* stereo ensemble ring buffer length at 22.05 kHz (5.8 ms max delay) */

enum { STAB_SAWSAW, STAB_SAWSQR, STAB_SQRSAW, STAB_SQRSQR, STAB_SAWSIN, STAB_SINSQR, STAB_NWAVES };
extern const char *const STAB_WAVES_S[STAB_NWAVES];   /* "SAW SAW" .. (the low oscillator, then the high) */
extern const uint8_t STAB_W[STAB_NWAVES][2];

typedef struct {
    uint8_t waves;                        /* STAB_*: the two oscillators' shapes */
    float sync;                           /* the high oscillator's sync: 1 none .. 8 (its slave at that ratio) */
    float sub;                            /* 0..1: a square an octave under the low one */
    float drift;                          /* cents: each note's error, each oscillator its own, and a slow wander */
    float cut, q, env, fdec;              /* the low-pass: Hz, Q; its envelope: octaves up, its decay ms */
    float att, dec, sus, rel;             /* the level's: ms, ms, 0..1, ms */
    float notch, ndepth, nrate;           /* the notch: Hz (below 100: off), octaves the noise moves it, its rate Hz */
    float veldev;                         /* 0..1: the top note's velocity, random by up to this */
    float drive, level;                   /* tanh 1..10; dB */
    /* the LFO on the cutoff (last: a sound without it has it off) */
    float ldepth;                         /* octaves it swings, all told (0: off) */
    uint8_t lwave, lrate, lsync;          /* STAB_L*: its shape; STAB_LRATE_S its length (in time with the clock);
                                           * 0 the bar's, 1 each chord's (it starts again with each) */
} stab_sound_t;

enum { STAB_LSINE, STAB_LTRI, STAB_LSAWUP, STAB_LSAWDN, STAB_LSQR, STAB_LRAND, STAB_NLWAVES };
extern const char *const STAB_LWAVE_S[STAB_NLWAVES];
#define STAB_NLRATES 10
extern const char *const STAB_LRATE_S[STAB_NLRATES];   /* "4 BAR" .. "1/16" */
extern const uint16_t STAB_LRATE_TK[STAB_NLRATES];     /* its cycle in the clock's ticks (24 a beat) */
extern const char *const STAB_LSYNC_S[2];
float stab_lfo_at(int wave, float ph);                 /* -1..1 at ph (0..1 its cycle); random: a fixed one (a view's) */

/* the chords: semitones from the root (CHORD_NAME their names, short and capital: the large font has capitals only) */
#define STAB_NCHORDS 12
typedef struct { const char *name; uint8_t n; int8_t st[STAB_MAXN]; } stab_chord_t;
extern const stab_chord_t STAB_CHORD[STAB_NCHORDS];
#define STAB_NCHORDS_X 16                 /* chords an app may add (a pattern bank's: indexes STAB_NCHORDS..) */
const stab_chord_t *stab_chord_at(uint32_t c);           /* chord c: a built-in one, an added one, else c % STAB_NCHORDS */
void stab_chords_extra(const stab_chord_t *x, uint32_t n);   /* the added chords (0, 0: none) */

typedef struct { uint8_t step, len; int8_t root; uint8_t chord, vel; } stab_ev_t;   /* a pattern's chord */

typedef struct {                          /* a chord's note: its oscillators */
    float ph1, pm, ps, phs;               /* the low oscillator's phase; the high one's master and slave; the sub's */
    float b1, b2, inv_b1, inv_b2;         /* precomputed base increments and reciprocals at note-on (1 / HF) */
    float e1, e2;                         /* each oscillator's error, cents */
    float note, g;                        /* MIDI; its level (the top note's: from its random velocity) */
    float gl, gr;                         /* constant-power stereo pan gains (mono-sum balanced) */
} stab_note_t;

typedef struct {                          /* a chord: its notes share stereo low-pass filters and the envelopes */
    stab_note_t nt[STAB_MAXN];
    uint8_t n, on;
    float vel;                            /* the filter envelope's: the chord's and its top note's, between */
    float wph;                            /* the wander's phase (turns) */
    bass_env_t amp, fenv;
    fx_svf_t flt, flt_r;
    uint32_t gate;                        /* samples till it releases (0: released or idle) */
    uint32_t age;
} stab_voice_t;

typedef struct {
    stab_sound_t p;
    stab_voice_t v[STAB_SLOTS];
    float lim, lg;                        /* the limiter: the level it follows, its gain */
    float hl, hr;                         /* (the last half-rate samples: the voices run at 22.05 kHz) */
    fx_svf_t notch, notch_r;
    fx_drive_t drv;
    float last_drive;
    fx_dc_t dc, dc_r;
    float air_l, air_r;                   /* 1-pole LP state for high-frequency air shelf before 2x upsampling */
    float ens_ph;                         /* stereo ensemble quadrature LFO phase (turns) */
    int16_t ens_l[STAB_ENS_N], ens_r[STAB_ENS_N];   /* stereo ensemble delay lines (Q1.14, 512 B total) */
    float nz, nzt, nzph;                  /* the noise: its value (smoothed), where it goes, its phase to the next */
    uint32_t rnd, age;
    float shown_notch, shown_cut;         /* (for a view: the notch's Hz now; the newest voice's cutoff) */
    float shown_amp;                      /* (the newest voice's level envelope now) */
    float lph, lv, lsm, spt;              /* the LFO: its phase (0..1), its value (random: held), smoothed; the clock's
                                           * samples a tick (it runs on between them, and stopped) */
    float shown_lfo, shown_lph;           /* (for a view: the LFO -1..1 and its phase now) */
    /* the sequencer */
    const stab_ev_t *line;
    uint8_t nline;
    int8_t key;                           /* the root's MIDI note for root 0 */
    int8_t up;                            /* semitones on every note (a variation's) */
    int32_t last16;
    int8_t last_ev;                       /* the event playing (-1: none) (a view's) */
    uint8_t ens_w;                        /* stereo ensemble ring buffer write index (0..127) */
    uint16_t ens_quiet;                   /* silent half-rate samples since last active voice (idle skip) */
    volatile float xoct;                  /* an outside LFO on the cutoff, octaves (0: none; Breakage LFO page, PADS) */
} stab_t;

void stab_init(stab_t *v);
void stab_line(stab_t *v, const stab_ev_t *ev, uint32_t n);
void stab_clock(stab_t *v, int32_t tick, float samples_per_tick);
void stab_chord(stab_t *v, const int8_t *notes, int n, float vel, uint32_t samples);
void stab_notes(const stab_t *v, const stab_ev_t *e, int8_t *notes);   /* an event's notes (STAB_CHORD[e->chord].n) */
void stab_block(stab_t *v, float *out, uint32_t n);
void stab_block_stereo(stab_t *v, float *out_l, float *out_r, uint32_t n);
/* a pattern's variation (1..STAB_NVARS; 0: as it is) into out (32 at most), in step order; its count */
#define STAB_NVARS 11
extern const char *const STAB_VAR_NAME[STAB_NVARS];
uint32_t stab_vary(const stab_ev_t *src, uint32_t n, int var, stab_ev_t *out);
