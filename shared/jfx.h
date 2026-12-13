/* SPDX-License-Identifier: MPL-2.0 */
/* jfx: jungle FX made, not sampled, after "Make your own jungle FX" (Attack Magazine: the "Wheel Up" siren built in a
 * synth): one oscillator that goes from triangle through saw to pulse, its pitch moved by an LFO that restarts with
 * each note (a square lo-hi: the siren) and by a sweep over the note (lasers fall, risers climb); tape hiss and vinyl
 * crackle under it; a vintage low-pass (it follows the sweep, and an envelope of its own); two-stage tube drive; a tilt
 * EQ. The app gives it a channel of its own after it (a delay with feedback, a reverb, a compressor: jfx_comp).
 *
 * And its sequencer: a pattern of notes on 32 16ths (two bars), each a step, a length, a pitch and a velocity, played
 * from the clock (shared/stab.c's way); and the patterns' variations (jfx_vary).
 *
 *   jfx_init(&v)                   once
 *   v.p = sound                    the sound (the render reads it every 16 samples)
 *   jfx_line(&v, ev, n)            the pattern (from the render, between blocks)
 *   jfx_clock(&v, tick, spt)       every sample, from the render (tick -1: stopped, released)
 *   jfx_note(&v, semis, vel, samples)   a note now, held that long
 *   jfx_block(&v, out, n)          n samples into out (written), about -1..1 (n even: it runs at 22.05 kHz)
 *
 * Needs, before it in the unity build: fastmath.h, fx.h, bass.c (b_mtof). Float, no libm, no malloc, C99. */
#pragma once
#include <stdint.h>
#include "fx.h"

enum { JFX_SQR, JFX_SINE, JFX_TRI, JFX_SAWUP, JFX_SAWDN, JFX_RAND, JFX_NWAVE };   /* the LFO's: all 0..1 (lo-hi) */
extern const char *const JFX_WAVE_S[JFX_NWAVE];

typedef struct {
    float shape;                          /* 0 triangle .. 1 saw .. 2 pulse */
    float tune;                           /* semitones from the key's note */
    float noise, crackle;                 /* 0..1: the oscillator against tape hiss (1: hiss only); crackle on top */
    uint8_t wave;                         /* JFX_*: the LFO's shape */
    float rate, depth;                    /* the LFO: Hz; semitones (up from the note: lo-hi) */
    float sweep;                          /* semitones over the note: + climbs to its pitch from under, - falls from over */
    float cut, q;                         /* the low-pass: Hz (it follows the sweep), Q */
    float drive, tilt;                    /* the tube 1..10; the tilt -1 dark .. +1 bright */
    float att, rel;                       /* the level: ms */
    float fenv, fdec;                     /* the low-pass's envelope: octaves up, its decay ms */
} jfx_sound_t;

typedef struct { uint8_t step, len; int8_t note; uint8_t vel; } jfx_ev_t;   /* a pattern's note */

typedef struct {
    jfx_sound_t p;
    float ph, lph, lv, lsm;               /* the oscillator's phase; the LFO's phase, its value (random: held), smoothed */
    float amp, fe;                        /* the level, the filter's envelope */
    float vel, note, inv_len;             /* the note playing (semitones from the key); 1 / len */
    uint32_t gate, held, len;             /* samples till it lets go; since it began; its length */
    uint8_t on;
    fx_svf_t flt;
    float hp1, lp1, ck, tl;               /* the hiss's band; the crackle's click; the tilt's split */
    float d1, hl;                         /* the drive's DC; the last half-rate sample */
    float c_drive, c_att, c_rel, c_fdec, c_q;
    float c_kn, c_kb, c_att_r, c_rk, c_fk, c_inv_q;
    uint32_t rnd;
    float shown_pitch, shown_cut, shown_amp;   /* (for a view: semitones off the note now, the cutoff, the level) */
    /* the sequencer */
    const jfx_ev_t *line;
    uint8_t nline;
    int8_t key;                           /* the note for 0 (MIDI) */
    int8_t up;                            /* semitones on every note (a variation's) */
    int8_t flip;                          /* the sweep the other way (a variation's) */
    int32_t last16;
    int8_t last_ev;                       /* the note playing (-1: none) */
} jfx_t;

void jfx_init(jfx_t *v);
void jfx_line(jfx_t *v, const jfx_ev_t *ev, uint32_t n);
void jfx_clock(jfx_t *v, int32_t tick, float samples_per_tick);
void jfx_note(jfx_t *v, float semis, float vel, uint32_t samples);
void jfx_block(jfx_t *v, float *out, uint32_t n);
/* the pitch off the note (semitones) at t (0..1 of the note's length) and the LFO at lfo (0..1 its cycle): the views' */
float jfx_sweep_at(const jfx_sound_t *p, float t, int flip);
float jfx_lfo_at(int wave, float ph);

/* a pattern's variation (1..JFX_NVARS; 0 as it is) into out (32 at most), in step order; its count. Some are not of
 * the notes: up, down (jfx_t.up), flip (jfx_t.flip), throw (the app's: its delay up) */
#define JFX_NVARS 11
enum { JV_OFFBEAT = 1, JV_PUSH, JV_HALF, JV_DOUBLE, JV_SHORT, JV_LONG, JV_UP, JV_DOWN, JV_FLIP, JV_STUTTER, JV_THROW };
extern const char *const JFX_VAR_NAME[JFX_NVARS];
uint32_t jfx_vary(const jfx_ev_t *src, uint32_t n, int var, jfx_ev_t *out);

/* the channel's compressor: stereo, linked; its make-up its own (half what it takes at 0 dB) */
typedef struct {
    float thr, ratio, att, rel;           /* dB, :1, ms, ms */
    float env, g, gr;                     /* the level it follows; the gain now; its reduction, dB (a view's) */
    float c_thr, c_ratio, c_att, c_rel;
    float c_ka, c_kr, c_slope, c_mk, c_g_mk;
} jfx_comp_t;
void jfx_comp_init(jfx_comp_t *c);
void jfx_comp(jfx_comp_t *c, float *l, float *r, uint32_t n);
