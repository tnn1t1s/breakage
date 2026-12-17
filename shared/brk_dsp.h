/* SPDX-License-Identifier: MPL-2.0 */
/* Hot Break 1 / Break 2 DSP compiled at -O2 (included by app/dsp_o2.c):
 * the Akai S950 voice (a 12-bit DAC hold, area-averaged, into a 2-pole Butterworth low-pass at 0.4x the playback
 * rate, brk_s9_set), a Catmull-Rom cubic resampler,
 * full 16-sample Break 1 & Break 2 chunk renderers, and register-local 2-pole SVF HPF/LPF filters. */
#pragma once
#include <stdint.h>
#include "fx.h"

#define BK_RATE 22050.0f                          /* the breaks' sample rate (each is one bar at 170 BPM) */

typedef struct { uint8_t *lo, *hi; uint32_t split; } brkbuf_t;
static inline uint8_t bget(const brkbuf_t *b, uint32_t i) { return i < b->split ? b->lo[i] : b->hi[i - b->split]; }
static inline void bset(const brkbuf_t *b, uint32_t i, uint8_t v) { if (i < b->split) b->lo[i] = v; else b->hi[i - b->split] = v; }

typedef struct { float b0, b1, b2, a1, a2; } s9_bq_t;
typedef struct {
    s9_bq_t c;
    float z0, z1;
    float fc;
} s9_state_t;

typedef struct {
    uint8_t ksl[16], kjp[16], kjn[16];
    uint8_t has_korder;
    uint8_t has_gl;                               /* the steps' own gate and level (STEPS' K3, K4), any set */
    float kgate[16], klev[16];                    /* each step's: how much of it plays (0..1], its gain */
} brk_slices_t;

typedef struct {
    const brkbuf_t *bb;
    const int16_t *ulaw;
    const float *bp_r;                            /* 49-entry 2^(st/12), st -24..+24 */
    const brk_slices_t *sl;                       /* precomputed 16-slice order & neighbor-join flags */
    const int8_t *bp_st0, *bp_st1;                /* 16-entry pitch steps for bar 0 & bar 1 (NULL if !b1_any) */
    int32_t bp_bar0, bp_bar1, b1_pitch;
    uint32_t N, L;
    float inv_L, tps, slice_scale, nudge_t;
    float xf, inv_xf, fin, inv_fin;
    float tg, inv_tail;
    uint8_t fit_slice, b1_any, bp_tail, s9_on, active;
} brk_b1_cfg_t;

typedef struct {
    const brkbuf_t *bb;
    const int16_t *ulaw;
    const brk_slices_t *sl;                       /* precomputed 16-slice order & neighbor-join flags */
    uint32_t N, L;
    float inv_L, slice_scale, nudge_t, ratio;
    float xf, inv_xf, fin, inv_fin;
    float tg, inv_tail;
    int32_t pitch;
    uint8_t fit_slice, active;
} brk_b2_cfg_t;

/* Unified drum-keyed sidechain ducking & transient softener (KICK>BASS, HITS>BASS, SPLIT>BASS, KICK>ALL, BEAT+SOFT):
 * Break 1's kick (~110 Hz 2-pole) and snare (1.5 .. 5 kHz), each with its own adaptive floor and peak */
enum { DUCK_HITS, DUCK_SPLIT, DUCK_ALL, DUCK_NONE };
typedef struct {
    int mode;                                     /* DUCK_HITS: whole bass; DUCK_SPLIT: kick sub / snare tops;
                                                   * DUCK_ALL: kick ducks bass+pads; DUCK_NONE: softener alone */
    float max_db, snare, a_rel;                   /* PUMP's depth, snare share (0..1), precomputed release coeff */
    float split_k;                                /* the crossover's one-pole k (only computed in DUCK_SPLIT) */
    float soft_db;                                /* the softener's most (0 off) */
} brk_duck_cfg_t;
typedef struct {
    float klp1, klp2, kenv, kfl, kpk;             /* the kick's detector */
    float sh1, sh2, slp, senv, sfl, spk;          /* the snare's */
    float zl, zr;                                 /* the split's low-passes */
    float bf, bs, hit;                            /* the softener: the bass's fast and slow envelopes, a hit's window */
    float gk, gs, dk, ds;                         /* the gains (below / above the split; alike when not split), steps */
    float db_view;                                /* the deepest duck lately, for the meter */
} brk_drum_sc_t;

void brk_prep_slices(brk_slices_t *s, const uint8_t *korder);
void brk_prep_steps(brk_slices_t *s, const uint8_t *gl);  /* gl: 16 x (gate cut << 4 | level cut), 0..7 each (0: none) */
void brk_s9_set(s9_state_t *s9, float rate_hz);
void brk_render_b1(const brk_b1_cfg_t *c, s9_state_t *s9, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0);
void brk_render_b2(const brk_b2_cfg_t *c, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0);
void brk_svf_hp(fx_svf_t *f, float *buf, uint32_t km);
void brk_svf_lp(fx_svf_t *f, float *buf, uint32_t km);
void brk_drum_reset(brk_drum_sc_t *sc);
void brk_drum_duck(brk_drum_sc_t *sc, const brk_duck_cfg_t *c, const float *brk, float inv_in,
                   const float *bass_l, const float *bass_r, const float *pad_l, const float *pad_r,
                   float *out_l, float *out_r, uint32_t n);

/* Sub-block mixing, metering, send-matrix, stereo panning, and DAC output helpers compiled at -O2 */
void brk_zero(float *buf, uint32_t n);
void brk_zero2(float *a, float *b, uint32_t n);
void brk_scale(float *buf, float g, uint32_t n);
void brk_peak2(const float *a, const float *b, uint32_t n, float *pka, float *pkb);
float brk_scale_bass(float *l, float *r, const float *bon, const float *mg, float bgain, uint32_t n, float pk);
void brk_accum_send(float *dst, const float *brk, const float *brk2,
                    const float *bass_l, const float *bass_r, const float *sfx,
                    const float *pad_l, const float *pad_r,
                    float sb, float sb2, float sba, float sh, float sp, uint32_t n);
void brk_pan_breaks(float *pl, float *pr, const float *brk, const float *brk2,
                    float b1_pl, float b1_pr, float b2_pl, float b2_pr, uint32_t n);
float brk_mix_hits_breaks(float *pl, float *pr, const float *brk, const float *brk2,
                          float mix_in, float b1_pl, float b1_pr, float b2_pl, float b2_pr, uint32_t n, float pk);
float brk_add_ret(float *pl, float *pr, const float *rl_in, const float *rr_in, float mix_in, uint32_t n, float pk);
void brk_out_dac(int32_t *lr, const float *l, const float *r, uint32_t n,
                 float *gain_now, float gain, float *pkl, float *pkr);
