/* SPDX-License-Identifier: MPL-2.0 */
/* bass: the bass track's voice and sequencer (bass.h says what and why). Include once, in the app's unity build. */
#include "bass.h"

#define MS (FX_FS / 1000.0f)

/* 16ths per LFO cycle, by rate (BASS_2M..BASS_32N): agent.py's PERIOD, Tone.Time(rate) at any tempo */
const float B_PERIOD[BASS_NLFO] = {0, 32, 16, 8, 4, 2, 4.0f / 3.0f, 1, 2.0f / 3.0f, 0.5f, 0, 0, 0, 0, 0, 0, 64, 128};
const float B_INV_PERIOD[BASS_NLFO] = {0, 1.0f / 32.0f, 1.0f / 16.0f, 1.0f / 8.0f, 1.0f / 4.0f, 1.0f / 2.0f, 0.75f, 1.0f, 1.5f,
                                       2.0f, 0, 0, 0, 0, 0, 0, 1.0f / 64.0f, 1.0f / 128.0f};

float b_mtof(float m) { return 440.0f * fm_exp2f((m - 69.0f) * (1.0f / 12.0f)); }
/* a one-pole approach's coefficient for a time constant in samples (0: at once) */
static float b_coef(float samples) { return samples < 1.0f ? 1.0f : 1.0f - fm_expf(-1.0f / samples); }

/* ---- envelopes, as Tone.Envelope: a linear attack from where it is; "exponential" decay and release */
static void env_approach(bass_env_t *e, float to, float secs)
{
    e->to = to;
    e->dur = secs * FX_FS;
    e->t = 0;
    if (e->dur < 1.0f) {
        e->v = to;
        e->seg = 0;
        return;
    }
    e->k = b_coef(fm_logf(secs + 1.0f) * (1.0f / 5.29831737f) * FX_FS);   /* tc = ln(t + 1) / ln(200) s */
    {
        float r = 1.0f - e->k;
        r *= r; r *= r; r *= r; r *= r;                                    /* (1 - k)^16: exact 16-sample step */
        e->k16 = 1.0f - r;
    }
    e->seg = 2;
}
void env_attack(bass_env_t *e, float att_s, float sus, float dec_s)
{
    e->sus = sus;
    e->dec = sus < 1.0f ? dec_s : 0.0f;
    if (att_s * FX_FS < 1.0f) {
        e->v = 1.0f;
        if (e->dec > 0.0f) env_approach(e, e->sus, e->dec);
        else e->seg = 0;
        return;
    }
    e->rate = 1.0f / (att_s * FX_FS);
    e->seg = 1;
}
void env_release(bass_env_t *e, float rel_s)
{
    if (e->v > 0.0f) env_approach(e, 0.0f, rel_s);
}
float env_tick(bass_env_t *e)
{
    switch (e->seg) {
    case 1:
        e->v += e->rate;
        if (e->v >= 1.0f) {
            e->v = 1.0f;
            if (e->dec > 0.0f) env_approach(e, e->sus, e->dec);
            else e->seg = 0;
        }
        break;
    case 2:                                       /* setTargetAtTime, then at 90 % a straight line to the end */
        e->v += (e->to - e->v) * e->k;
        if (++e->t >= 0.9f * e->dur) {
            e->t = 0.1f * e->dur;
            e->rate = (e->to - e->v) / fm_maxf(e->t, 1.0f);
            e->seg = 3;
        }
        break;
    case 3:
        e->v += e->rate;
        if (--e->t <= 0.0f) {
            e->v = e->to;
            e->seg = 0;
        }
        break;
    }
    return e->v;
}
float env_advance(bass_env_t *e, uint32_t n)
{
    if (e->seg == 0)
        return e->v;
    if (e->seg == 2 && n == 16u && e->t + 16.0f < 0.9f * e->dur) {
        e->v += (e->to - e->v) * e->k16;
        e->t += 16.0f;
        return e->v;
    }
    if (e->seg == 1 && e->v + e->rate * (float)n < 1.0f) {
        e->v += e->rate * (float)n;
        return e->v;
    }
    if (e->seg == 3 && e->t > (float)n) {
        e->v += e->rate * (float)n;
        e->t -= (float)n;
        return e->v;
    }
    while (n--)
        env_tick(e);
    return e->v;
}

