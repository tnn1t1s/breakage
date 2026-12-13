/* SPDX-License-Identifier: MPL-2.0 */
/* stab: dub chord stabs (stab.h says what and why). Include once, in the app's unity build, after bass.c. */
#include "stab.h"

const char *const STAB_WAVES_S[STAB_NWAVES] = {"SAW SAW", "SAW SQR", "SQR SAW", "SQR SQR", "SAW SIN", "SIN SQR"};
const uint8_t STAB_W[STAB_NWAVES][2] = {{1, 1}, {1, 2}, {2, 1}, {2, 2}, {1, 0}, {0, 2}};   /* bass.c osc()'s */

const stab_chord_t STAB_CHORD[STAB_NCHORDS] = {
    {"MIN7", 4, {0, 3, 7, 10}},
    {"MIN9", 5, {0, 3, 7, 10, 14}},
    {"MIN11", 5, {0, 3, 10, 14, 17}},
    {"MAJ7", 4, {0, 4, 7, 11}},
    {"MAJ9", 5, {0, 4, 7, 11, 14}},
    {"DOM9", 4, {0, 4, 10, 14}},
    {"SUS2", 3, {0, 2, 7}},
    {"7SUS4", 4, {0, 5, 7, 10}},
    {"MIN6 9", 4, {0, 3, 9, 14}},
    {"MIN", 3, {0, 3, 7}},
    {"4THS", 4, {0, 5, 10, 15}},          /* stacked fourths: the dub techno chord */
    {"MIN7 LOW", 4, {-2, 0, 3, 7}},       /* the 7th under the root */
};

static const stab_chord_t *chord_x;     /* the added chords (stab_chords_extra) */
static uint32_t chord_nx;

void stab_chords_extra(const stab_chord_t *x, uint32_t n)
{
    chord_nx = x ? (n < STAB_NCHORDS_X ? n : STAB_NCHORDS_X) : 0u;
    chord_x = x;
}

const stab_chord_t *stab_chord_at(uint32_t c)
{
    if (c < STAB_NCHORDS)
        return &STAB_CHORD[c];
    if (c - STAB_NCHORDS < chord_nx)
        return &chord_x[c - STAB_NCHORDS];
    return &STAB_CHORD[c % STAB_NCHORDS];
}

#define ST_K 16u                          /* the knobs' rate: every 16 samples */

static float st_rand(stab_t *v)           /* -1..1 */
{
    v->rnd = v->rnd * 1664525u + 1013904223u;
    return (float)(int32_t)v->rnd * (1.0f / 2147483648.0f);
}

void stab_init(stab_t *v)
{
    uint32_t i;
    stab_sound_t p = v->p;
    for (i = 0; i < sizeof *v; i++)
        ((uint8_t *)v)[i] = 0;
    v->p = p;
    v->rnd = 0x5ab5u;
    v->lg = 1.0f;
    v->last_drive = -1.0f;
    v->key = 53;                          /* F3 */
    v->last16 = -1;
    v->last_ev = -1;
    v->ens_quiet = STAB_ENS_N * 2u;
    for (i = 0; i < STAB_SLOTS; i++)
        v->v[i].wph = (float)i * 0.37f;
}

void stab_line(stab_t *v, const stab_ev_t *ev, uint32_t n)
{
    v->line = ev;
    v->nline = (uint8_t)n;
}

void stab_notes(const stab_t *v, const stab_ev_t *e, int8_t *notes)
{
    const stab_chord_t *c = stab_chord_at(e->chord);
    int r = e->root, i;
    if (r > 6 && r < 12)                  /* (the roots folded into the octave round the key: the chords stay close; */
        r -= 12;                          /* 12 and up: an octave up, as asked) */
    for (i = 0; i < c->n; i++)
        notes[i] = (int8_t)(v->key + r + c->st[i] + v->up);
}

const char *const STAB_VAR_NAME[STAB_NVARS] = {"offbeat", "push", "half", "echo", "legato", "short", "one a bar",
                                               "up", "roll", "drop", "3 over 4"};
