/* SPDX-License-Identifier: MPL-2.0 */
/* jfx: jungle FX made, not sampled (jfx.h says what and why). Include once, in the app's unity build, after bass.c. */
#include "jfx.h"
#include "bass.h"

const char *const JFX_WAVE_S[JFX_NWAVE] = {"SQR LO-HI", "SINE", "TRI", "SAW UP", "SAW DN", "RANDOM"};
const char *const JFX_VAR_NAME[JFX_NVARS] = {"offbeat", "push", "half", "double", "short", "long", "up", "down",
                                             "flip", "stutter", "throw"};

#define JK 16u                            /* the knobs' rate: every 16 samples */

static float jr(jfx_t *v)                 /* -1..1 */
{
    v->rnd = v->rnd * 1664525u + 1013904223u;
    return (float)(int32_t)v->rnd * (1.0f / 2147483648.0f);
}

void jfx_init(jfx_t *v)
{
    uint32_t i;
    jfx_sound_t p = v->p;
    for (i = 0; i < sizeof *v; i++)
        ((uint8_t *)v)[i] = 0;
    v->p = p;
    v->c_drive = v->c_att = v->c_rel = v->c_fdec = v->c_q = -1.0f;
    v->rnd = 0x7e11u;
    v->key = 53;                          /* F3 */
    v->last16 = -1;
    v->last_ev = -1;
}

void jfx_line(jfx_t *v, const jfx_ev_t *ev, uint32_t n)
{
    v->line = ev;
    v->nline = (uint8_t)n;
}

float jfx_lfo_at(int wave, float ph)
{
    switch (wave) {
    case JFX_SQR: return ph < 0.5f ? 0.0f : 1.0f;
    case JFX_SINE: return 0.5f - 0.5f * fm_sin_turns(ph + 0.25f);   /* (from its bottom: lo-hi, as the others) */
    case JFX_TRI: return ph < 0.5f ? 2.0f * ph : 2.0f - 2.0f * ph;
    case JFX_SAWUP: return ph;
    case JFX_SAWDN: return 1.0f - ph;
    default: return 0.0f;                 /* (random: the voice's own) */
    }
}

float jfx_sweep_at(const jfx_sound_t *p, float t, int flip)
{
    float s = flip ? -p->sweep : p->sweep, u = 1.0f - fm_clampf(t, 0.0f, 1.0f);
    return -s * u * u;                    /* fast at first, settling on the note (a falling zap; a climbing riser) */
}

void jfx_note(jfx_t *v, float semis, float vel, uint32_t samples)
{
    v->note = semis;
    v->vel = vel;
    v->gate = samples ? samples : 1u;
    v->len = v->gate;
    v->inv_len = 1.0f / (float)v->len;
    v->held = 0;
    v->lph = 0.0f;                        /* the LFO restarts with the note (the siren's "restart: gate") */
    v->lv = jr(v) * 0.5f + 0.5f;
    v->fe = 1.0f;
    if (!v->on)
        v->ph = 0.0f, v->amp = 0.0f;      /* (sounding: its phase and level go on, no click) */
    v->on = 1;
}

void jfx_clock(jfx_t *v, int32_t tick, float samples_per_tick)
{
    int32_t s16;
    uint32_t i;
    if (tick < 0) {
        v->gate = 0;
        v->last16 = -1;
        v->last_ev = -1;
        return;
    }
    s16 = tick / 6;
    if (s16 == v->last16)
        return;
    v->last16 = s16;
    for (i = 0; i < v->nline; i++) {
        const jfx_ev_t *e = &v->line[i];
        if (e->step == (uint8_t)(s16 & 31)) {
            jfx_note(v, (float)(e->note + v->up), (float)e->vel * (1.0f / 127.0f),
                     (uint32_t)((float)e->len * 6.0f * samples_per_tick));
            v->last_ev = (int8_t)i;
            break;
        }
    }
}