/* ---- oscillators: phase in turns, PolyBLEP for the steps */
static inline float blep_r(float t, float dt, float inv_dt)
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
static float wrap1(float p) { return p - fm_floorf(p); }
/* one oscillator of shape w (0 sine, 1 saw, 2 square) at phase *ph, then on by inc turns */
static float osc(int w, float *ph, float inc)
{
    float p = *ph, dt = fm_minf(fm_fabsf(inc), 0.5f), y;
    if (w == 0) y = fm_sin_turns(p);
    else {
        float inv_dt = dt > 1e-7f ? 1.0f / dt : 0.0f;
        float q = p + 0.5f;
        if (q >= 1.0f) q -= 1.0f;
        if (w == 1) y = 2.0f * q - 1.0f - blep_r(q, dt, inv_dt);
        else y = (p < 0.5f ? 1.0f : -1.0f) + blep_r(p, dt, inv_dt) - blep_r(q, dt, inv_dt);
    }
    p += inc;
    if (p >= 1.0f) p = p < 2.0f ? p - 1.0f : wrap1(p);
    else if (p < 0.0f) p = p >= -1.0f ? p + 1.0f : wrap1(p);
    *ph = p;
    return y;
}

/* ---- the LFO: Hz it adds to the cutoff (the simulator's shapeVal: 0..depth; saw down depth..0) */
float lfo_shape(int h, float f, float depth)
{
    float w;
    f = wrap1(f);
    switch (h) {
    case BASS_W_TRI: w = f < 0.25f ? 4.0f * f : f < 0.75f ? 2.0f - 4.0f * f : 4.0f * f - 4.0f; break;
    case BASS_W_SQUARE: w = f < 0.5f ? 1.0f : -1.0f; break;
    case BASS_W_SAWUP: case BASS_W_SAWDOWN: w = f < 0.5f ? 2.0f * f : 2.0f * f - 2.0f; break;
    default: w = fm_sin_turns(f);
    }
    return depth * (h == BASS_W_SAWDOWN ? 1.0f - w : 1.0f + w) * 0.5f;
}
/* threecycle's stage lengths in 16ths (the simulator's lens(): a span stretches them to fill 32, 64, 128, 256 or 512) */
void lens(const bass_sound_t *p, int L[3])
{
    int i, a, b, tot, n;
    for (i = 0; i < 3; i++) L[i] = p->s[i] ? p->s[i] : 1;
    if (p->lfo < BASS_THREE_2BAR || p->lfo > BASS_THREE_32BAR) return;
    n = 32 << (p->lfo - BASS_THREE_2BAR);
    tot = L[0] + L[1] + L[2];
    a = (int)((float)L[0] * (float)n / (float)tot + 0.5f);
    if (a < 1) a = 1;
    b = (int)((float)L[1] * (float)n / (float)tot + 0.5f);
    if (b > n - a - 1) b = n - a - 1;
    if (b < 1) b = 1;
    L[0] = a, L[1] = b, L[2] = n - a - b;
}
int stage_at(const bass_sound_t *p, int32_t s16)
{
    int L[3], tot, q;
    lens(p, L);
    tot = L[0] + L[1] + L[2];
    q = (int)(((s16 % tot) + tot) % tot);
    return q < L[0] ? 0 : q < L[0] + L[1] ? 1 : 2;
}
float bass_lfo(const bass_t *v)
{
    const bass_sound_t *p = &v->p;
    float y = 0.0f;
    int k;
    if (p->lfo == BASS_LFO_OFF || p->ldepth <= 0.0f) return 0.0f;
    if (!BASS_IS_THREE(p->lfo)) return lfo_shape(BASS_W_SINE, v->pos16 * B_INV_PERIOD[p->lfo < BASS_NLFO ? p->lfo : BASS_4N], p->ldepth);
    for (k = 0; k < 3; k++)
        if (v->three[k] > 1e-4f)
            y += v->three[k] * lfo_shape(p->h[k], v->pos16 * B_INV_PERIOD[BASS_IS_RATE(p->l[k]) ? p->l[k] : BASS_4N],
                                         p->ldepth);
    return y;
}

/* RMS-calibrated fat-stack scaling (~0.82 / sqrt(N)) so multi-voice Reeses hit filter & drive with full authority */
static const float FAT_GAIN[BASS_FAT] = {
    0.8200f, 0.5798f, 0.4734f, 0.4100f, 0.3667f, 0.3348f, 0.3099f, 0.2899f
};

