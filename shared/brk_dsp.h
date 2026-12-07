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
    const brkbuf_t *bb;
    const int16_t *ulaw;
    const float *bp_r;                            /* 49-entry 2^(st/12), st -24..+24 */
    const uint8_t *korder;                        /* 16-entry slice order (NULL = identity 0..15) */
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
    const uint8_t *korder;                        /* 16-entry slice order (NULL = identity 0..15) */
    uint32_t N, L;
    float inv_L, slice_scale, nudge_t, ratio;
    float xf, inv_xf, fin, inv_fin;
    float tg, inv_tail;
    int32_t pitch;
    uint8_t fit_slice, active;
} brk_b2_cfg_t;

typedef struct {
    float lp1, lp2;                               /* 2-pole ~110 Hz LP kick detector on Break 1 */
    float env;                                    /* rectified fast kick envelope */
    float fl;                                     /* ~230 ms slow low-end rumble floor tracker */
    float pk;                                     /* ~1.5 s adaptive kick peak reference (min 0.06) */
    float g;                                      /* smoothed linear duck gain (1.0 = unducked) */
    float db_view;                                /* live peak ducking in dB for MASTER meter */
} brk_kick_sc_t;

void brk_s9_set(s9_state_t *s9, float rate_hz);
void brk_render_b1(const brk_b1_cfg_t *c, s9_state_t *s9, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0);
void brk_render_b2(const brk_b2_cfg_t *c, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0);
void brk_svf_hp(fx_svf_t *f, float *buf, uint32_t km);
void brk_svf_lp(fx_svf_t *f, float *buf, uint32_t km);
void brk_kick_duck(brk_kick_sc_t *sc, const float *brk, float inv_in,
                   float *l, float *r, uint32_t n, float max_db, float rel_ms);
