/* SPDX-License-Identifier: MPL-2.0 */
/* midiclock (midiclock.h). The tick stamps each clock tick with plat_ticks24 (us); the render runs its own clock,
 * ticks as a float, at the tempo the stamps give (averaged over the last beat, smoothed), and pulls it gently toward
 * where the stamps say the clock is: sample-accurate, at a constant delay, whatever jitter the USB adds. */
#include "midiclock.h"

#ifndef MC_RATE
#define MC_RATE 44100.0f                          /* output samples a second */
#endif
#ifndef MC_TPU
#define MC_TPU PLAT_TICKS_PER_US                  /* timestamp ticks a microsecond */
#endif
#define MC_Q 64u                                  /* the last ticks' stamps (a ring: more than two beats) */
#define MC_AVG 48u                                /* the tempo: the average gap over two beats */

static volatile uint32_t mc_t[MC_Q];              /* each tick's time */
static volatile uint32_t mc_n;                    /* ticks since Start (the next one is mc_n) */
static volatile uint32_t mc_all;                  /* ticks ever: the ring's index (the tempo is learned before Start too) */
static volatile uint8_t mc_run, mc_arm;
static volatile uint32_t mc_cnt[4];
static volatile uint32_t mc_last_t;
/* the render's clock: whole ticks since bar 1 (an integer: a float of ticks loses its step as it grows) and the
 * fraction of the tick; mc_whole < 0: not running */
static int32_t mc_whole = -1;
static float mc_frac, mc_us = 20833.3f, mc_step;   /* us a tick: 120 BPM until heard */
static volatile uint32_t mc_jit;
static volatile uint8_t mc_int, mc_int_on;        /* the internal clock: in use; running */
static volatile float mc_int_bpm = 120.0f;

void mc_midi(uint32_t pkt, uint32_t now)
{
    uint32_t st = (pkt >> 8) & 0xFFu;
    if (st == 0xF8u) {                            /* clock */
        mc_cnt[0]++;
        mc_last_t = now;
        if (mc_arm) {                             /* the first tick after Start is bar 1, beat 1 */
            mc_arm = 0;
            mc_n = 0;
            mc_run = 1;
        }
        mc_t[mc_all % MC_Q] = now;
        mc_all++;
        mc_n++;
    } else if (st == 0xFAu) {                     /* Start */
        mc_cnt[1]++;
        mc_arm = 1;
        mc_run = 0;
    } else if (st == 0xFCu) {                     /* Stop */
        mc_cnt[2]++;
        mc_run = 0;
        mc_arm = 0;
    } else if (st == 0xFBu) {                     /* Continue */
        mc_cnt[3]++;
        mc_run = 1;
    }
}

void mc_tick(uint32_t now)
{
    if (!mc_int && mc_run && now - mc_last_t > 500000u * MC_TPU)   /* no clock for 0.5 s: as a Stop */
        mc_run = 0;
}

static void mc_tempo(void)                        /* us a tick, from the last two beats' stamps */
{
    uint32_t n = mc_all, i;
    float avg;
    uint32_t worst = 0;
    if (n < MC_AVG + 2u)
        return;
    avg = (float)(uint32_t)(mc_t[(n - 1u) % MC_Q] - mc_t[(n - 1u - MC_AVG) % MC_Q]) / (float)MC_TPU / (float)MC_AVG;
    for (i = n - 24u; i < n; i++) {                /* (the jitter: the last beat's worst gap off the average) */
        float d = (float)(uint32_t)(mc_t[i % MC_Q] - mc_t[(i - 1u) % MC_Q]) / (float)MC_TPU - avg;
        uint32_t a = (uint32_t)(d < 0.0f ? -d : d);
        if (a > worst)
            worst = a;
    }
    mc_jit = worst;
    if (avg > mc_us * 1.02f || avg < mc_us * 0.98f)
        mc_us = avg;                              /* a new tempo (or the first): at once */
    else
        mc_us += (avg - mc_us) * 0.25f;           /* small changes smoothed: the tempo never flutters */
}

void mc_block(uint32_t now)
{
    uint32_t tn = mc_n, ta = mc_all;
    mc_tempo();                                   /* (learned whenever clock comes, running or not) */
    if (mc_int) {                                 /* the internal clock: its own tempo, from bar 1 when started */
        float us = 60000000.0f / 24.0f / mc_int_bpm;
        if (!mc_int_on)
            mc_whole = -1;
        else if (mc_whole < 0)
            mc_whole = 0, mc_frac = 0.0f;
        mc_step = 1000000.0f / us / MC_RATE;
        return;
    }
    if (!mc_run) {
        mc_whole = -1;
    } else if (tn) {
        float since = (float)(uint32_t)(now - mc_t[(ta - 1u) % MC_Q]) / (float)MC_TPU;
        float tf = since < mc_us ? since / mc_us : 1.0f;   /* where the stamps say: tick tn - 1, plus tf */
        int32_t tw = (int32_t)tn - 1;
        float err = (float)(tw - mc_whole) + (tf - mc_frac);   /* (small numbers: no precision lost) */
        if (mc_whole < 0 || err > 3.0f || err < -3.0f) {
            mc_whole = tw;                        /* (a start, or far off: jump) */
            mc_frac = tf;
        } else {
            mc_frac += err * 0.05f;               /* gently: the delay stays constant */
        }
        while (mc_frac >= 1.0f) { mc_frac -= 1.0f; mc_whole++; }
        while (mc_frac < 0.0f && mc_whole > 0) { mc_frac += 1.0f; mc_whole--; }
        if (mc_frac < 0.0f)
            mc_frac = 0.0f;
    }
    mc_step = 1000000.0f / mc_us / MC_RATE;       /* ticks a sample */
}

int32_t mc_advance(float *frac)
{
    int32_t w = mc_whole;
    if (frac)
        *frac = mc_frac;
    if (w >= 0) {
        mc_frac += mc_step;
        if (mc_frac >= 1.0f) {
            mc_frac -= 1.0f;
            mc_whole = w + 1;
        }
    }
    return w;
}

int mc_running(void) { return mc_int ? mc_int_on : mc_run; }
int mc_armed(void) { return mc_arm; }
float mc_bpm(void) { return mc_int ? mc_int_bpm : mc_cnt[0] && mc_us > 0.0f ? 60000000.0f / 24.0f / mc_us : 0.0f; }
uint32_t mc_jitter_us(void) { return mc_jit; }
uint32_t mc_count(int what) { return what >= 0 && what < 4 ? mc_cnt[what] : 0u; }

void mc_internal(int on, float bpm)
{
    if (bpm >= 20.0f && bpm <= 400.0f)
        mc_int_bpm = bpm;
    if ((uint8_t)(on != 0) != mc_int) {           /* a switch either way: stopped, nothing carried over */
        mc_int = (uint8_t)(on != 0);
        mc_int_on = 0;
        mc_whole = -1;
    }
}
void mc_int_run(int on)
{
    if (mc_int)
        mc_int_on = (uint8_t)(on != 0);
}
int mc_is_internal(void) { return mc_int; }
