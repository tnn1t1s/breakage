/* SPDX-License-Identifier: MPL-2.0 */
/* Hot Break 1 / Break 2 DSP compiled at -O2 via app/dsp_o2.c. */
#include "brk_dsp.h"

/* 44.1 kHz Akai S950 voice (22.05 kHz break is already 2x oversampled at 44.1 kHz):
 * 12-bit DAC area-averaged ZOH + 2-pole Butterworth tracking LP at 0.4 * playback rate. */
void brk_prep_slices(brk_slices_t *s, const uint8_t *korder)
{
    uint32_t jj;
    if (korder) {
        s->has_korder = 1u;
        for (jj = 0; jj < 16u; jj++) s->ksl[jj] = korder[jj];
        for (jj = 0; jj < 16u; jj++) {
            s->kjp[jj] = (uint8_t)(jj == 0u ? (s->ksl[0] == 0u && s->ksl[15] == 15u) : (s->ksl[jj] == s->ksl[jj - 1u] + 1u));
            s->kjn[jj] = (uint8_t)(jj == 15u ? (s->ksl[15] == 15u && s->ksl[0] == 0u) : (s->ksl[jj + 1u] == s->ksl[jj] + 1u));
        }
    } else {
        s->has_korder = 0u;
        for (jj = 0; jj < 16u; jj++) s->ksl[jj] = (uint8_t)jj, s->kjp[jj] = 1u, s->kjn[jj] = 1u;
    }
}

/* the steps' gate (cut 0..7: all, 7/8 .. 1/8 of the step) and level (cut 0..7: 0, -2 .. -22 dB) */
void brk_prep_steps(brk_slices_t *s, const uint8_t *gl)
{
    static const float LEV[8] = {1.0f, 0.794f, 0.631f, 0.501f, 0.355f, 0.251f, 0.158f, 0.0794f};
    uint32_t k;
    s->has_gl = 0u;
    for (k = 0; k < 16u; k++) {
        uint32_t g = gl ? (gl[k] >> 4) & 7u : 0u, l = gl ? gl[k] & 7u : 0u;
        s->kgate[k] = (float)(8u - g) * 0.125f;
        s->klev[k] = LEV[l];
        s->has_gl |= (uint8_t)(g | l);
    }
}
#define STEP_FADE 0.04f                           /* a gate's close: this much of a step (about 3.5 ms at 170) */
static inline float brk_step_gain(const brk_slices_t *s, float q)   /* a step's gate and level at q (16ths in) */
{
    uint32_t k = (uint32_t)q;
    float u, gf, g;
    if (k > 15u) k = 15u;
    u = q - (float)k, gf = s->kgate[k], g = s->klev[k];
    if (gf < 1.0f) {
        if (u >= gf) return 0.0f;
        if (u > gf - STEP_FADE) g *= (gf - u) * (1.0f / STEP_FADE);
    }
    return g;
}

void brk_s9_set(s9_state_t *s9, float rate_hz)
{
    float fc = fm_clampf(0.4f * rate_hz, 200.0f, 16000.0f), k, k2, n, d = fc - s9->fc;
    if (s9->fc > 0.0f && (d < 0.0f ? -d : d) < 0.002f * s9->fc)
        return;
    s9->fc = fc;
    k = fx_tan_pi(fc * (1.0f / FX_FS));
    k2 = k * k;
    n = 1.0f / (1.0f + 1.41421356f * k + k2);
    s9->c.b0 = k2 * n;
    s9->c.b1 = 2.0f * k2 * n;
    s9->c.b2 = k2 * n;
    s9->c.a1 = 2.0f * (k2 - 1.0f) * n;
    s9->c.a2 = (1.0f - 1.41421356f * k + k2) * n;
}

static inline __attribute__((always_inline)) float s9_held_fast(const brkbuf_t *b, const int16_t *ulaw,
                                                                uint32_t n, uint32_t i)
{
    if (i >= n) {
        i -= n;
        if (i >= n)
            i %= n;
    }
    return (float)(ulaw[bget(b, i)] & ~15);
}