static int ev_at(const stab_ev_t *e, uint32_t n, uint32_t step)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (e[i].step == step)
            return 1;
    return 0;
}
uint32_t stab_vary(const stab_ev_t *src, uint32_t n, int var, stab_ev_t *out)
{
    uint32_t i, k = 0;
    if (var <= 0 || var > STAB_NVARS) {
        for (i = 0; i < n; i++)
            out[i] = src[i];
        return n;
    }
    for (i = 0; i < n && k < 32u; i++) {
        stab_ev_t e = src[i];
        uint32_t nx = i + 1 < n ? src[i + 1].step : 32u + src[0].step;   /* the next one's step (round) */
        switch (var) {
        case 1: if (e.step % 4u == 0u) e.step = (uint8_t)(e.step + 2u); if (e.len > 2) e.len = 2; break;
        case 2: if (e.step % 16u == 0u) e.step = (uint8_t)((e.step + 31u) & 31u); break;
        case 3: if (i & 1u) continue; break;
        case 4:
            if (e.len > 2) e.len = 2;
            out[k++] = e;
            if (e.step + 3u < nx && k < 32u && !ev_at(src, n, (e.step + 3u) & 31u)) {
                e.step = (uint8_t)((e.step + 3u) & 31u), e.len = 1, e.vel = (uint8_t)(e.vel * 3u / 5u);
                out[k++] = e;
            }
            continue;
        case 5: e.len = (uint8_t)(nx - e.step > 1u ? nx - e.step - 1u : 1u); break;
        case 6: e.len = 1; break;
        case 7: if (i && src[i - 1].step / 16u == e.step / 16u) continue; e.len = 12; break;
        case 8: e.root = (int8_t)(e.root + 12); break;
        case 9:
            if (e.step >= 28u) continue;
            if (i + 1 == n || src[i + 1].step >= 28u) {   /* the last before the bar's last beat: then a 16th roll */
                uint32_t s;
                if (e.len > 2) e.len = 2;
                out[k++] = e;
                for (s = 28u; s < 32u && k < 32u; s++) {
                    e.step = (uint8_t)s, e.len = 1, e.vel = (uint8_t)(70u + (s - 28u) * 15u);
                    out[k++] = e;
                }
                continue;
            }
            break;
        case 10: if (e.step >= 16u && i && src[i - 1].step >= 16u) continue; break;
        case 11: {                                /* the chords in order on 0, 5, 10 of each bar */
            static const uint8_t T[6] = {0, 5, 10, 16, 21, 26};
            if (i >= 6u) continue;
            e.step = T[i], e.len = 2;
            break;
        }
        }
        out[k++] = e;
    }
    for (i = 1; i < k; i++) {                     /* (in step order: insertion) */
        stab_ev_t t = out[i];
        uint32_t j = i;
        while (j > 0 && out[j - 1].step > t.step) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return k;
}

void stab_chord(stab_t *v, const int8_t *notes, int n, float vel, uint32_t samples)
{
    const stab_sound_t *p = &v->p;
    stab_voice_t *s = 0, *old = 0;
    int i, k, on = 0;
    float nrm, top = vel * (1.0f - p->veldev * 0.5f * (st_rand(v) + 1.0f));
    for (k = 0; k < STAB_SLOTS; k++) {    /* the chord before lets go (it rings on in its release) */
        stab_voice_t *c = &v->v[k];
        if (c->gate) {
            c->gate = 0;
            env_release(&c->amp, p->rel * 0.001f);
        }
        if (!c->on) {
            if (!s)
                s = c;
        } else {
            on++;
            if (!old || v->age - c->age > v->age - old->age)
                old = c;
        }
    }
    if (on >= STAB_SLOTS - 1 && old) {    /* two ringing: the older goes, fast (a cut would click) */
        if (!s || old->amp.v < 0.03f) {   /* (none free, or it is all but silent, -30 dB under the new chord:
                                           *  cut, and its place taken; three at once the CPU's most) */
            s = old;
            s->on = 0;
        } else
            env_release(&old->amp, 0.002f);
    }
    if (n > STAB_MAXN)
        n = STAB_MAXN;
    s->n = (uint8_t)n;
    nrm = n == 5 ? 0.894f : n == 3 ? 1.155f : n == 2 ? 1.414f : n == 1 ? 2.0f : 1.0f;   /* 2 / sqrt(n): as loud as 4 */
    {
        /* root near center, chord intervals spread alternating L/R (constant-power, mono-sum balanced) */
        static const float PAN[STAB_MAXN] = {-0.12f, 0.42f, -0.48f, 0.62f, -0.62f};
        for (i = 0; i < n; i++) {
            stab_note_t *t = &s->nt[i];
            float nv = i == n - 1 && n > 1 ? top : vel;   /* (the top note: its velocity random) */
            float pan = n <= 1 ? 0.0f : PAN[i];
            t->note = (float)notes[i];
            t->g = (0.55f + 0.45f * nv) * nrm;
            t->gl = 1.41421356f * fm_sin_turns((1.0f - pan) * 0.125f);
            t->gr = 1.41421356f * fm_sin_turns((1.0f + pan) * 0.125f);
            t->e1 = st_rand(v) * p->drift * 0.5f;
            t->e2 = st_rand(v) * p->drift * 0.5f;
            t->b1 = b_mtof(t->note + t->e1 * 0.01f) * (2.0f / FX_FS);
            t->b2 = b_mtof(t->note + 12.0f + t->e2 * 0.01f) * (2.0f / FX_FS);
            t->inv_b1 = 1.0f / t->b1;
            t->inv_b2 = 1.0f / t->b2;
            t->ph1 = t->pm = t->ps = t->phs = 0.0f;
        }
    }
    s->vel = n > 1 ? 0.5f * (vel + top) : vel;
    fx_svf_reset(&s->flt);
    fx_svf_reset(&s->flt_r);
    s->amp.v = 0.0f;
    s->on = 1;
    s->gate = samples ? samples : 1u;
    s->age = v->age++;
    env_attack(&s->amp, p->att * 0.001f, p->sus, p->dec * 0.001f);
    s->fenv.v = 0.0f;
    env_attack(&s->fenv, 0.002f, 0.0f, p->fdec * 0.001f);
    if (p->lsync) {                       /* (the LFO each chord's: from its start) */
        v->lph = 0.0f;
        if (p->lwave == STAB_LRAND)
            v->lv = st_rand(v);
    }
}

const char *const STAB_LWAVE_S[STAB_NLWAVES] = {"SINE", "TRI", "SAW UP", "SAW DN", "SQUARE", "RANDOM"};
const char *const STAB_LRATE_S[STAB_NLRATES] = {"4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8 D", "1/4 T", "1/8", "1/8 T", "1/16"};
const uint16_t STAB_LRATE_TK[STAB_NLRATES] = {384, 192, 96, 48, 24, 18, 16, 12, 8, 6};
const char *const STAB_LSYNC_S[2] = {"BAR", "CHORD"};

float stab_lfo_at(int wave, float ph)
{
    switch (wave) {
    case STAB_LTRI: return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
    case STAB_LSAWUP: return 2.0f * ph - 1.0f;
    case STAB_LSAWDN: return 1.0f - 2.0f * ph;
    case STAB_LSQR: return ph < 0.5f ? 1.0f : -1.0f;
    case STAB_LRAND: { static const float R[8] = {0.6f, -0.8f, 0.1f, 0.9f, -0.3f, -1.0f, 0.4f, -0.5f};
                       int i = (int)(ph * 8.0f); return R[i < 0 ? 0 : i > 7 ? 7 : i]; }
    default: return fm_sin_turns(ph);
    }
}

void stab_clock(stab_t *v, int32_t tick, float samples_per_tick)
{
    int32_t s16;
    uint32_t i;
    if (tick >= 0 && samples_per_tick > 1.0f) {   /* the LFO in time: its phase the bar's (to the tick) */
        v->spt = samples_per_tick;
        if (!v->p.lsync && tick / 6 != v->last16) {
            uint32_t T = STAB_LRATE_TK[v->p.lrate % STAB_NLRATES];
            float ph = (float)((uint32_t)tick % T) / (float)T;
            if (v->p.lwave == STAB_LRAND && ph < v->lph - 0.5f)
                v->lv = st_rand(v);
            v->lph = ph;
        }
    }
    if (tick < 0) {
        if (v->last16 >= 0) {
            int k;
            for (k = 0; k < STAB_SLOTS; k++)
                if (v->v[k].gate) {
                    v->v[k].gate = 0;
                    env_release(&v->v[k].amp, v->p.rel * 0.001f);
                }
        }
        v->last16 = -1;
        v->last_ev = -1;
        return;
    }
    s16 = tick / 6;
    if (s16 == v->last16)
        return;
    v->last16 = s16;
    for (i = 0; i < v->nline; i++) {
        const stab_ev_t *e = &v->line[i];
        if (e->step == (uint8_t)(s16 & 31)) {
            int8_t notes[STAB_MAXN];
            stab_notes(v, e, notes);
            stab_chord(v, notes, stab_chord_at(e->chord)->n, (float)e->vel * (1.0f / 127.0f),
                       (uint32_t)((float)e->len * 6.0f * samples_per_tick));
            v->last_ev = (int8_t)i;
            break;
        }
    }
}

/* a cheap oscillator (no floor, no divide: inv_inc and om = 1 - inc precomputed per 16 samples) */
static inline float st_blep(float t, float dt, float inv_dt, float om)
{
    if (t < dt) {
        t *= inv_dt;
        return t + t - t * t - 1.0f;
    }
    if (t > om) {
        t = (t - 1.0f) * inv_dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}
/* saw phase is shifted by +0.5 outside the inner loop so no per-sample +0.5f wrap is needed (bit-identical) */
static inline __attribute__((always_inline)) float st_osc_fast(int w, float *ph, float inc, float inv_inc, float om)
{
    float p = *ph, y;
    if (w == 0) {
        y = fm_sin_turns(p);
    } else if (w == 1) {
        y = 2.0f * p - 1.0f - st_blep(p, inc, inv_inc, om);
    } else {
        float q = p + 0.5f;
        if (q >= 1.0f)
            q -= 1.0f;
        y = (p < 0.5f ? 1.0f : -1.0f) + st_blep(p, inc, inv_inc, om) - st_blep(q, inc, inv_inc, om);
    }
    p += inc;
    if (p >= 1.0f)
        p -= 1.0f;
    *ph = p;
    return y;
}

/* a note's oscillators over h samples (at half the rate), panned into xl/xr: phases in locals, saw offset hoisted */
static inline __attribute__((always_inline)) void st_note(stab_note_t *t, float *xl, float *xr, uint32_t h, int w1,
                                                          int w2, float i1, float inv1, float i2, float inv2, float is,
                                                          float gl, float gr, float sub)
{
    float ph1 = t->ph1, pm = t->pm, phs = t->phs;
    const float om1 = 1.0f - i1, om2 = 1.0f - i2;
    uint32_t j;
    if (w1 == 1) { ph1 += 0.5f; if (ph1 >= 1.0f) ph1 -= 1.0f; }
    if (w2 == 1) { pm += 0.5f; if (pm >= 1.0f) pm -= 1.0f; }
    if (sub > 0.0f) {
        for (j = 0; j < h; j++) {
            float y2 = st_osc_fast(w2, &pm, i2, inv2, om2);
            float y = st_osc_fast(w1, &ph1, i1, inv1, om1) + y2 * 0.7f + (phs < 0.5f ? sub : -sub);
            xl[j] += y * gl;
            xr[j] += y * gr;
            phs += is;
            if (phs >= 1.0f)
                phs -= 1.0f;
        }
        t->phs = phs;
    } else {
        for (j = 0; j < h; j++) {
            float y2 = st_osc_fast(w2, &pm, i2, inv2, om2);
            float y = st_osc_fast(w1, &ph1, i1, inv1, om1) + y2 * 0.7f;
            xl[j] += y * gl;
            xr[j] += y * gr;
        }
    }
    if (w1 == 1) { ph1 -= 0.5f; if (ph1 < 0.0f) ph1 += 1.0f; }
    if (w2 == 1) { pm -= 0.5f; if (pm < 0.0f) pm += 1.0f; }
    t->ph1 = ph1, t->pm = pm;
}
static inline __attribute__((always_inline)) void st_note_sync(stab_note_t *t, float *xl, float *xr, uint32_t h, int w1, int w2,
                                                               float i1, float inv1, float i2, float is, float gl, float gr,
                                                               float sub, float sync)   /* hard-synced high osc */
{
    float ph1 = t->ph1, pm = t->pm, ps = t->ps, phs = t->phs, si2 = i2 * sync;
    const float om1 = 1.0f - i1;
    uint32_t j;
    if (w1 == 1) { ph1 += 0.5f; if (ph1 >= 1.0f) ph1 -= 1.0f; }
    if (sub > 0.0f) {
        for (j = 0; j < h; j++) {
            float y, y2, m = pm + i2;
            if (m >= 1.0f) {
                m -= 1.0f;
                ps = m * sync;
            }
            pm = m;
            y2 = w2 == 0 ? fm_sin_turns(ps) : w2 == 1 ? 2.0f * ps - 1.0f : (ps < 0.5f ? 1.0f : -1.0f);
            ps += si2;
            if (ps >= 1.0f)
                ps -= (float)(int32_t)ps;
            y = st_osc_fast(w1, &ph1, i1, inv1, om1) + y2 * 0.7f + (phs < 0.5f ? sub : -sub);
            phs += is;
            if (phs >= 1.0f)
                phs -= 1.0f;
            xl[j] += y * gl;
            xr[j] += y * gr;
        }
        t->phs = phs;
    } else {
        for (j = 0; j < h; j++) {
            float y, y2, m = pm + i2;
            if (m >= 1.0f) {
                m -= 1.0f;
                ps = m * sync;
            }
            pm = m;
            y2 = w2 == 0 ? fm_sin_turns(ps) : w2 == 1 ? 2.0f * ps - 1.0f : (ps < 0.5f ? 1.0f : -1.0f);
            ps += si2;
            if (ps >= 1.0f)
                ps -= (float)(int32_t)ps;
            y = st_osc_fast(w1, &ph1, i1, inv1, om1) + y2 * 0.7f;
            xl[j] += y * gl;
            xr[j] += y * gr;
        }
    }
    if (w1 == 1) { ph1 -= 0.5f; if (ph1 < 0.0f) ph1 += 1.0f; }
    t->ph1 = ph1, t->pm = pm, t->ps = ps;
}

/* Division-free C1-smooth cubic soft-clip (3 muls, 0 divides; odd-symmetric, zero DC) */
static inline float stab_tanhf(float x)
{
    float u = fm_clampf(x, -1.5f, 1.5f);
    return u - u * u * u * (4.0f / 27.0f);
}

/* 1-pole ~325 Hz HPF at 22.05 kHz (reuses dc state: blocks DC, clears <200 Hz mud, tames 400 Hz boxiness) */
static inline float stab_hpf(fx_dc_t *d, float x)
{
    float y = 0.915f * (d->y1 + x - d->x1);
    d->x1 = x;
    d->y1 = fm_flush(y);
    return y;
}

/* the voices at half the rate (HF: 22.05 kHz): each note panned into stereo L/R, stereo chord low-pass and level;
 * stereo peak-linked limiter, notch, ~325 Hz HPF, tanh drive, stereo ensemble chorus, air shelf, then 2x linear up */
#define HF (FX_FS * 0.5f)
#define ST_LIM 0.55f                      /* clean limiter ceiling before drive (zero distortion at unity gain) */
void stab_block_stereo(stab_t *v, float *out_l, float *out_r, uint32_t n)
{
    const stab_sound_t *p = &v->p;
    uint32_t o, j;
    int k, i, w1 = STAB_W[p->waves % STAB_NWAVES][0], w2 = STAB_W[p->waves % STAB_NWAVES][1];
    float sync = fm_clampf(p->sync, 1.0f, 8.0f), sub = p->sub, gain = fm_db2lin(p->level) * 0.52f, lmod = 0.0f;
    float rel = p->rel * 0.001f, q = fm_clampf(p->q, 0.5f, 12.0f), inv_q = 1.0f / q;
    float drv_c = fm_clampf(p->drive, 1.0f, 10.0f);
    int notch_on = p->notch >= 100.0f, synced = sync > 1.01f;
    float spt0, lph_denom, lph_inc16;
    if (drv_c != v->last_drive) {
        v->drv.k = fm_maxf(drv_c, 0.01f);
        v->drv.norm = 1.0f / stab_tanhf(v->drv.k);
        v->last_drive = drv_c;
    }
    if (!v->v[0].on && !v->v[1].on && !v->v[2].on && v->ens_quiet >= STAB_ENS_N * 2u) {
        for (j = 0; j < n; j++)
            out_l[j] = out_r[j] = 0.0f;
        v->shown_amp = 0.0f;
        v->hl = v->hr = 0.0f;
        return;
    }
    spt0 = v->spt > 1.0f ? v->spt : FX_FS * 60.0f / (170.0f * 24.0f);
    lph_denom = spt0 * (float)STAB_LRATE_TK[p->lrate % STAB_NLRATES];
    lph_inc16 = (float)ST_K / lph_denom;
    for (o = 0; o < n; o += ST_K) {
        uint32_t m = n - o < ST_K ? n - o : ST_K, h = m / 2u;
        float mix_l[ST_K / 2u], mix_r[ST_K / 2u], xl[ST_K / 2u], xr[ST_K / 2u];
        if (!h) {
            out_l[o] = v->hl;
            out_r[o] = v->hr;
            break;
        }
        /* the noise: a new target at its rate, approached smoothly (Roar's noise, not an LFO) */
        v->nzph += p->nrate * (float)m * (1.0f / FX_FS);
        if (v->nzph >= 1.0f) {
            v->nzph -= fm_floorf(v->nzph);
            v->nzt = st_rand(v);
        }
        v->nz += (v->nzt - v->nz) * fm_minf(1.0f, p->nrate * (float)m * (4.0f / FX_FS));
        {   /* the LFO: on by its share of a cycle (stopped: at the last tempo), smoothed a little (the square's and
             * random's steps: no clicks) */
            float l;
            v->lph += m == ST_K ? lph_inc16 : (float)m / lph_denom;
            if (v->lph >= 1.0f) {
                v->lph -= 1.0f;
                if (v->lph >= 1.0f)
                    v->lph = 0.0f;
                if (p->lwave == STAB_LRAND)
                    v->lv = st_rand(v);
            }
            l = p->lwave == STAB_LRAND ? v->lv : stab_lfo_at(p->lwave, v->lph);
            v->lsm += (l - v->lsm) * 0.3f;
            v->shown_lfo = v->lsm, v->shown_lph = v->lph;
            lmod = p->ldepth * 0.5f * v->lsm + v->xoct;   /* (+ the LFO page's, routed to PADS) */
        }
        if (notch_on) {
            float hz = fm_clampf(p->notch * fm_exp2f(p->ndepth * v->nz), 40.0f, 9000.0f);
            fx_svf_set_r(&v->notch, hz * 2.0f, 1.0f / 0.9f);   /* (fx's filters think 44.1 kHz: at half the rate, twice) */
            v->notch_r.g = v->notch.g;
            v->notch_r.r = v->notch.r;
            v->notch_r.h = v->notch.h;
            v->shown_notch = hz;
        } else
            v->shown_notch = 0.0f;
        for (j = 0; j < h; j++)
            mix_l[j] = mix_r[j] = 0.0f;
        for (k = 0; k < STAB_SLOTS; k++) {
            stab_voice_t *s = &v->v[k];
            float wob, wf, inv_wf, cut, a = 0.0f;
            if (!s->on)
                continue;
            if (s->gate) {
                s->gate = s->gate > m ? s->gate - m : 0u;
                if (!s->gate)
                    env_release(&s->amp, rel);
            }
            s->wph += 0.21f * (float)m * (1.0f / FX_FS);
            if (s->wph >= 1.0f)
                s->wph -= 1.0f;
            wob = fm_sin_turns(s->wph) * p->drift * 0.3f;
            {   /* |wob| <= 12 ct -> |u| <= 0.007: quadratic Taylor for 2^(+-wob/1200) is < 1 ULP, zero exp2f/divide */
                float u = wob * 0.00057762265f, u2 = 0.5f * u * u;
                wf = 1.0f + u + u2;
                inv_wf = 1.0f - u + u2;
            }
            for (j = 0; j < h; j++)
                xl[j] = xr[j] = 0.0f;
            for (i = 0; i < s->n; i++) {  /* the notes' oscillators (base inc & reciprocal precomputed at note-on) */
                stab_note_t *t = &s->nt[i];
                float i1 = t->b1 * wf, inv1 = t->inv_b1 * inv_wf;
                float i2 = t->b2 * inv_wf, inv2 = t->inv_b2 * wf, is;
                float g = t->g * 0.5f, gl = g * t->gl, gr = g * t->gr;
                if (i1 > 0.45f) i1 = 0.45f, inv1 = 1.0f / 0.45f;
                if (i2 > 0.45f) i2 = 0.45f, inv2 = 1.0f / 0.45f;
                is = i1 * 0.5f;
                if (synced) switch (w1 * 3 + w2) {
                case 4: st_note_sync(t, xl, xr, h, 1, 1, i1, inv1, i2, is, gl, gr, sub, sync); break;
                case 5: st_note_sync(t, xl, xr, h, 1, 2, i1, inv1, i2, is, gl, gr, sub, sync); break;
                case 7: st_note_sync(t, xl, xr, h, 2, 1, i1, inv1, i2, is, gl, gr, sub, sync); break;
                case 8: st_note_sync(t, xl, xr, h, 2, 2, i1, inv1, i2, is, gl, gr, sub, sync); break;
                case 3: st_note_sync(t, xl, xr, h, 1, 0, i1, inv1, i2, is, gl, gr, sub, sync); break;
                case 2: st_note_sync(t, xl, xr, h, 0, 2, i1, inv1, i2, is, gl, gr, sub, sync); break;
                default: st_note_sync(t, xl, xr, h, w1, w2, i1, inv1, i2, is, gl, gr, sub, sync); break;
                }
                else switch (w1 * 3 + w2) {   /* (the waves fixed per call: the loop without their branches) */
                case 4: st_note(t, xl, xr, h, 1, 1, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                case 5: st_note(t, xl, xr, h, 1, 2, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                case 7: st_note(t, xl, xr, h, 2, 1, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                case 8: st_note(t, xl, xr, h, 2, 2, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                case 3: st_note(t, xl, xr, h, 1, 0, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                case 2: st_note(t, xl, xr, h, 0, 2, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                default: st_note(t, xl, xr, h, w1, w2, i1, inv1, i2, inv2, is, gl, gr, sub); break;
                }
            }
            cut = p->cut * fm_exp2f(p->env * s->fenv.v * (0.4f + 0.6f * s->vel) + lmod);
            fx_svf_set_r(&s->flt, fm_clampf(cut, 30.0f, 9000.0f) * 2.0f, inv_q);
            env_advance(&s->fenv, m);
            {
                const float fg = s->flt.g, fr = s->flt.r, fh = s->flt.h;
                float fs1 = s->flt.s1, fs2 = s->flt.s2;
                float rs1 = s->flt_r.s1, rs2 = s->flt_r.s2;
                if (s->amp.seg == 2 && s->amp.t + (float)m < 0.9f * s->amp.dur) {
                    const float ak = s->amp.k, k2 = ak * (2.0f - ak), ato = s->amp.to;
                    float av = s->amp.v;
                    for (j = 0; j < h; j++) {
                        float hp, bp, lp;
                        av += (ato - av) * k2;
                        hp = (xl[j] - fr * fs1 - fg * fs1 - fs2) * fh;
                        bp = fg * hp + fs1;
                        fs1 = fg * hp + bp;
                        lp = fg * bp + fs2;
                        fs2 = fg * bp + lp;
                        mix_l[j] += lp * av;

                        hp = (xr[j] - fr * rs1 - fg * rs1 - rs2) * fh;
                        bp = fg * hp + rs1;
                        rs1 = fg * hp + bp;
                        lp = fg * bp + rs2;
                        rs2 = fg * bp + lp;
                        mix_r[j] += lp * av;
                    }
                    s->amp.v = av;
                    s->amp.t += (float)m;
                    a = av;
                } else if (s->amp.seg == 0) {
                    const float av = s->amp.v;
                    for (j = 0; j < h; j++) {
                        float hp, bp, lp;
                        hp = (xl[j] - fr * fs1 - fg * fs1 - fs2) * fh;
                        bp = fg * hp + fs1;
                        fs1 = fg * hp + bp;
                        lp = fg * bp + fs2;
                        fs2 = fg * bp + lp;
                        mix_l[j] += lp * av;

                        hp = (xr[j] - fr * rs1 - fg * rs1 - rs2) * fh;
                        bp = fg * hp + rs1;
                        rs1 = fg * hp + bp;
                        lp = fg * bp + rs2;
                        rs2 = fg * bp + lp;
                        mix_r[j] += lp * av;
                    }
                    a = av;
                } else {
                    for (j = 0; j < h; j++) { /* the chord's low-pass and level (amp ticks twice: 44.1 kHz's) */
                        float e, hp, bp, lp;
                        env_tick(&s->amp);
                        e = env_tick(&s->amp);
                        hp = (xl[j] - fr * fs1 - fg * fs1 - fs2) * fh;
                        bp = fg * hp + fs1;
                        fs1 = fg * hp + bp;
                        lp = fg * bp + fs2;
                        fs2 = fg * bp + lp;
                        mix_l[j] += lp * e;

                        hp = (xr[j] - fr * rs1 - fg * rs1 - rs2) * fh;
                        bp = fg * hp + rs1;
                        rs1 = fg * hp + bp;
                        lp = fg * bp + rs2;
                        rs2 = fg * bp + lp;
                        mix_r[j] += lp * e;
                        a = e;
                    }
                }
                s->flt.s1 = fm_flush(fs1); s->flt.s2 = fm_flush(fs2);
                s->flt_r.s1 = fm_flush(rs1); s->flt_r.s2 = fm_flush(rs2);
            }
            if (!s->gate && s->amp.seg == 0 && s->amp.v < 1e-3f)   /* (-60 dB: let go; its CPU back) */
                s->on = 0;
            if (s->age + 1u == v->age) {  /* (the newest: shown) */
                v->shown_cut = cut;
                v->shown_amp = a;
            }
        }
        {                                 /* stereo peak-linked limiter before drive: same gain on L/R so image never tilts */
            float pk = 0.0f, g0 = v->lg, g1, dg, cg;
            for (j = 0; j < h; j++) {
                float p_lr = fm_maxf(fm_fabsf(mix_l[j]), fm_fabsf(mix_r[j]));
                pk = fm_maxf(pk, p_lr);
            }
            v->lim = pk > v->lim ? pk : v->lim * 0.9986f;   /* (at once up; down in about 250 ms) */
            g1 = v->lim > ST_LIM ? ST_LIM / v->lim : 1.0f;
            dg = (g1 - g0) * (h == ST_K / 2u ? (1.0f / (float)(ST_K / 2u)) : (1.0f / (float)h));
            cg = g0;
            for (j = 0; j < h; j++) {     /* (the gain moving across the h samples: no step) */
                cg += dg;
                mix_l[j] *= cg;
                mix_r[j] *= cg;
            }
            v->lg = g1;
        }
        if (notch_on) {
            const float ng = v->notch.g, nr = v->notch.r, nh = v->notch.h;
            float ns1 = v->notch.s1, ns2 = v->notch.s2;
            float nrs1 = v->notch_r.s1, nrs2 = v->notch_r.s2;
            for (j = 0; j < h; j++) {
                float hp, bp, lp;
                hp = (mix_l[j] - nr * ns1 - ng * ns1 - ns2) * nh;
                bp = ng * hp + ns1;
                ns1 = ng * hp + bp;
                lp = ng * bp + ns2;
                ns2 = ng * bp + lp;
                mix_l[j] = lp + hp;

                hp = (mix_r[j] - nr * nrs1 - ng * nrs1 - nrs2) * nh;
                bp = ng * hp + nrs1;
                nrs1 = ng * hp + bp;
                lp = ng * bp + nrs2;
                nrs2 = ng * bp + lp;
                mix_r[j] = lp + hp;
            }
            v->notch.s1 = fm_flush(ns1); v->notch.s2 = fm_flush(ns2);
            v->notch_r.s1 = fm_flush(nrs1); v->notch_r.s2 = fm_flush(nrs2);
        }
        {   /* Juno-106 / JV-1080 style stereo ensemble chorus: quadrature 0.45 Hz LFO, 1.9..5.0 ms taps at 22.05 kHz */
            const float ens_s = fm_sin_turns(v->ens_ph);
            const float ens_c = fm_sin_turns(v->ens_ph + 0.25f);
            const float ens_w = 34.0f * (FM_TWO_PI * 0.45f / HF);
            const float dk = v->drv.k, dnorm = v->drv.norm;
            float dl = 76.0f + 34.0f * ens_s, dr = 76.0f - 34.0f * ens_c;
            float ddl = ens_w * ens_c, ddr = ens_w * ens_s;
            float dc_x1 = v->dc.x1, dc_y1 = v->dc.y1, dcr_x1 = v->dc_r.x1, dcr_y1 = v->dc_r.y1;
            float air_l = v->air_l, air_r = v->air_r, hl = v->hl, hr = v->hr;
            int16_t *ens_l = v->ens_l, *ens_r = v->ens_r;
            uint8_t w = v->ens_w;
            v->ens_ph += 0.45f * (float)m * (1.0f / FX_FS);
            if (v->ens_ph >= 1.0f)
                v->ens_ph -= 1.0f;
            for (j = 0; j < h; j++) {
                float yl = mix_l[j], yr = mix_r[j], wl, wr;
                uint32_t di;
                uint8_t i0, i1;
                float fr;
                dc_y1 = 0.915f * (dc_y1 + yl - dc_x1);
                dc_x1 = yl;
                dcr_y1 = 0.915f * (dcr_y1 + yr - dcr_x1);
                dcr_x1 = yr;
                yl = stab_tanhf(dk * dc_y1) * dnorm;
                yr = stab_tanhf(dk * dcr_y1) * dnorm;

                ens_l[w] = (int16_t)fm_clampf(yl * 16384.0f, -32767.0f, 32767.0f);
                ens_r[w] = (int16_t)fm_clampf(yr * 16384.0f, -32767.0f, 32767.0f);

                di = (uint32_t)dl;
                fr = dl - (float)di;
                i0 = (uint8_t)((w - di) & (STAB_ENS_N - 1u));
                i1 = (uint8_t)((i0 - 1u) & (STAB_ENS_N - 1u));
                wl = ((float)ens_l[i0] + fr * (float)(ens_l[i1] - ens_l[i0])) * (1.0f / 16384.0f);

                di = (uint32_t)dr;
                fr = dr - (float)di;
                i0 = (uint8_t)((w - di) & (STAB_ENS_N - 1u));
                i1 = (uint8_t)((i0 - 1u) & (STAB_ENS_N - 1u));
                wr = ((float)ens_r[i0] + fr * (float)(ens_r[i1] - ens_r[i0])) * (1.0f / 16384.0f);

                w = (uint8_t)((w + 1u) & (STAB_ENS_N - 1u));
                dl += ddl;
                dr += ddr;

                /* unity-RMS cross-fed stereo ensemble blend + output gain */
                yl = (0.82f * yl + 0.24f * wr) * gain;
                yr = (0.82f * yr + 0.24f * wl) * gain;

                /* 1-pole high-frequency air shelf (+2.5..+2.9 dB at 4..10 kHz) to counter 2x linear upsample droop */
                air_l += 0.45f * (yl - air_l);
                air_r += 0.45f * (yr - air_r);
                yl += 0.55f * (yl - air_l);
                yr += 0.55f * (yr - air_r);

                out_l[o + 2u * j] = 0.5f * (hl + yl);
                out_l[o + 2u * j + 1u] = yl;
                hl = yl;

                out_r[o + 2u * j] = 0.5f * (hr + yr);
                out_r[o + 2u * j + 1u] = yr;
                hr = yr;
            }
            v->dc.x1 = dc_x1; v->dc.y1 = fm_flush(dc_y1);
            v->dc_r.x1 = dcr_x1; v->dc_r.y1 = fm_flush(dcr_y1);
            v->air_l = fm_flush(air_l); v->air_r = fm_flush(air_r);
            v->hl = hl; v->hr = hr;
            v->ens_w = w;
        }
        if (v->v[0].on || v->v[1].on || v->v[2].on)
            v->ens_quiet = 0u;
        else if (v->ens_quiet < STAB_ENS_N * 2u)
            v->ens_quiet = (uint16_t)(v->ens_quiet + h);
        if (m & 1u) {
            out_l[o + 2u * h] = v->hl;
            out_r[o + 2u * h] = v->hr;
        }
    }
}

void stab_block(stab_t *v, float *out, uint32_t n)
{
    uint32_t o, j;
    for (o = 0; o < n; o += ST_K) {
        uint32_t m = n - o < ST_K ? n - o : ST_K;
        float l[ST_K], r[ST_K];
        stab_block_stereo(v, l, r, m);
        for (j = 0; j < m; j++)
            out[o + j] = 0.5f * (l[j] + r[j]);
    }
}
