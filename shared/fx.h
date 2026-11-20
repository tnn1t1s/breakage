/* SPDX-License-Identifier: MPL-2.0 AND MIT */
/* fx: the small building blocks every app's sound shares (the bass voice, the FX, the master), one copy of each
 * instead of the several in app/ (three SVFs, five tanh drives, a dozen smoothers). Header only, all static inline:
 * include it anywhere in an app's unity build. Float, fastmath.h only (no libm), 44.1 kHz (FX_FS).
 *
 *   fx_smooth_t   a one-pole smoother for parameters set from the main loop (no zipper)
 *   fx_dc_t       a DC blocker
 *   fx_drive_t    tanh drive normalised so a full-scale input stays full scale: tanh(k x) / tanh(k)
 *                 (the bass voice's and master's)
 *   fx_svf_t      a 2-pole state-variable filter, low-pass, band-pass and high-pass at once, stable at any cutoff
 *                 and Q, cheap enough to retune every sample (an envelope or LFO on the cutoff)
 *   fx_q_db       Web Audio's resonance: a low-/high-pass biquad's Q is in dB; the SVF's Q is linear
 *
 * The SVF and its tan approximation are from Emilie Gillet's stmlib (dsp/filter.h: Svf, OnePole::tan
 * FREQUENCY_ACCURATE), ported to C. stmlib's licence, for those parts:
 *
 *   Copyright 2014 Emilie Gillet.
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 *   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 *   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
 *   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *   The above copyright notice and this permission notice shall be included in all copies or substantial portions
 *   of the Software.
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 *   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
 *   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *   DEALINGS IN THE SOFTWARE.
 *
 * Tested on the Mac: shared/test_fx.c. */
#pragma once
#include <stdint.h>
#include "fastmath.h"

#ifndef FX_FS
#define FX_FS 44100.0f                   /* the FM-1's rate; a test on the Mac may set another */
#endif

/* ---- smoothing: y moves toward the target with a time constant of ms */
typedef struct { float y, k; } fx_smooth_t;

static inline void fx_smooth_init(fx_smooth_t *s, float ms, float y0)
{
    s->y = y0;
    s->k = ms <= 0.0f ? 1.0f : 1.0f - fm_exp2f(-1442.695f / (ms * FX_FS));   /* 1 - e^(-1 / (tau fs)) */
}
static inline float fx_smooth(fx_smooth_t *s, float target)
{
    s->y = fm_flush(s->y + (target - s->y) * s->k);
    return s->y;
}

/* ---- DC blocker: a zero at DC, a pole just inside (about 5 Hz) */
typedef struct { float x1, y1; } fx_dc_t;

static inline float fx_dc(fx_dc_t *d, float x)
{
    float y = x - d->x1 + 0.9993f * d->y1;
    d->x1 = x;
    d->y1 = fm_flush(y);
    return y;
}

/* ---- drive: tanh(k x) / tanh(k), k >= 1 (1: almost clean) */
typedef struct { float k, norm; } fx_drive_t;

static inline void fx_drive_set(fx_drive_t *d, float k)
{
    d->k = fm_maxf(k, 0.01f);
    d->norm = 1.0f / fm_tanhf(d->k);
}
static inline float fx_drive(const fx_drive_t *d, float x) { return fm_tanhf(d->k * x) * d->norm; }

/* ---- the state-variable filter (stmlib's Svf: trapezoidal, zero-delay feedback). The same response as a
 * Web Audio / RBJ biquad of the same cutoff and linear Q (both are the bilinear transform of the analog 2-pole). */
typedef struct { float g, r, h, s1, s2; } fx_svf_t;

/* tan(pi f) for f = cutoff / fs: below f 0.2 (8.8 kHz) stmlib's FREQUENCY_ACCURATE polynomial (no divide; relative
 * error under 5e-4 there, measured), above it fastmath's tan (the polynomial is 1 % off at 13 kHz, 33 % at 20) */
static inline float fx_tan_pi(float f)
{
    if (f >= 0.2f) return fm_tanf(3.14159265f * f);
    const float a = 3.333314036e-01f * 31.00627668f, b = 1.333923995e-01f * 306.0196848f,
                c = 5.33740603e-02f * 3020.293228f, d = 2.900525e-03f * 29809.09933f,
                e = 9.5168091e-03f * 294204.018f;
    float f2 = f * f;
    return f * (3.14159265f + f2 * (a + f2 * (b + f2 * (c + f2 * (d + f2 * e)))));
}

/* the cutoff in Hz (clamped to 10 Hz .. 0.45 fs) and Q (linear, 0.5 .. 40), or precomputed r = 1 / Q */
static inline void fx_svf_set_r(fx_svf_t *s, float hz, float r)
{
    float f = fm_clampf(hz, 10.0f, 0.45f * FX_FS) * (1.0f / FX_FS);
    float g = fx_tan_pi(f);
    s->g = g;
    s->r = r;
    s->h = 1.0f / (1.0f + r * g + g * g);
}
static inline void fx_svf_set(fx_svf_t *s, float hz, float q)
{
    fx_svf_set_r(s, hz, 1.0f / fm_clampf(q, 0.5f, 40.0f));
}
static inline void fx_svf_reset(fx_svf_t *s) { s->s1 = s->s2 = 0.0f; }

/* one sample in; the three outputs (any may be 0) */
static inline void fx_svf_tick(fx_svf_t *s, float in, float *lp, float *bp, float *hp)
{
    float h = (in - s->r * s->s1 - s->g * s->s1 - s->s2) * s->h;
    float b = s->g * h + s->s1;
    float l;
    s->s1 = fm_flush(s->g * h + b);
    l = s->g * b + s->s2;
    s->s2 = fm_flush(s->g * b + l);
    if (lp) *lp = l;
    if (bp) *bp = b;
    if (hp) *hp = h;
}
static inline float fx_svf_lp(fx_svf_t *s, float in) { float l; fx_svf_tick(s, in, &l, 0, 0); return l; }
static inline float fx_svf_bp(fx_svf_t *s, float in) { float b; fx_svf_tick(s, in, 0, &b, 0); return b; }
static inline float fx_svf_hp(fx_svf_t *s, float in) { float h; fx_svf_tick(s, in, 0, 0, &h); return h; }

/* Web Audio's low-/high-pass Q is a resonance in dB; the linear Q that gives it: 10^(dB / 20) */
static inline float fx_q_db(float db) { return fm_db2lin(db); }