static inline __attribute__((always_inline)) float s9_area_fast(const brkbuf_t *b, const int16_t *ulaw,
                                                                uint32_t n, float u0, float u1, float inv_du)
{
    uint32_t i0 = (uint32_t)u0;
    uint32_t i1 = (uint32_t)u1;
    if (i0 == i1)
        return s9_held_fast(b, ulaw, n, i0);
    if (i1 == i0 + 1u) {
        float e = (float)i1;
        float h0 = s9_held_fast(b, ulaw, n, i0);
        float h1 = s9_held_fast(b, ulaw, n, i1);
        return ((e - u0) * h0 + (u1 - e) * h1) * inv_du;
    }
    {
        uint32_t i = i0;
        float acc = 0.0f, u = u0;
        while (u < u1) {
            float e = (float)(i + 1u), hi = e < u1 ? e : u1;
            acc += (hi - u) * s9_held_fast(b, ulaw, n, i);
            u = hi;
            i++;
        }
        return acc * inv_du;
    }
}

static inline __attribute__((always_inline)) float sample_at_fast(const brkbuf_t *b, const int16_t *ulaw,
                                                                  uint32_t n, float x)
{
    uint32_t i = (uint32_t)x, im, ip1, ip2;
    float f = x - (float)i, y0, y1, y2, y3, c0, c1, c2, c3;
    if (i >= n) {
        i -= n;
        if (i >= n)
            i %= n;
    }
    im = i ? i - 1u : n - 1u;
    ip1 = i + 1u < n ? i + 1u : 0u;
    ip2 = ip1 + 1u < n ? ip1 + 1u : 0u;
    y0 = ulaw[bget(b, im)];
    y1 = ulaw[bget(b, i)];
    y2 = ulaw[bget(b, ip1)];
    y3 = ulaw[bget(b, ip2)];
    c0 = y1;
    c1 = 0.5f * (y2 - y0);
    c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return (((c3 * f + c2) * f + c1) * f + c0) * (1.0f / 32768.0f);
}

static inline __attribute__((always_inline)) float sample_lin_fast(const brkbuf_t *b, const int16_t *ulaw,
                                                                   uint32_t n, float x)
{
    uint32_t i = (uint32_t)x, ip1;
    float f = x - (float)i, y0, y1;
    if (i >= n) {
        i -= n;
        if (i >= n)
            i %= n;
    }
    ip1 = i + 1u < n ? i + 1u : 0u;
    y0 = ulaw[bget(b, i)];
    y1 = ulaw[bget(b, ip1)];
    return (y0 + f * (y1 - y0)) * (1.0f / 32768.0f);
}

static void s9_run_block(s9_state_t *s9, const float *in, const float *gain_buf, float *out, uint32_t km)
{
    uint32_t jj;
    float b0, b1, b2, a1, a2, z0, z1;
    if (s9->fc <= 0.0f)
        brk_s9_set(s9, BK_RATE);
    b0 = s9->c.b0; b1 = s9->c.b1; b2 = s9->c.b2; a1 = s9->c.a1; a2 = s9->c.a2;
    z0 = s9->z0; z1 = s9->z1;
    for (jj = 0; jj < km; jj++) {
        float x = in[jj];
        float y = b0 * x + z0;
        z0 = b1 * x - a1 * y + z1;
        z1 = b2 * x - a2 * y;
        out[jj] = y * gain_buf[jj];
    }
    s9->z0 = fm_flush(z0);
    s9->z1 = fm_flush(z1);
}

static inline float b1_ratio(const brk_b1_cfg_t *c, int32_t bi, uint32_t kk)
{
    int32_t st = (bi ? c->bp_st1[kk & 15u] + c->bp_bar1 : c->bp_st0[kk & 15u] + c->bp_bar0) + c->b1_pitch;
    if (st < -24) st = -24;
    else if (st > 24) st = 24;
    return c->bp_r[st + 24];
}

