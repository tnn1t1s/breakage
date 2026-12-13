/* SPDX-License-Identifier: MPL-2.0 */
/* bass: the bass track's voice and its 2-bar sequencer, matching Tone.js voice behaviour:
 *   osc (sine / saw / square; fat: N detuned copies; fm: 2-operator FM, a square modulator) -> high-pass
 *   -> filter (low-pass or band-pass: cutoff + envelope, times an outside factor: Breakage's LFO 1 and 2) -> drive (tanh)
 *   ; + a clean sine sub ; -> amp envelope -> level
 *
 * Tone's own behaviour is kept where it shapes the sound: envelopes attack linearly from where they are and decay or
 * release as Tone's "exponential" (an approach with time constant ln(t + 1) / ln(200) s, then a straight line over
 * the last 10 %); a fat stack's copies use RMS-calibrated scaling (~0.82 / sqrt(N)), spread evenly over the detune;
 * glide is an approach with time constant glide / 2; a low-pass's Q is in dB (Web Audio's), a band-pass's linear.
 *
 * The sound's own LFO (lfo, ldepth, l, h, s) no longer plays (issue #17): the fields stay, so saved sounds still parse,
 * and the threecycle helpers below (lens, stage_at, lfo_shape) serve Breakage's global LFOs, which read the clock.
 *
 *   bass_init(&v)                               once
 *   bass_set(&v, &sound)                        a sound's settings (from the main loop: a copy taken at the next note)
 *   bass_clock(&v, tick, frac, samples_per_tick) each sample, before bass_tick: the sequencer;
 *                                               tick < 0: stopped (the note in progress is released)
 *   bass_tick(&v) -> float                      one sample, about -1..1 (the level setting included)
 *   bass_line(&v, notes, n)                     the pattern to play: n notes {step 0..31, length in 16ths, MIDI note}
 *   bass_note(&v, midi, samples)                a note now, outside the pattern (auditioning)
 *   bass_live(&v, &sound)                       a knob's turn: the continuous settings (cutoff, Q, envelope amount and
 *                                               decay, drive, sub, glide, release) at once, mid-note
 *
 * Float, fastmath.h and fx.h only. */
#pragma once
#include <stdint.h>
#include "fx.h"

enum { BASS_SINE, BASS_SAW, BASS_SQUARE, BASS_FATSAW, BASS_FATSQUARE, BASS_FMSINE, BASS_FMSQUARE };
enum { BASS_LP, BASS_BP };
/* the LFO: off, a rate (2m 1m 2n 4n 8n 8t 16n 16t 32n), or threecycle (stages s1..s3 in 16ths) or threecycle over
 * a span (the stages stretched in proportion to fill 2, 4, 8, 16 or 32 bars). Appended after the spans: two slower
 * rates (4m, 8m) for the threecycle's stages only (l[]); a sound's own single-rate lfo stays BASS_2M..BASS_32N */
enum { BASS_LFO_OFF, BASS_2M, BASS_1M, BASS_2N, BASS_4N, BASS_8N, BASS_8T, BASS_16N, BASS_16T, BASS_32N,
       BASS_THREE, BASS_THREE_2BAR, BASS_THREE_4BAR, BASS_THREE_8BAR, BASS_THREE_16BAR, BASS_THREE_32BAR,
       BASS_4M, BASS_8M, BASS_NLFO };
#define BASS_IS_THREE(x) ((x) >= BASS_THREE && (x) <= BASS_THREE_32BAR)
#define BASS_IS_RATE(x) (((x) >= BASS_2M && (x) <= BASS_32N) || (x) == BASS_4M || (x) == BASS_8M)
enum { BASS_W_SINE, BASS_W_TRI, BASS_W_SQUARE, BASS_W_SAWUP, BASS_W_SAWDOWN, BASS_W_FLAT };   /* FLAT: the stage holds (adds nothing) */