/* Division-free C1-smooth cubic soft-clip (3 muls, 0 divides; matches loomfx mc_sat, unity peak at +-1.5) */
static inline float bass_tanhf(float x)
{
    float u = fm_clampf(x, -1.5f, 1.5f);
    return u - u * u * u * (4.0f / 27.0f);
}

/* Mackie-1604-style asymmetric saturation bias cached on drive change (warm 2nd + 3rd harmonics, zero DC at idle) */
static void bass_drive_update(bass_t *v, float drive)
{
    float dk, b;
    v->drv.k = fm_maxf(drive, 0.01f);
    v->drv.norm = 1.0f / bass_tanhf(v->drv.k);
    dk = v->drv.k;
    if (dk > 1.05f) {
        b = dk * (0.16f * (dk - 1.0f) / (dk + 1.5f));
        if (b > 0.55f) b = 0.55f;
        v->drv_bias = b;
        v->drv_bias0 = bass_tanhf(b);
    } else {
        v->drv_bias = 0.0f;
        v->drv_bias0 = 0.0f;
    }
}

/* ---- the sound: settings taken in the audio interrupt, between samples */
static void take(bass_t *v)
{
    const bass_sound_t *p = &v->p;
    int n, i, was = v->p.count, wasosc = v->p.osc;
    v->p = v->next;
    v->pending = 0;
    n = v->p.count < 1 ? 1 : v->p.count > BASS_FAT ? BASS_FAT : v->p.count;
    v->p.count = (uint8_t)n;
    for (i = 0; i < n; i++) {
        float c = n == 1 ? 0.0f : -0.5f * p->spread + p->spread * (float)i / (float)(n - 1);
        v->detune[i] = fm_exp2f(c * (1.0f / 1200.0f));
        if (n != was || p->osc != wasosc) v->ph[i] = (float)i / (float)n;   /* Tone: copy i at i / count of a turn */
    }
    if (n != was || p->osc != wasosc) {
        v->sph = v->mph = 0.0f;   /* a new oscillator: the sub in phase with it */
        v->flt_s1 = v->flt_s2 = 0.0f;
        v->shp_lp1 = v->shp_lp2 = 0.0f;
        v->ap1 = v->ap2 = 0.0f;
    }
    v->fatgain = FAT_GAIN[n - 1];
    v->gain = fm_db2lin(p->level);
    bass_drive_update(v, p->drive);
    fx_svf_set(&v->hpf, p->hp, fx_q_db(0.7f));
    v->qlin = p->ftype == BASS_LP ? fx_q_db(p->q) : p->q;
    v->inv_q = 1.0f / fm_clampf(v->qlin, 0.5f, 40.0f);
}

void bass_init(bass_t *v)
{
    static const bass_sound_t sine = {BASS_SINE, 1, 0, 1, 0, 0, 50, 0, 20, 0, 0, 20, BASS_LP, 9000, 0.7f, 0, 5, 100,
                                      0, BASS_LFO_OFF, 0, {BASS_4N, BASS_8N, BASS_16N}, {0, 0, 0}, {8, 4, 4},
                                      1.6f, 2, 15, 4, 0};
    uint8_t *b = (uint8_t *)v;
    uint32_t i;
    for (i = 0; i < sizeof *v; i++) b[i] = 0;
    v->f = v->ftarget = 44.0f;
    v->last16 = -1;
    v->tc1ms = b_coef(1.0f * MS);
    v->xmul = 1.0f;
    v->next = sine;
    take(v);
}

void bass_set(bass_t *v, const bass_sound_t *s)
{
    v->pending = 0;                               /* the interrupt can't take a half-written copy */
    __asm__ volatile("" ::: "memory");
    v->next = *s;
    __asm__ volatile("" ::: "memory");
    v->pending = 1;
}

/* the knobs' settings into the sound playing, now (bass_set's copy waits for the next 16th: a turn would step) */
static void live1(bass_sound_t *p, const bass_sound_t *s)
{
    p->cut = s->cut; p->q = s->q; p->eamt = s->eamt; p->edec = s->edec; p->lfo = s->lfo; p->ldepth = s->ldepth;
    p->drive = s->drive; p->sub = s->sub; p->glide = s->glide;
}
void bass_live(bass_t *v, const bass_sound_t *s)
{
    float q = v->p.ftype == BASS_LP ? fx_q_db(s->q) : s->q;
    if (v->p.drive != s->drive)
        bass_drive_update(v, s->drive);
    live1(&v->p, s);
    v->qlin = q;
    v->inv_q = 1.0f / fm_clampf(q, 0.5f, 40.0f);
    if (v->pending)
        live1(&v->next, s);
}