void brk_render_b1(const brk_b1_cfg_t *c, s9_state_t *s9, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0)
{
    const brkbuf_t *bb = c->bb;
    const int16_t *ulaw = c->ulaw;
    const brk_slices_t *sl = c->sl;
    const uint8_t *ksl = sl->ksl, *kjp = sl->kjp, *kjn = sl->kjn;
    const uint32_t N = c->N, L = c->L;
    const float inv_L = c->inv_L, fN = (float)N, len = fN * (1.0f / 16.0f);
    const float x_scale = inv_L * fN, q_scale = 16.0f * inv_L;
    const float dvar = c->tps * x_scale;
    const float dsl_base = c->tps * c->slice_scale;
    const float step_len = (float)L * (1.0f / 16.0f) * c->slice_scale;
    const float inv_dvar = dvar > 2e-6f ? 1.0f / dvar : 0.0f;
    const float inv_dsl = dsl_base > 2e-6f ? 1.0f / dsl_base : 0.0f;
    float s9_buf[16];
    uint32_t jj, tk_mod = 0, cur_key = 0xFFFFFFFFu;
    float r_c = 1.0f, d_c = c->fit_slice ? dsl_base : dvar, inv_d_c = c->fit_slice ? inv_dsl : inv_dvar;
    int jn_c = 1, jp_c = 1;
    int32_t last_tk = -2, bi_bar = 0, bi = 0;
    int s9_has_sig = 0;

    if (!c->active) {
        if (phase0 && tk_buf[0] < 0)
            *phase0 = -1.0f;
        if (c->s9_on && (fm_fabsf(s9->z0) + fm_fabsf(s9->z1) > 1e-7f)) {
            for (jj = 0; jj < km; jj++) s9_buf[jj] = 0.0f;
            s9_run_block(s9, s9_buf, gain_buf, out, km);
        } else {
            for (jj = 0; jj < km; jj++) out[jj] = 0.0f;
        }
        return;
    }

    if (c->s9_on && !c->b1_any)
        brk_s9_set(s9, d_c * FX_FS);

    for (jj = 0; jj < km; jj++) {
        int32_t tk = tk_buf[jj];
        float p, q1, g_t1 = 1.0f, s = 0.0f;
        if (tk != last_tk) {
            if (last_tk >= 0 && tk == last_tk + 1) {
                if (++tk_mod >= L) tk_mod = 0u;
                if (c->b1_any && tk == (bi_bar + 1) * 96) { bi_bar++; bi = bi_bar & 1; }
            } else if (tk >= 0) {
                tk_mod = (uint32_t)tk % L;
                if (c->b1_any) { bi_bar = tk / 96; bi = bi_bar & 1; }
            } else {
                tk_mod = 0u; bi_bar = 0; bi = 0;
            }
            last_tk = tk;
        }
        p = (float)tk_mod + f_buf[jj] + c->nudge_t;
        if (p < 0.0f) p += (float)L;
        else if (p >= (float)L) p -= (float)L;
        if (jj == 0u && phase0)
            *phase0 = tk >= 0 ? p * inv_L : -1.0f;
        q1 = p * q_scale;
        if (c->inv_tail > 0.0f) {
            float u1 = q1 - (float)((uint32_t)q1);
            if (u1 >= c->tg) g_t1 = 0.0f;
            else if (u1 > 0.15f * c->tg) g_t1 = (c->tg - u1) * c->inv_tail;
        }
        if (sl->has_gl)
            g_t1 *= brk_step_gain(sl, q1);
        if (g_t1 > 0.0f) {
            if (!c->fit_slice && !sl->has_korder && !c->b1_any) {
                float x = p * x_scale, g = g_t1;
                if (x > fN - c->xf && c->xf > 0.0f) g *= (fN - x) * c->inv_xf;
                if (x < c->fin) g *= x * c->inv_fin;
                if (c->s9_on) {
                    s = s9_area_fast(bb, ulaw, N, x, x + dvar, inv_dvar) * (g * (1.0f / 32768.0f));
                    s9_has_sig = 1;
                } else {
                    s = sample_at_fast(bb, ulaw, N, x) * g;
                }
            } else if (!c->fit_slice) {
                uint32_t kk = (uint32_t)q1;
                float t, g = g_t1, r = 1.0f, tt, e;
                int jn, jp;
                if (kk > 15u) kk = 15u;
                t = (q1 - (float)kk) * len;
                if (c->b1_any) {
                    uint32_t key = ((uint32_t)bi << 4) | kk;
                    if (key != cur_key) {
                        cur_key = key;
                        r_c = b1_ratio(c, bi, kk);
                        jn_c = kjn[kk] && r_c == 1.0f && b1_ratio(c, kk == 15u ? bi ^ 1 : bi, kk + 1u) == 1.0f;
                        jp_c = kjp[kk] && r_c == 1.0f && b1_ratio(c, kk == 0u ? bi ^ 1 : bi, kk - 1u) == 1.0f;
                        d_c = dvar * r_c;
                        inv_d_c = d_c > 2e-6f ? 1.0f / d_c : 0.0f;
                        if (c->s9_on) brk_s9_set(s9, d_c * FX_FS);
                    }
                    r = r_c; jn = jn_c; jp = jp_c;
                } else {
                    jn = kjn[kk]; jp = kjp[kk];
                }
                tt = t * r;
                if (c->bp_tail) {
                    float x = (float)ksl[kk] * len + tt;
                    if (t > len - c->xf && c->xf > 0.0f && !jn) g *= (len - t) * c->inv_xf;
                    if (t < c->fin && !jp) g *= t * c->inv_fin;
                    if (c->s9_on) {
                        s = s9_area_fast(bb, ulaw, N, x, x + d_c, inv_d_c) * (g * (1.0f / 32768.0f));
                        s9_has_sig = 1;
                    } else {
                        s = sample_at_fast(bb, ulaw, N, x) * g;
                    }
                } else if (tt < len) {
                    float x = (float)ksl[kk] * len + tt;
                    e = tt > t ? tt : t;
                    if (e > len - c->xf && c->xf > 0.0f && !(jn && e == t)) g *= (len - e) * c->inv_xf;
                    if (t < c->fin && !jp) g *= t * c->inv_fin;
                    if (c->s9_on) {
                        s = s9_area_fast(bb, ulaw, N, x, x + d_c, inv_d_c) * (g * (1.0f / 32768.0f));
                        s9_has_sig = 1;
                    } else {
                        s = sample_at_fast(bb, ulaw, N, x) * g;
                    }
                }
            } else {
                uint32_t kk = (uint32_t)q1;
                float t0, r = 1.0f, tt, g = g_t1;
                if (kk > 15u) kk = 15u;
                t0 = (q1 - (float)kk) * step_len;
                if (c->b1_any) {
                    uint32_t key = ((uint32_t)bi << 4) | kk;
                    if (key != cur_key) {
                        cur_key = key;
                        r_c = b1_ratio(c, bi, kk);
                        d_c = dsl_base * r_c;
                        inv_d_c = d_c > 2e-6f ? 1.0f / d_c : 0.0f;
                        if (c->s9_on) brk_s9_set(s9, d_c * FX_FS);
                    }
                    r = r_c;
                }
                tt = t0 * r;
                if (c->b1_any && c->bp_tail) {
                    float lim = len < step_len ? len : step_len;
                    if (t0 < lim) {
                        float x = (float)ksl[kk] * len + tt;
                        if (t0 > lim - c->xf && c->xf > 0.0f) g *= (lim - t0) * c->inv_xf;
                        if (t0 < c->fin) g *= t0 * c->inv_fin;
                        if (c->s9_on) {
                            s = s9_area_fast(bb, ulaw, N, x, x + d_c, inv_d_c) * (g * (1.0f / 32768.0f));
                            s9_has_sig = 1;
                        } else {
                            s = sample_at_fast(bb, ulaw, N, x) * g;
                        }
                    }
                } else if (tt < len) {
                    float x = (float)ksl[kk] * len + tt;
                    if (tt > len - c->xf && c->xf > 0.0f) g *= (len - tt) * c->inv_xf;
                    if (t0 < c->fin) g *= t0 * c->inv_fin;
                    if (c->s9_on) {
                        s = s9_area_fast(bb, ulaw, N, x, x + d_c, inv_d_c) * (g * (1.0f / 32768.0f));
                        s9_has_sig = 1;
                    } else {
                        s = sample_at_fast(bb, ulaw, N, x) * g;
                    }
                }
            }
        }
        if (c->s9_on)
            s9_buf[jj] = s;
        else
            out[jj] = s * gain_buf[jj];
    }
    if (c->s9_on) {
        if (s9_has_sig || (fm_fabsf(s9->z0) + fm_fabsf(s9->z1) > 1e-7f))
            s9_run_block(s9, s9_buf, gain_buf, out, km);
        else
            for (jj = 0; jj < km; jj++) out[jj] = 0.0f;
    }
}