typedef struct {
    uint8_t osc, count;                   /* count: the fat stack's copies, 1..8 */
    float spread;                         /* cents, the whole stack */
    float harm, index, ienv, idec;        /* FM: ratio, index, index added at a note and its decay (ms) */
    float pamt, pdec, glide, sub;         /* pitch envelope (semitones, ms), glide (ms), the sine sub's level 0..1 */
    float hp;                             /* high-pass, Hz */
    uint8_t ftype;
    float cut, q;                         /* cutoff Hz; Q (dB for low-pass, linear for band-pass: Web Audio's) */
    float eamt, eatt, edec, esus;         /* filter envelope: Hz, ms, ms, 0..1 */
    uint8_t lfo;                          /* (the sound's own LFO: kept in the format, not played since #17; the */
    float ldepth;                         /*  global LFOs use the same lfo, l, h, s for their threecycles) */
    uint8_t l[3], h[3], s[3];             /* threecycle: each stage's rate (BASS_2M..BASS_32N), shape, 16ths */
    float drive, att, rel, gap, level;    /* drive 1..10; amp attack, release ms; the gap before a retrigger ms; dB */
} bass_sound_t;

typedef struct { uint8_t step, len, note; } bass_note_t;
typedef struct { uint8_t lfo, l[3], h[3], s[3]; } lfo_cyc_t;   /* a threecycle (Breakage's LFO 1 / 2): its span (lfo),
                                                               * each stage's rate, shape and length in 16ths */

typedef struct {                          /* an envelope, Tone's way */
    float v, to, k, k16, t, dur, rate;    /* the value; an approach's target, coefficient (1 & 16 samples), samples in, length */
    float sus, dec;                       /* the decay after the attack: to sus over dec seconds (dec 0: none) */
    uint8_t seg;                          /* 0 hold, 1 attack, 2 approach, 3 its straight last 10 % */
} bass_env_t;

#define BASS_FAT 8
typedef struct {
    bass_sound_t p, next;
    volatile uint8_t pending;
    float ph[BASS_FAT], mph, sph;         /* oscillator phases (turns): the stack, the FM modulator, the sub */
    float f, ftarget, ftc;                /* the pitch now, where it goes, its time constant (samples) */
    float mi, mitarget, mitc;             /* the FM index */
    float detune[BASS_FAT], fatgain;
    fx_svf_t hpf, flt;
    fx_drive_t drv;
    fx_dc_t dc;                           /* DC blocker after asymmetric Mackie-style drive */
    float drv_bias, drv_bias0;            /* cached drive asymmetry bias and tanh(bias) zero offset */
    float flt_s1, flt_s2;                 /* side-channel SVF integrator states (shares flt g/r/h) */
    float shp_lp1, shp_lp2;               /* side-channel 1-pole HPF states (keeps < 140/160 Hz mono) */
    float ap1, ap2;                       /* 2-stage allpass states for FM/neuro stereo width */
    bass_env_t fenv, amp;
    float gain;                           /* the level, linear */
    float qlin, inv_q;                    /* the filter's Q (linear) and cached 1 / clamp(Q, 0.5, 40) */
    float c_drive, c_q;                   /* cached drive & Q (updated atomically in audio thread) */
    uint8_t c_ftype;
    float tc1ms;
    float xmul;                           /* the outside LFOs' factor on the cutoff (1: none; Breakage's LFO 1 + 2) */
    /* the sequencer */
    const bass_note_t *line;
    volatile uint8_t nline;
    volatile int8_t shift;                /* semitones on the line's notes (an octave key: 0 none) */
    int32_t last16;                       /* the 16th last played (-1: none yet) */
    uint32_t off_at, now, last_end;       /* samples: the release of the note playing, the time, its end */
    uint8_t playing, has_last;
    volatile float shown_cut;             /* live modulated cutoff Hz (for UI visualizers) */
} bass_t;

extern const float B_PERIOD[BASS_NLFO];
extern const float B_INV_PERIOD[BASS_NLFO];
float b_mtof(float m);
void env_attack(bass_env_t *e, float att_s, float sus, float dec_s);
void env_release(bass_env_t *e, float rel_s);
float env_tick(bass_env_t *e);
float env_advance(bass_env_t *e, uint32_t n);
float lfo_shape(int h, float f, float depth);
void lens(const lfo_cyc_t *p, int L[3]);
int stage_at(const lfo_cyc_t *p, int32_t s16);

void bass_init(bass_t *v);
void bass_set(bass_t *v, const bass_sound_t *s);
void bass_line(bass_t *v, const bass_note_t *notes, uint32_t n);
void bass_clock(bass_t *v, int32_t tick, float frac, float samples_per_tick);
void bass_note(bass_t *v, int midi, uint32_t samples);
float bass_tick(bass_t *v);
void bass_block(bass_t *v, float *out, uint32_t n);
void bass_block_stereo(bass_t *v, float *out_l, float *out_r, uint32_t n);
void bass_live(bass_t *v, const bass_sound_t *s);