void bass_line(bass_t *v, const bass_note_t *notes, uint32_t n)
{
    v->nline = 0;
    __asm__ volatile("" ::: "memory");
    v->line = notes;
    __asm__ volatile("" ::: "memory");
    v->nline = (uint8_t)(n > 64u ? 64u : n);
}

void bass_note(bass_t *v, int midi, uint32_t samples)
{
    const bass_sound_t *p = &v->p;
    float f = b_mtof((float)midi);
    int legato = p->glide > 0.0f && v->last_end + (uint32_t)MS >= v->now && v->last_end != 0;
    if (legato) {
        v->ftarget = f;
        v->ftc = b_coef(p->glide * 0.5f * MS);
    } else if (p->pamt != 0.0f) {
        v->f = f * fm_exp2f(p->pamt * (1.0f / 12.0f));
        v->ftarget = f;
        v->ftc = b_coef(p->pdec * MS);
    } else
        v->f = v->ftarget = f;
    if (p->osc >= BASS_FMSINE) {
        v->mi = p->index + p->ienv;
        v->mitarget = p->index;
        v->mitc = b_coef(p->idec * MS);
    }
    env_attack(&v->fenv, p->eatt * 0.001f, p->esus, p->edec * 0.001f);
    env_attack(&v->amp, p->att * 0.001f, 1.0f, 0.0f);
    {
        float off = fm_maxf(5.0f * MS, (float)samples - p->gap * MS);
        v->off_at = v->now + (uint32_t)off;
        v->last_end = v->now + samples;
        v->playing = 1;
    }
}

void bass_clock(bass_t *v, int32_t tick, float frac, float samples_per_tick)
{
    int32_t s16;
    uint32_t i;
    if (tick < 0) {
        if (v->last16 >= 0 && v->playing) {
            env_release(&v->amp, v->p.rel * 0.001f);
            env_release(&v->fenv, 0.05f);
            v->playing = 0;
        }
        v->last16 = -1;
        return;
    }
    v->pos16 = ((float)tick + frac) * (1.0f / 6.0f);
    s16 = tick / 6;
    if (s16 == v->last16) return;
    v->last16 = s16;
    if (v->pending) take(v);
    if (BASS_IS_THREE(v->p.lfo))                  /* the stage playing: its LFO in, the others out (bass_tick, 1 ms) */
        v->three_k = (uint8_t)stage_at(&v->p, s16);
    for (i = 0; i < v->nline; i++) {
        const bass_note_t *n = &v->line[i];
        if (n->step == (uint8_t)(s16 & 31)) {
            bass_note(v, n->note + v->shift, (uint32_t)((float)n->len * 6.0f * samples_per_tick));
            break;
        }
    }
}

float bass_tick(bass_t *v)
{
    const bass_sound_t *p;
    float y, x, cut, inc;
    int i, w;
    if (v->pending) take(v);
    p = &v->p;
    v->now++;
    if (v->playing && v->now >= v->off_at) {
        env_release(&v->amp, p->rel * 0.001f);
        env_release(&v->fenv, 0.05f);
        v->playing = 0;
    }
    v->f += (v->ftarget - v->f) * v->ftc;
    inc = v->f * (1.0f / FX_FS);
    /* the oscillator */
    switch (p->osc) {
    case BASS_FATSAW: case BASS_FATSQUARE:
        w = p->osc == BASS_FATSAW ? 1 : 2;
        for (x = 0.0f, i = 0; i < p->count; i++) x += osc(w, &v->ph[i], inc * v->detune[i]);
        x *= v->fatgain;
        break;
    case BASS_FMSINE: case BASS_FMSQUARE: {
        float m;
        v->mi += (v->mitarget - v->mi) * v->mitc;
        m = osc(2, &v->mph, inc * p->harm);                     /* Tone's FM: a square modulator */
        x = osc(p->osc == BASS_FMSINE ? 0 : 2, &v->ph[0], inc * (1.0f + v->mi * m));
        break;
    }
    default:
        x = osc(p->osc == BASS_SAW ? 1 : p->osc == BASS_SQUARE ? 2 : 0, &v->ph[0], inc);
    }
    /* high-pass, then the filter: cutoff + envelope + LFO, retuned every sample (Web Audio's are a-rate) */
    x = fx_svf_hp(&v->hpf, x);
    for (i = 0; i < 3; i++) v->three[i] += ((i == v->three_k && BASS_IS_THREE(p->lfo) ? 1.0f : 0.0f) - v->three[i]) * v->tc1ms;
    cut = (p->cut + env_tick(&v->fenv) * p->eamt + bass_lfo(v)) * v->xmul;
    fx_svf_set_r(&v->flt, cut, v->inv_q);
    x = p->ftype == BASS_LP ? fx_svf_lp(&v->flt, x) : fx_svf_bp(&v->flt, x) * v->flt.r;   /* Web Audio's band-pass: 0 dB peak */
    x = (bass_tanhf(v->drv.k * x + v->drv_bias) - v->drv_bias0) * v->drv.norm;
    x = fx_dc(&v->dc, x);
    /* the sub, clean, then the amp */
    x += p->sub * osc(0, &v->sph, inc);
    y = x * env_tick(&v->amp) * v->gain;
    return y;
}