void brk_render_b2(const brk_b2_cfg_t *c, const int32_t *tk_buf, const float *f_buf,
                   const float *gain_buf, float *out, uint32_t km, float *phase0)
{
    const brkbuf_t *bb = c->bb;
    const int16_t *ulaw = c->ulaw;
    const brk_slices_t *sl = c->sl;
    const uint8_t *ksl = sl->ksl, *kjp = sl->kjp, *kjn = sl->kjn;
    const uint32_t N = c->N, L = c->L;
    const float inv_L = c->inv_L, fN = (float)N, len = fN * (1.0f / 16.0f);
    const float x_scale = inv_L * fN, q_scale = 16.0f * inv_L;
    const float step2 = (float)L * (1.0f / 16.0f) * c->slice_scale;
    uint32_t jj, tk_mod = 0;
    int32_t last_tk = -2;

    if (!c->active) {
        if (phase0)
            *phase0 = tk_buf[0] >= 0 ? ((float)((uint32_t)tk_buf[0] % L) + f_buf[0]) * inv_L : -1.0f;
        for (jj = 0; jj < km; jj++) out[jj] = 0.0f;
        return;
    }

    for (jj = 0; jj < km; jj++) {
        int32_t tk = tk_buf[jj];
        float p2, q2, u2, g2 = 1.0f, s2 = 0.0f;
        uint32_t kk2;
        if (tk != last_tk) {
            if (last_tk >= 0 && tk == last_tk + 1) {
                if (++tk_mod >= L) tk_mod = 0u;
            } else if (tk >= 0) {
                tk_mod = (uint32_t)tk % L;
            } else {
                tk_mod = 0u;
            }
            last_tk = tk;
        }
        p2 = (float)tk_mod + f_buf[jj] + c->nudge_t;
        if (p2 < 0.0f) p2 += (float)L;
        else if (p2 >= (float)L) p2 -= (float)L;
        if (jj == 0u && phase0)
            *phase0 = tk >= 0 ? p2 * inv_L : -1.0f;
        q2 = p2 * q_scale;
        kk2 = (uint32_t)q2;
        if (kk2 > 15u) kk2 = 15u;
        u2 = q2 - (float)kk2;
        if (c->inv_tail > 0.0f) {
            if (u2 >= c->tg) g2 = 0.0f;
            else if (u2 > 0.15f * c->tg) g2 = (c->tg - u2) * c->inv_tail;
        }
        if (sl->has_gl)
            g2 *= brk_step_gain(sl, q2);
        if (g2 > 0.0f) {
            if (!c->fit_slice && !sl->has_korder && c->pitch == 0) {
                float x2 = p2 * x_scale;
                if (x2 > fN - c->xf && c->xf > 0.0f) g2 *= (fN - x2) * c->inv_xf;
                if (x2 < c->fin) g2 *= x2 * c->inv_fin;
                s2 = sample_lin_fast(bb, ulaw, N, x2) * g2;
            } else if (!c->fit_slice) {
                float t2 = u2 * len, tt2 = t2 * c->ratio;
                int jn2 = c->pitch == 0 && kjn[kk2];
                int jp2 = c->pitch == 0 && kjp[kk2];
                if (tt2 < len) {
                    float e2 = tt2 > t2 ? tt2 : t2;
                    if (e2 > len - c->xf && c->xf > 0.0f && !(jn2 && e2 == t2)) g2 *= (len - e2) * c->inv_xf;
                    if (t2 < c->fin && !jp2) g2 *= t2 * c->inv_fin;
                    s2 = sample_lin_fast(bb, ulaw, N, (float)ksl[kk2] * len + tt2) * g2;
                }
            } else {
                float t02 = u2 * step2, tt2 = t02 * c->ratio;
                if (tt2 < len) {
                    if (tt2 > len - c->xf && c->xf > 0.0f) g2 *= (len - tt2) * c->inv_xf;
                    if (t02 < c->fin) g2 *= t02 * c->inv_fin;
                    s2 = sample_lin_fast(bb, ulaw, N, (float)ksl[kk2] * len + tt2) * g2;
                }
            }
        }
        out[jj] = s2 * gain_buf[jj];
    }
}