static inline float jblep(float t, float dt, float inv_dt)
{
    if (t < dt) {
        t *= inv_dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) * inv_dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

/* at half the rate (JH: 22.05 kHz, the old hits' own), then up between each two */
#define JH (FX_FS * 0.5f)
/* Division-free C1-smooth cubic soft-clip (3 muls, 0 divides) */
static inline float jfx_tanhf(float x)
{
    float u = fm_clampf(x, -1.5f, 1.5f);
    return u - u * u * u * (4.0f / 27.0f);
}

void jfx_block(jfx_t *v, float *out, uint32_t n)
{
    const jfx_sound_t *p = &v->p;
    uint32_t o, j;
    float sh = fm_clampf(p->shape, 0.0f, 2.0f), nz = fm_clampf(p->noise, 0.0f, 1.0f), og = 1.0f - nz;
    float ckp = p->crackle * p->crackle * 0.0024f, k = fm_clampf(p->drive, 1.0f, 10.0f);
    float gt = fm_clampf(p->tilt, -1.0f, 1.0f), glo = 1.0f - 0.5f * gt, ghi = 1.0f + gt;
    float wt = sh < 1.0f ? 1.0f - sh : 0.0f, ws = sh < 1.0f ? sh : 2.0f - sh, wp = sh > 1.0f ? sh - 1.0f : 0.0f;
    float kn, kb, att, rk, fk, inv_q;
    if (!v->on && v->hl == 0.0f) {
        for (j = 0; j < n; j++)
            out[j] = 0.0f;
        v->shown_amp = 0.0f;
        return;
    }
    if (k != v->c_drive) {
        v->c_drive = k;
        v->c_kn = 1.0f / jfx_tanhf(k * 0.6f);
        v->c_kb = jfx_tanhf(k * 0.08f);
    }
    if (p->att != v->c_att) {
        v->c_att = p->att;
        v->c_att_r = 1.0f / fm_maxf(p->att * 0.001f * JH, 1.0f);
    }
    if (p->rel != v->c_rel) {
        v->c_rel = p->rel;
        v->c_rk = fm_expf(-1.0f / fm_maxf(p->rel * 0.001f * JH * 0.25f, 1.0f));
    }
    if (p->fdec != v->c_fdec) {
        v->c_fdec = p->fdec;
        v->c_fk = fm_expf(-1.0f / fm_maxf(p->fdec * 0.001f * JH * 0.3f, 1.0f));
    }
    if (p->q != v->c_q) {
        v->c_q = p->q;
        v->c_inv_q = 1.0f / fm_clampf(p->q, 0.5f, 10.0f);
    }
    kn = v->c_kn; kb = v->c_kb; att = v->c_att_r; rk = v->c_rk; fk = v->c_fk; inv_q = v->c_inv_q;
    for (o = 0; o < n; o += JK) {
        uint32_t m = n - o < JK ? n - o : JK, h = m / 2u;
        float t = v->len ? (float)v->held * v->inv_len : 1.0f, sw = jfx_sweep_at(p, t, v->flip), lw, pitch, inc, inv_inc, cut;
        if (!v->on) {                     /* (silent: the last sample down to 0, then nothing) */
            for (j = 0; j < m; j++)
                out[o + j] = 0.0f;
            v->hl = 0.0f;
            continue;
        }
        /* the LFO (random: a new value each cycle), smoothed a little (a square's steps would click) */
        v->lph += p->rate * (float)m * (1.0f / FX_FS);
        if (v->lph >= 1.0f) {
            v->lph -= fm_floorf(v->lph);
            v->lv = jr(v) * 0.5f + 0.5f;
        }
        lw = p->wave == JFX_RAND ? v->lv : jfx_lfo_at(p->wave, v->lph);
        v->lsm += (lw - v->lsm) * 0.45f;
        pitch = sw + p->depth * v->lsm;
        inc = fm_minf(b_mtof((float)v->key + p->tune + v->note + pitch) * (1.0f / JH), 0.45f);
        inv_inc = 1.0f / inc;
        cut = fm_clampf(p->cut * fm_exp2f(sw * (1.0f / 12.0f) + p->fenv * v->fe), 30.0f, 9000.0f);
        fx_svf_set_r(&v->flt, cut * 2.0f, inv_q);   /* (fx's filters think 44.1 kHz) */
        v->shown_pitch = pitch, v->shown_cut = cut;
        {
            float ph = v->ph, lp1 = v->lp1, hp1 = v->hp1, ck = v->ck, amp = v->amp, fe = v->fe;
            float d1 = v->d1, tl = v->tl, hl = v->hl;
            const float fg = v->flt.g, fr = v->flt.r, fh = v->flt.h, vel = v->vel;
            float fs1 = v->flt.s1, fs2 = v->flt.s2;
            uint32_t gate = v->gate, held = v->held, rnd = v->rnd;
            const int has_pulse = sh > 1.0f;
            const float nz22 = nz * 2.2f, kn06 = kn * 0.6f;
            for (j = 0; j < h; j++) {
                float q = ph + 0.5f, x, y, hp, bp, lp;
                if (q >= 1.0f)
                    q -= 1.0f;
                /* the oscillator: branch active pair (tri-saw vs saw-pulse) to skip unused BLEPs */
                if (!has_pulse) {
                    x = wt * (4.0f * (q < 0.5f ? q : 1.0f - q) - 1.0f)
                      + ws * (2.0f * ph - 1.0f - jblep(ph, inc, inv_inc));
                } else {
                    float b0 = jblep(ph, inc, inv_inc);
                    x = ws * (2.0f * ph - 1.0f - b0)
                      + wp * ((ph < 0.5f ? 1.0f : -1.0f) + b0 - jblep(q, inc, inv_inc));
                }
                ph += inc;
                if (ph >= 1.0f)
                    ph -= 1.0f;
                /* the tape's hiss (a band: 1 to 8 kHz-ish) and the vinyl's crackle */
                if (nz > 0.0f || ckp > 0.0f) {
                    float wn;
                    rnd = rnd * 1664525u + 1013904223u;
                    wn = (float)(int32_t)rnd * (1.0f / 2147483648.0f);
                    lp1 += (wn - lp1) * 0.88f;
                    hp1 += (lp1 - hp1) * 0.25f;
                    y = x * og + (lp1 - hp1) * nz22;
                    if (ckp > 0.0f) {
                        if ((float)((rnd >> 8) & 0xFFFFu) * (1.0f / 65536.0f) < ckp) {
                            rnd = rnd * 1664525u + 1013904223u;
                            ck = (float)(int32_t)rnd * (1.6f / 2147483648.0f);
                        }
                        y += ck;
                        ck *= 0.3f;
                    }
                } else {
                    y = x * og;
                }
                /* the low-pass, the level */
                if (gate) {
                    gate = gate > 2u ? gate - 2u : 0u;
                    amp += att;
                    if (amp > 1.0f)
                        amp = 1.0f;
                } else
                    amp *= rk;
                fe *= fk;
                held += 2u;
                hp = (y - fr * fs1 - fg * fs1 - fs2) * fh;
                bp = fg * hp + fs1;
                fs1 = fg * hp + bp;
                lp = fg * bp + fs2;
                fs2 = fg * bp + lp;
                y = lp * amp * vel;
                /* the tube, two stages (each a little bias: its even harmonics; its DC taken off) */
                y = jfx_tanhf(k * (y + 0.08f)) - kb;
                d1 += (y - d1) * 0.0014f;
                y = (y - d1) * kn06;
                y = jfx_tanhf(1.6f * y) * 0.8f;
                /* the tilt: under and over 900 Hz, against each other */
                tl += (y - tl) * 0.23f;
                y = (tl * glo + (y - tl) * ghi) * 0.6f;
                out[o + 2u * j] = 0.5f * (hl + y);
                out[o + 2u * j + 1u] = y;
                hl = y;
            }
            v->ph = ph; v->lp1 = fm_flush(lp1); v->hp1 = fm_flush(hp1); v->ck = fm_flush(ck); v->amp = amp; v->fe = fe;
            v->d1 = fm_flush(d1); v->tl = fm_flush(tl); v->hl = hl;
            v->flt.s1 = fm_flush(fs1); v->flt.s2 = fm_flush(fs2);
            v->gate = gate; v->held = held; v->rnd = rnd;
        }
        if (!v->gate && v->amp < 1e-4f)
            v->on = 0, v->amp = 0.0f;
        v->shown_amp = v->amp;
    }
}

/* the variations */
static int jev_at(const jfx_ev_t *e, uint32_t n, uint32_t step)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (e[i].step == step)
            return 1;
    return 0;
}
uint32_t jfx_vary(const jfx_ev_t *src, uint32_t n, int var, jfx_ev_t *out)
{
    uint32_t i, k = 0;
    for (i = 0; i < n && k < 32u; i++) {
        jfx_ev_t e = src[i];
        uint32_t nx = i + 1 < n ? src[i + 1].step : 32u + src[0].step;   /* the next one's step (round) */
        switch (var) {
        case JV_OFFBEAT: e.step = (uint8_t)((e.step + 2u) & 31u); break;
        case JV_PUSH: e.step = (uint8_t)((e.step + 31u) & 31u); break;
        case JV_HALF: if (i & 1u) continue; break;
        case JV_DOUBLE:
            if (e.len > 8) e.len = 8;
            out[k++] = e;
            if (k < 32u && !jev_at(src, n, (e.step + 8u) & 31u) && e.step + 8u < nx) {
                e.step = (uint8_t)((e.step + 8u) & 31u);
                out[k++] = e;
            }
            continue;
        case JV_SHORT: e.len = 1; break;
        case JV_LONG: {
            uint32_t L = e.len * 2u, room = nx - e.step;
            e.len = (uint8_t)(L < room ? L : room);
            break;
        }
        case JV_STUTTER:
            if (i == 0) {                 /* the first: four 16ths, then itself */
                uint32_t s;
                for (s = 0; s < 3u && k < 32u; s++) {
                    jfx_ev_t r = e;
                    r.step = (uint8_t)((e.step + s) & 31u), r.len = 1, r.vel = (uint8_t)(e.vel * (2u + s) / 5u);
                    if (s && jev_at(src, n, r.step))
                        break;
                    out[k++] = r;
                }
                e.step = (uint8_t)((e.step + 3u) & 31u);
                if (jev_at(src, n, e.step))
                    continue;
            }
            break;
        default: break;                   /* (up, down, flip, throw: not the notes) */
        }
        out[k++] = e;
    }
    for (i = 1; i < k; i++) {             /* (in step order, no two on one step) */
        jfx_ev_t t = out[i];
        uint32_t j = i;
        while (j > 0 && out[j - 1].step > t.step) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    for (i = 1; i < k;)
        if (out[i].step == out[i - 1].step) {
            uint32_t j;
            for (j = i; j + 1 < k; j++)
                out[j] = out[j + 1];
            k--;
        } else
            i++;
    return k;
}

/* the compressor */
void jfx_comp_init(jfx_comp_t *c)
{
    c->env = 0.0f;
    c->g = 1.0f;
    c->gr = 0.0f;
    c->c_thr = -999.0f;
    c->c_ratio = -1.0f;
    c->c_att = c->c_rel = -1.0f;
    c->c_g_mk = 1.0f;
}
void jfx_comp(jfx_comp_t *c, float *l, float *r, uint32_t n)
{
    uint32_t o, j;
    float ka, kr, slope, mk, g_mk, env;
    if (c->att != c->c_att) {
        c->c_att = c->att;
        c->c_ka = 1.0f - fm_expf(-1.0f / fm_maxf(c->att * 0.001f * FX_FS, 1.0f));
    }
    if (c->rel != c->c_rel) {
        c->c_rel = c->rel;
        c->c_kr = 1.0f - fm_expf(-1.0f / fm_maxf(c->rel * 0.001f * FX_FS, 1.0f));
    }
    if (c->ratio != c->c_ratio || c->thr != c->c_thr) {
        c->c_ratio = c->ratio;
        c->c_thr = c->thr;
        c->c_slope = 1.0f - 1.0f / fm_maxf(c->ratio, 1.0f);
        c->c_mk = fm_minf(-c->thr * c->c_slope * 0.25f, 4.0f);
        c->c_g_mk = fm_db2lin(c->c_mk);
    }
    ka = c->c_ka; kr = c->c_kr; slope = c->c_slope; mk = c->c_mk; g_mk = c->c_g_mk; env = c->env;
    for (o = 0; o < n; o += JK) {         /* the level each sample; the gain each 16, moved across them */
        uint32_t m = n - o < JK ? n - o : JK;
        float g0 = c->g, g1, dg, g, over;
        float inv_m = m == JK ? (1.0f / (float)JK) : 1.0f / (float)m;
        for (j = 0; j < m; j++) {
            float a = fm_maxf(fm_fabsf(l[o + j]), fm_fabsf(r[o + j]));
            env += (a - env) * (a > env ? ka : kr);
        }
        over = (env > 1e-6f ? 6.0206f * fm_log2f(env) : -120.0f) - c->thr;
        c->gr = over > 0.0f ? over * slope : 0.0f;
        g1 = c->gr > 0.0f ? fm_db2lin(mk - c->gr) : g_mk;
        dg = (g1 - g0) * inv_m;
        g = g0;
        for (j = 0; j < m; j++) {
            g += dg;
            l[o + j] *= g;
            r[o + j] *= g;
        }
        c->g = g1;
    }
    c->env = fm_flush(env);
}