/* sub-block bass renderer (16-sample k-rate filter/LFO/pitch, register-local oscillator phases and SVF states).
 * When out_r == 0 (mono mode), skips all side-channel computation; in stereo mode, (out_l + out_r) * 0.5 == mono. */
static void bass_sub(bass_t *v, float *out_l, float *out_r, uint32_t m)
{
    const bass_sound_t *p = &v->p;
    float buf[16], sbuf[16], f_avg;
    uint32_t j;
    int i;
    if (v->amp.seg == 0 && v->amp.v < 1e-6f && !v->playing) {
        float inc_m;
        if (v->f != v->ftarget) {
            float fsum = 0.0f;
            if (v->ftc >= 1.0f) {
                v->f = v->ftarget;
                fsum = v->f * (float)m;
            } else {
                for (j = 0; j < m; j++) {
                    v->f += (v->ftarget - v->f) * v->ftc;
                    fsum += v->f;
                }
            }
            inc_m = fsum * (1.0f / FX_FS);
        } else {
            inc_m = v->f * (float)m * (1.0f / FX_FS);
        }
        for (i = 0; i < p->count; i++)
            v->ph[i] = wrap1(v->ph[i] + inc_m * v->detune[i]);
        v->sph = wrap1(v->sph + inc_m);
        if (p->osc >= BASS_FMSINE)
            v->mph = wrap1(v->mph + inc_m * p->harm);
        env_advance(&v->fenv, m);
        v->now += m;
        for (j = 0; j < m; j++)
            out_l[j] = 0.0f;
        if (out_r)
            for (j = 0; j < m; j++)
                out_r[j] = 0.0f;
        return;
    }
    /* advance pitch over m samples using exact average frequency so cumulative oscillator phase never drifts */
    if (v->f != v->ftarget) {
        if (v->ftc >= 1.0f) {
            v->f = v->ftarget;
            f_avg = v->f;
        } else {
            float fsum = 0.0f;
            for (j = 0; j < m; j++) {
                v->f += (v->ftarget - v->f) * v->ftc;
                fsum += v->f;
            }
            if (fm_fabsf(v->ftarget - v->f) < 1e-4f)
                v->f = v->ftarget;
            f_avg = fsum * (m == 16u ? (1.0f / 16.0f) : 1.0f / (float)m);
        }
    } else {
        f_avg = v->f;
    }
    if (BASS_IS_THREE(p->lfo)) {
        float k3 = 1.0f - (1.0f - v->tc1ms) * (1.0f - v->tc1ms);
        k3 = 1.0f - (1.0f - k3) * (1.0f - k3);
        if (m == 16u) {
            float r = 1.0f - k3;
            r *= r; r *= r;
            k3 = 1.0f - r;
            for (i = 0; i < 3; i++)
                v->three[i] += ((i == v->three_k ? 1.0f : 0.0f) - v->three[i]) * k3;
        } else {
            for (j = 0; j < m; j++)
                for (i = 0; i < 3; i++)
                    v->three[i] += ((i == v->three_k ? 1.0f : 0.0f) - v->three[i]) * v->tc1ms;
        }
    }
    {
        float inc = f_avg * (1.0f / FX_FS);
        float fe0 = v->fenv.v;
        float fe1 = env_advance(&v->fenv, m);
        float fe = 0.5f * (fe0 + fe1);
        float cut = (p->cut + fe * p->eamt + bass_lfo(v)) * v->xmul;
        const int do_fat_s = (out_r != 0 && (p->osc == BASS_FATSAW || p->osc == BASS_FATSQUARE) &&
                              p->count >= 2 && p->spread > 0.0f);
        const int do_fm_s = (out_r != 0 && (p->osc == BASS_FMSINE || p->osc == BASS_FMSQUARE));
        v->shown_cut = cut;
        fx_svf_set_r(&v->flt, cut, v->inv_q);
        /* 1. oscillators: outer loop per stack voice so phases stay in registers across all m samples */
        switch (p->osc) {
        case BASS_FATSAW:
            for (j = 0; j < m; j++) buf[j] = 0.0f;
            if (do_fat_s)
                for (j = 0; j < m; j++) sbuf[j] = 0.0f;
            for (i = 0; i < p->count; i++) {
                float ph = v->ph[i];
                float di = inc * v->detune[i];
                float dt = fm_minf(di, 0.5f), inv_dt = dt > 1e-7f ? 1.0f / dt : 0.0f;
                if (do_fat_s) {
                    if (i & 1) {
                        for (j = 0; j < m; j++) {
                            float q = ph + 0.5f, y;
                            if (q >= 1.0f) q -= 1.0f;
                            y = 2.0f * q - 1.0f - blep_r(q, dt, inv_dt);
                            buf[j] += y;
                            sbuf[j] -= y;
                            ph += di;
                            if (ph >= 1.0f) ph -= 1.0f;
                        }
                    } else {
                        for (j = 0; j < m; j++) {
                            float q = ph + 0.5f, y;
                            if (q >= 1.0f) q -= 1.0f;
                            y = 2.0f * q - 1.0f - blep_r(q, dt, inv_dt);
                            buf[j] += y;
                            sbuf[j] += y;
                            ph += di;
                            if (ph >= 1.0f) ph -= 1.0f;
                        }
                    }
                } else {
                    for (j = 0; j < m; j++) {
                        float q = ph + 0.5f;
                        if (q >= 1.0f) q -= 1.0f;
                        buf[j] += 2.0f * q - 1.0f - blep_r(q, dt, inv_dt);
                        ph += di;
                        if (ph >= 1.0f) ph -= 1.0f;
                    }
                }
                v->ph[i] = ph;
            }
            {
                float fg = v->fatgain;
                for (j = 0; j < m; j++) buf[j] *= fg;
                if (do_fat_s)
                    for (j = 0; j < m; j++) sbuf[j] *= fg;
            }
            break;
        case BASS_FATSQUARE:
            for (j = 0; j < m; j++) buf[j] = 0.0f;
            if (do_fat_s)
                for (j = 0; j < m; j++) sbuf[j] = 0.0f;
            for (i = 0; i < p->count; i++) {
                float ph = v->ph[i];
                float di = inc * v->detune[i];
                float dt = fm_minf(di, 0.5f), inv_dt = dt > 1e-7f ? 1.0f / dt : 0.0f;
                if (do_fat_s) {
                    if (i & 1) {
                        for (j = 0; j < m; j++) {
                            float q = ph + 0.5f, y;
                            if (q >= 1.0f) q -= 1.0f;
                            y = (ph < 0.5f ? 1.0f : -1.0f) + blep_r(ph, dt, inv_dt) - blep_r(q, dt, inv_dt);
                            buf[j] += y;
                            sbuf[j] -= y;
                            ph += di;
                            if (ph >= 1.0f) ph -= 1.0f;
                        }
                    } else {
                        for (j = 0; j < m; j++) {
                            float q = ph + 0.5f, y;
                            if (q >= 1.0f) q -= 1.0f;
                            y = (ph < 0.5f ? 1.0f : -1.0f) + blep_r(ph, dt, inv_dt) - blep_r(q, dt, inv_dt);
                            buf[j] += y;
                            sbuf[j] += y;
                            ph += di;
                            if (ph >= 1.0f) ph -= 1.0f;
                        }
                    }
                } else {
                    for (j = 0; j < m; j++) {
                        float q = ph + 0.5f;
                        if (q >= 1.0f) q -= 1.0f;
                        buf[j] += (ph < 0.5f ? 1.0f : -1.0f) + blep_r(ph, dt, inv_dt) - blep_r(q, dt, inv_dt);
                        ph += di;
                        if (ph >= 1.0f) ph -= 1.0f;
                    }
                }
                v->ph[i] = ph;
            }
            {
                float fg = v->fatgain;
                for (j = 0; j < m; j++) buf[j] *= fg;
                if (do_fat_s)
                    for (j = 0; j < m; j++) sbuf[j] *= fg;
            }
            break;
        case BASS_FMSINE: case BASS_FMSQUARE: {
            float mph = v->mph, cph = v->ph[0], mi = v->mi;
            float m_inc = inc * p->harm, m_dt = fm_minf(m_inc, 0.5f), m_inv = m_dt > 1e-7f ? 1.0f / m_dt : 0.0f;
            float mit = v->mitarget, mitc = v->mitc;
            int c_sqr = p->osc == BASS_FMSQUARE;
            for (j = 0; j < m; j++) {
                float mq = mph + 0.5f, mod, cinc;
                if (mq >= 1.0f) mq -= 1.0f;
                mi += (mit - mi) * mitc;
                mod = (mph < 0.5f ? 1.0f : -1.0f) + blep_r(mph, m_dt, m_inv) - blep_r(mq, m_dt, m_inv);
                mph += m_inc;
                if (mph >= 1.0f) mph -= 1.0f;
                cinc = inc * (1.0f + mi * mod);
                buf[j] = osc(c_sqr ? 2 : 0, &cph, cinc);
            }
            v->mph = mph;
            v->ph[0] = cph;
            v->mi = mi;
            break;
        }
        case BASS_SAW: {
            float ph = v->ph[0], dt = fm_minf(inc, 0.5f), inv_dt = dt > 1e-7f ? 1.0f / dt : 0.0f;
            for (j = 0; j < m; j++) {
                float q = ph + 0.5f;
                if (q >= 1.0f) q -= 1.0f;
                buf[j] = 2.0f * q - 1.0f - blep_r(q, dt, inv_dt);
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
            }
            v->ph[0] = ph;
            break;
        }
        case BASS_SQUARE: {
            float ph = v->ph[0], dt = fm_minf(inc, 0.5f), inv_dt = dt > 1e-7f ? 1.0f / dt : 0.0f;
            for (j = 0; j < m; j++) {
                float q = ph + 0.5f;
                if (q >= 1.0f) q -= 1.0f;
                buf[j] = (ph < 0.5f ? 1.0f : -1.0f) + blep_r(ph, dt, inv_dt) - blep_r(q, dt, inv_dt);
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
            }
            v->ph[0] = ph;
            break;
        }
        default: {
            float ph = v->ph[0];
            for (j = 0; j < m; j++) {
                buf[j] = fm_sin_turns(ph);
                ph += inc;
                if (ph >= 1.0f) ph -= 1.0f;
            }
            v->ph[0] = ph;
            break;
        }
        }
        /* 2. HPF -> main SVF -> Mackie drive + DC blocker -> stereo side -> clean sub -> amp env * gain */
        {
            const float hg = v->hpf.g, hr = v->hpf.r, hh = v->hpf.h;
            float hs1 = v->hpf.s1, hs2 = v->hpf.s2;
            const float fg = v->flt.g, fr = v->flt.r, fh = v->flt.h;
            float fs1 = v->flt.s1, fs2 = v->flt.s2;
            const float dk = v->drv.k, dnorm = v->drv.norm;
            const float dbias = v->drv_bias, dbias0 = v->drv_bias0;
            float dcx1 = v->dc.x1, dcy1 = v->dc.y1;
            const float sub = p->sub, gain = v->gain;
            const int is_lp = p->ftype == BASS_LP;
            float sph = v->sph;
            float ss1 = v->flt_s1, ss2 = v->flt_s2;
            float slp1 = v->shp_lp1, slp2 = v->shp_lp2;
            float ap1 = v->ap1, ap2 = v->ap2;
            for (j = 0; j < m; j++) {
                float x = buf[j], hp, bp, lp, drv_x, env_g, side = 0.0f;
                /* high-pass */
                hp = (x - hr * hs1 - hg * hs1 - hs2) * hh;
                bp = hg * hp + hs1;
                hs1 = fm_flush(hg * hp + bp);
                lp = hg * bp + hs2;
                hs2 = fm_flush(hg * bp + lp);
                /* main filter */
                x = hp;
                hp = (x - fr * fs1 - fg * fs1 - fs2) * fh;
                bp = fg * hp + fs1;
                fs1 = fm_flush(fg * hp + bp);
                lp = fg * bp + fs2;
                fs2 = fm_flush(fg * bp + lp);
                x = is_lp ? lp : bp * fr;
                /* Mackie-style asymmetric drive + DC blocker */
                x = (bass_tanhf(dk * x + dbias) - dbias0) * dnorm;
                {
                    float y = x - dcx1 + 0.9993f * dcy1;
                    dcx1 = x;
                    dcy1 = fm_flush(y);
                    drv_x = y;
                }
                x = drv_x;
                /* mono-safe stereo side channel (strictly > 140/160 Hz, clean sub excluded) */
                if (do_fat_s) {
                    const float k140 = 870.9f / FX_FS;
                    float s = sbuf[j], shp, sbp, slp;
                    slp1 = fm_flush(slp1 + k140 * (s - slp1));
                    s -= slp1;
                    shp = (s - fr * ss1 - fg * ss1 - ss2) * fh;
                    sbp = fg * shp + ss1;
                    ss1 = fm_flush(fg * shp + sbp);
                    slp = fg * sbp + ss2;
                    ss2 = fm_flush(fg * sbp + slp);
                    s = is_lp ? slp : sbp * fr;
                    s = bass_tanhf(dk * s) * dnorm;
                    slp2 = fm_flush(slp2 + k140 * (s - slp2));
                    side = (s - slp2) * 0.40f;
                } else if (do_fm_s) {
                    const float k160 = 993.9f / FX_FS;
                    float h = drv_x, y1, y2;
                    slp1 = fm_flush(slp1 + k160 * (h - slp1));
                    h -= slp1;
                    slp2 = fm_flush(slp2 + k160 * (h - slp2));
                    h -= slp2;
                    /* 2-stage transposed DF-II allpass (~509 Hz & ~1726 Hz), unity mag, zero RAM buffer */
                    y1 = -0.93f * h + ap1;
                    ap1 = fm_flush(h + 0.93f * y1);
                    y2 = -0.78f * y1 + ap2;
                    ap2 = fm_flush(y1 + 0.78f * y2);
                    side = y2 * 0.22f;
                }
                /* clean sine sub (100% dead-center mono) */
                if (sub > 0.0f) {
                    x += sub * fm_sin_turns(sph);
                    sph += inc;
                    if (sph >= 1.0f) sph -= 1.0f;
                }
                env_g = env_tick(&v->amp) * gain;
                if (out_r) {
                    out_l[j] = (x + side) * env_g;
                    out_r[j] = (x - side) * env_g;
                } else {
                    out_l[j] = x * env_g;
                }
            }
            v->hpf.s1 = hs1; v->hpf.s2 = hs2;
            v->flt.s1 = fs1; v->flt.s2 = fs2;
            v->dc.x1 = dcx1; v->dc.y1 = dcy1;
            v->sph = sph;
            if (do_fat_s) {
                v->flt_s1 = ss1; v->flt_s2 = ss2;
                v->shp_lp1 = slp1; v->shp_lp2 = slp2;
            } else if (do_fm_s) {
                v->shp_lp1 = slp1; v->shp_lp2 = slp2;
                v->ap1 = ap1; v->ap2 = ap2;
            }
        }
    }
    v->now += m;
}