void brk_svf_hp(fx_svf_t *f, float *buf, uint32_t km)
{
    const float g = f->g, r = f->r, h = f->h;
    float s1 = f->s1, s2 = f->s2;
    uint32_t jj;
    for (jj = 0; jj < km; jj++) {
        float x = buf[jj];
        float hp = (x - r * s1 - g * s1 - s2) * h;
        float bp = g * hp + s1;
        s1 = g * hp + bp;
        s2 = g * bp + (g * bp + s2);
        buf[jj] = hp;
    }
    f->s1 = fm_flush(s1);
    f->s2 = fm_flush(s2);
}

void brk_svf_lp(fx_svf_t *f, float *buf, uint32_t km)
{
    const float g = f->g, r = f->r, h = f->h;
    float s1 = f->s1, s2 = f->s2;
    uint32_t jj;
    for (jj = 0; jj < km; jj++) {
        float x = buf[jj];
        float hp = (x - r * s1 - g * s1 - s2) * h;
        float bp = g * hp + s1;
        float lp = g * bp + s2;
        s1 = g * hp + bp;
        s2 = g * bp + lp;
        buf[jj] = lp;
    }
    f->s1 = fm_flush(s1);
    f->s2 = fm_flush(s2);
}

/* ---- Unified drum-keyed sidechain ducking & transient softener (KICK>BASS, HITS>BASS, SPLIT>BASS, KICK>ALL, BEAT+SOFT):
 * Break 1's kick (~110 Hz 2-pole low-pass) and snare (1.5 .. 5 kHz bandpass), each with an adaptive floor and peak so
 * only real drum transients key it. Also fuses the bass + pads melodic-bus sum at -O2 in a single pass. */
void brk_drum_reset(brk_drum_sc_t *sc)
{
    uint8_t *z = (uint8_t *)sc;
    uint32_t i;
    for (i = 0; i < sizeof *sc; i++)
        z[i] = 0;
    sc->kpk = sc->spk = 0.06f;
    sc->gk = sc->gs = 1.0f;
}

static inline float duck_amt(float env, float *fl, float *pk, float e)
{
    float ex, f = *fl + 0.00040f * (e - *fl), p = *pk;
    *fl = f;
    ex = env - 0.85f * f;
    if (ex > p)
        p = ex;
    else {
        p += 0.0000605f * (0.06f - p);
        if (p < 0.06f)
            p = 0.06f;
    }
    *pk = p;
    ex = (ex - 0.14f * p) / (0.66f * p);
    return ex < 0.0f ? 0.0f : ex > 1.0f ? 1.0f : ex;
}

void brk_drum_duck(brk_drum_sc_t *sc, const brk_duck_cfg_t *c, const float *brk, float inv_in,
                   const float *bass_l, const float *bass_r, const float *pad_l, const float *pad_r,
                   float *out_l, float *out_r, uint32_t n)
{
    const float a_lp = 0.01555f, a_att = 0.018f;
    const float a_sh = 0.1925f, a_sl = 0.5103f;   /* 1.5 kHz, 5 kHz one-poles at 44.1 kHz */
    const float a_bf_up = 0.0224f, a_bf_dn = 0.00227f;   /* the bass: fast 1 ms / 10 ms */
    const float a_bs_up = 0.000756f, a_bs_dn = 0.000151f; /* slow 30 ms / 150 ms */
    const float hit_dec = 0.99638f;               /* a hit's window: ~25 ms (every 4 samples) */
    const int split = c->mode == DUCK_SPLIT, all = c->mode == DUCK_ALL;
    const int duck = c->mode != DUCK_NONE && c->max_db > 0.01f;
    const float sk = c->split_k, max_db = c->max_db, soft_db = c->soft_db, a_rel = c->a_rel;
    const float snare = (duck && !all) ? c->snare : 0.0f;
    const int soft = soft_db > 0.01f, use_k = duck || soft, use_s = snare > 0.0f || soft;
    uint32_t j;
    if (!use_k) {
        if (sc->gk != 1.0f || sc->gs != 1.0f)
            brk_drum_reset(sc);
        sc->db_view = fm_flush(sc->db_view * 0.94f);
        for (j = 0; j < n; j++) {
            out_l[j] = bass_l[j] + pad_l[j];
            out_r[j] = bass_r[j] + pad_r[j];
        }
        return;
    }
    {
        float klp1 = sc->klp1, klp2 = sc->klp2, kenv = sc->kenv, kfl = sc->kfl, kpk = sc->kpk;
        float sh1 = sc->sh1, sh2 = sc->sh2, slp = sc->slp, senv = sc->senv, sfl = sc->sfl, spk = sc->spk;
        float zl = sc->zl, zr = sc->zr, bf = sc->bf, bs = sc->bs, hit = sc->hit;
        float gk = sc->gk, gs = sc->gs, dk = sc->dk, ds = sc->ds, peak_db = 0.0f, ka = 0.0f, sa = 0.0f;
        for (j = 0; j < n; j++) {
            float x = brk[j] * inv_in, ek, es = 0.0f, xl = bass_l[j], xr = bass_r[j];
            klp1 += a_lp * (x - klp1);
            klp2 += a_lp * (klp1 - klp2);
            ek = fm_fabsf(klp2);
            kenv += (ek > kenv ? a_att : a_rel) * (ek - kenv);
            if (use_s) {
                sh1 += a_sh * (x - sh1);
                es = x - sh1;
                sh2 += a_sh * (es - sh2);
                es -= sh2;
                slp += a_sl * (es - slp);
                es = fm_fabsf(slp);
                senv += (es > senv ? a_att : a_rel) * (es - senv);
            }
            if (soft) {
                float bm = 0.5f * fm_fabsf(xl + xr);
                bf += (bm > bf ? a_bf_up : a_bf_dn) * (bm - bf);
                bs += (bm > bs ? a_bs_up : a_bs_dn) * (bm - bs);
            }
            if ((j & 3u) == 0u) {
                float tdb = 0.0f, kdb, sdb;
                ka = duck_amt(kenv, &kfl, &kpk, ek);
                sa = use_s ? duck_amt(senv, &sfl, &spk, es) : 0.0f;
                if (soft) {
                    float h = ka > sa ? ka : sa, t;
                    hit = h > hit * hit_dec ? h : hit * hit_dec;
                    if (bs > 1e-5f) {
                        t = (bf - 1.4f * bs) / bs;
                        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                        tdb = soft_db * t * hit;
                    }
                }
                kdb = (duck ? ka * max_db : 0.0f) + tdb;
                if (all) {
                    sdb = duck ? ka * max_db : 0.0f;
                } else {
                    sdb = sa * max_db * snare + tdb;
                    if (!split) {
                        kdb = kdb > sdb ? kdb : sdb;
                        sdb = kdb;
                    }
                }
                if (kdb > peak_db) peak_db = kdb;
                if (sdb > peak_db) peak_db = sdb;
                dk = ((kdb > 0.01f ? fm_db2lin(-kdb) : 1.0f) - gk) * 0.25f;
                ds = (split || (all && soft)) ? ((sdb > 0.01f ? fm_db2lin(-sdb) : 1.0f) - gs) * 0.25f : dk;
            }
            gk += dk;
            if (split) {                          /* complementary: unducked, low + high is the bass exactly */
                gs += ds;
                zl += sk * (xl - zl);
                zr += sk * (xr - zr);
                out_l[j] = (zl * gk + (xl - zl) * gs) + pad_l[j];
                out_r[j] = (zr * gk + (xr - zr) * gs) + pad_r[j];
            } else if (all) {
                if (soft) {
                    gs += ds;
                    out_l[j] = xl * gk + pad_l[j] * gs;
                    out_r[j] = xr * gk + pad_r[j] * gs;
                } else {
                    out_l[j] = (xl + pad_l[j]) * gk;
                    out_r[j] = (xr + pad_r[j]) * gk;
                }
            } else {
                out_l[j] = xl * gk + pad_l[j];
                out_r[j] = xr * gk + pad_r[j];
            }
        }
        if (!split && !(all && soft))
            gs = gk, ds = dk;
        sc->klp1 = fm_flush(klp1); sc->klp2 = fm_flush(klp2); sc->kenv = fm_flush(kenv); sc->kfl = fm_flush(kfl); sc->kpk = kpk;
        sc->sh1 = fm_flush(sh1); sc->sh2 = fm_flush(sh2); sc->slp = fm_flush(slp); sc->senv = fm_flush(senv);
        sc->sfl = fm_flush(sfl); sc->spk = spk;
        sc->zl = fm_flush(zl); sc->zr = fm_flush(zr);
        sc->bf = fm_flush(bf); sc->bs = fm_flush(bs); sc->hit = fm_flush(hit);
        sc->gk = gk; sc->gs = gs; sc->dk = dk; sc->ds = ds;
        sc->db_view = peak_db > sc->db_view ? peak_db : fm_flush(sc->db_view * 0.94f);
    }
}