static void bass_render_block(bass_t *v, float *out_l, float *out_r, uint32_t n)
{
    uint32_t o = 0;
    if (v->pending) take(v);
    while (o < n) {
        uint32_t m = n - o;
        if (m > 16u) m = 16u;
        if (v->playing && v->now < v->off_at && v->off_at - v->now < m) {
            uint32_t pre = v->off_at - v->now;
            if (pre) {
                bass_sub(v, out_l + o, out_r ? out_r + o : 0, pre);
                o += pre;
            }
            env_release(&v->amp, v->p.rel * 0.001f);
            env_release(&v->fenv, 0.05f);
            v->playing = 0;
            continue;
        }
        if (v->playing && v->now >= v->off_at) {
            env_release(&v->amp, v->p.rel * 0.001f);
            env_release(&v->fenv, 0.05f);
            v->playing = 0;
        }
        bass_sub(v, out_l + o, out_r ? out_r + o : 0, m);
        o += m;
    }
}

void bass_block(bass_t *v, float *out, uint32_t n)
{
    bass_render_block(v, out, 0, n);
}

void bass_block_stereo(bass_t *v, float *out_l, float *out_r, uint32_t n)
{
    if (out_r == out_l) out_r = 0;
    bass_render_block(v, out_l, out_r, n);
}