void brk_zero(float *buf, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++)
        buf[j] = 0.0f;
}

void brk_zero2(float *a, float *b, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++)
        a[j] = b[j] = 0.0f;
}

void brk_scale(float *buf, float g, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++)
        buf[j] *= g;
}

void brk_peak2(const float *a, const float *b, uint32_t n, float *pka, float *pkb)
{
    float pa = *pka, pb = *pkb;
    uint32_t j;
    for (j = 0; j < n; j++) {
        pa = fm_maxf(pa, fm_fabsf(a[j]));
        pb = fm_maxf(pb, fm_fabsf(b[j]));
    }
    *pka = pa;
    *pkb = pb;
}

float brk_scale_bass(float *l, float *r, const float *bon, const float *mg, float bgain, uint32_t n, float pk)
{
    uint32_t j;
    for (j = 0; j < n; j++) {
        float g = bgain * bon[j] * mg[j];
        float yl = l[j] * g, yr = r[j] * g;
        l[j] = yl;
        r[j] = yr;
        pk = fm_maxf(pk, fm_maxf(fm_fabsf(yl), fm_fabsf(yr)));
    }
    return pk;
}

void brk_accum_send(float *dst, const float *brk, const float *brk2,
                    const float *bass_l, const float *bass_r, const float *sfx,
                    const float *pad_l, const float *pad_r,
                    float sb, float sb2, float sba, float sh, float sp, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++)
        dst[j] = brk[j] * sb + brk2[j] * sb2
               + (bass_l[j] + bass_r[j]) * sba
               + sfx[j] * sh
               + (pad_l[j] + pad_r[j]) * sp;
}

void brk_pan_breaks(float *pl, float *pr, const float *brk, const float *brk2,
                    float b1_pl, float b1_pr, float b2_pl, float b2_pr, uint32_t n)
{
    uint32_t j;
    for (j = 0; j < n; j++) {
        pl[j] = brk[j] * b1_pl + brk2[j] * b2_pl;
        pr[j] = brk[j] * b1_pr + brk2[j] * b2_pr;
    }
}

float brk_mix_hits_breaks(float *pl, float *pr, const float *brk, const float *brk2,
                          float mix_in, float b1_pl, float b1_pr, float b2_pl, float b2_pr, uint32_t n, float pk)
{
    uint32_t j;
    for (j = 0; j < n; j++) {
        float hl = pl[j] * mix_in, hr = pr[j] * mix_in;
        pk = fm_maxf(pk, fm_maxf(fm_fabsf(hl), fm_fabsf(hr)));
        pl[j] = hl + brk[j] * b1_pl + brk2[j] * b2_pl;
        pr[j] = hr + brk[j] * b1_pr + brk2[j] * b2_pr;
    }
    return pk;
}

float brk_add_ret(float *pl, float *pr, const float *rl_in, const float *rr_in, float mix_in, uint32_t n, float pk)
{
    uint32_t j;
    for (j = 0; j < n; j++) {
        float rl = rl_in[j] * mix_in, rr = rr_in[j] * mix_in;
        pk = fm_maxf(pk, fm_maxf(fm_fabsf(rl), fm_fabsf(rr)));
        pl[j] += rl;
        pr[j] += rr;
    }
    return pk;
}

void brk_out_dac(int32_t *lr, const float *l, const float *r, uint32_t n,
                 float *gain_now, float gain, float *pkl, float *pkr)
{
    float gn = *gain_now, pl = *pkl, pr = *pkr;
    uint32_t j;
    for (j = 0; j < n; j++) {
        gn += (gain - gn) * 0.004f;
        pl = fm_maxf(pl, fm_fabsf(l[j]));
        pr = fm_maxf(pr, fm_fabsf(r[j]));
        lr[2u * j] = (int32_t)(l[j] * gn);
        lr[2u * j + 1u] = (int32_t)(r[j] * gn);
    }
    *gain_now = gn;
    *pkl = pl;
    *pkr = pr;
}
