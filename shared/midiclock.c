/* SPDX-License-Identifier: MPL-2.0 */
/* midiclock (midiclock.h): Type-II PI software PLL for external MIDI clock (24 ppqn) on the FM-1.
 *
 * Design references:
 *   - hugelton/Felucca (firmware/src/midi_clock.c, tests/midi_drift_test.c):
 *       zero long-term drift anchored to wire pulse count, gap/burst rejection,
 *       and clean reset of tempo measurement on Start (0xFA) / Continue (0xFB).
 *   - charlesvestal/fm1-x0x (firmware/src/seq/sequencer.c, #51):
 *       separate jitter-suppressed steady tempo (mc_bpm_steady) for delay/FX so
 *       USB-MIDI jitter never bends echo pitch, plus gap reset.
 *   - midilab/uClock & Mutable Instruments PLLs:
 *       second-order Type-II PI phase/frequency steering via continuous rate modulation
 *       (zero backward steps, zero hard jumps, 0 ms steady-state crystal-mismatch lag).
 *   - FM-1 hardware concurrency (base/device/main_fm1.c):
 *       lock-free sequence counter snapshot between nested 1 kHz TIMER5 ISR (app_tick)
 *       and ALNK0 audio ISR (mc_block), plus signed timestamp delta preventing uint32
 *       underflow when TIMER5 preempts app_render right after plat_ticks24(). */
#include "midiclock.h"

#ifndef MC_RATE
#define MC_RATE 44100.0f                          /* output samples a second */
#endif
#ifndef MC_TPU
#define MC_TPU PLAT_TICKS_PER_US                  /* timestamp ticks a microsecond */
#endif
#define MC_Q 64u                                  /* ring size for recent 0xF8 timestamps (> 2 beats) */
#define MC_AVG 48u                                /* steady-state tempo window: 2 beats (48 clocks) */
#define MC_FAST 6u                                /* fast tempo-step window: 1/4 beat (6 clocks) */
#define MC_US_MIN 8333.0f                         /* 300 BPM (us per clock tick) */
#define MC_US_MAX 125000.0f                       /* 20 BPM (us per clock tick) */

/* ISR-written clock state, protected for lock-free reading by mc_seq (odd = writing, even = stable) */
static volatile uint32_t mc_seq;
static volatile uint32_t mc_t[MC_Q];              /* clean-window 0xF8 arrival timestamps */
static volatile uint32_t mc_win_head;             /* next write index into mc_t[] */
static volatile uint32_t mc_win_n;                /* valid contiguous timestamps in mc_t[] (0..MC_Q) */
static volatile uint32_t mc_n;                    /* wire 0xF8 ticks since Start (authoritative phase) */
static volatile uint8_t  mc_run, mc_arm;
static volatile uint8_t  mc_have_f8;
static volatile uint8_t  mc_fast_cnt;             /* consecutive ticks confirming a real tempo step */
static volatile uint32_t mc_cnt[4];               /* message counters: 0 clock, 1 Start, 2 Stop, 3 Continue */
static volatile uint32_t mc_last_t;               /* timestamp of last clock/Start/Continue (for watchdog & phase) */
static volatile uint32_t mc_prev_f8;              /* timestamp of last 0xF8 (for gap detection) */
static volatile float    mc_us = 20833.333f;      /* estimated us per clock tick (120 BPM initial default) */
static volatile uint32_t mc_jit;                  /* worst tick gap deviation over last beat (us) */

/* Beat-level steady tempo for FX (delay/echo), updated every 24 clocks with 0.5% hysteresis */
static volatile uint8_t  mc_beat_n;
static volatile float    mc_bpm_std;

/* Audio-ISR render clock: integer tick since bar 1 + fractional tick [0..1); mc_whole < 0 = stopped */
static int32_t mc_whole = -1;
static float   mc_frac;
static float   mc_step;
static float   mc_freq_trim;                      /* Type-II PI frequency integrator (dimensionless) */

/* Internal clock state */
static volatile uint8_t mc_int, mc_int_on;
static volatile float   mc_int_bpm = 120.0f;

static float mc_clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static void mc_update_tempo_isr(uint32_t now)
{
    uint32_t n = mc_win_n;
    if (n < 3u)
        return;

    uint32_t head = mc_win_head;
    uint32_t k = n - 1u;
    if (k > MC_AVG)
        k = MC_AVG;

    /* Fast tempo-step detector (Felucca-style 6-tick quarter-beat window):
     * if 3 consecutive ticks show >3% shift from current mc_us, reset the long window
     * to the recent 6 intervals so live DAW tempo changes lock in <100 ms. */
    if (k >= MC_FAST) {
        uint32_t dt6 = now - mc_t[(head - 1u - MC_FAST) % MC_Q];
        float avg6 = (float)dt6 / ((float)MC_TPU * (float)MC_FAST);
        if (avg6 >= MC_US_MIN && avg6 <= MC_US_MAX) {
            float cur = mc_us;
            float diff = avg6 > cur ? avg6 - cur : cur - avg6;
            if (diff > cur * 0.03f) {
                if (++mc_fast_cnt >= 3u) {
                    mc_win_n = MC_FAST + 1u;
                    k = MC_FAST;
                    mc_us = avg6;
                    mc_bpm_std = 60000000.0f / (24.0f * avg6);
                    mc_fast_cnt = 0;
                    return;
                }
            } else {
                mc_fast_cnt = 0;
            }
        }
    }

    /* Growing clean-window average (k = 2..48): instant cold-start lock with zero stale timestamps */
    uint32_t dtk = now - mc_t[(head - 1u - k) % MC_Q];
    float avg = (float)dtk / ((float)MC_TPU * (float)k);
    if (avg >= MC_US_MIN && avg <= MC_US_MAX) {
        if (k < 12u) {
            mc_us = avg;
            if (mc_bpm_std <= 0.0f)
                mc_bpm_std = 60000000.0f / (24.0f * avg);
        } else {
            mc_us += (avg - mc_us) * 0.15f;
        }
    }

    /* Measure peak tick-to-tick jitter over the last beat (24 ticks) when available */
    if (n >= 25u) {
        uint32_t i, worst = 0;
        float ref = mc_us;
        for (i = 0; i < 24u; i++) {
            uint32_t a = mc_t[(head - 1u - i) % MC_Q];
            uint32_t b = mc_t[(head - 2u - i) % MC_Q];
            float gap = (float)(uint32_t)(a - b) / (float)MC_TPU;
            float d = gap > ref ? gap - ref : ref - gap;
            uint32_t du = (uint32_t)d;
            if (du > worst)
                worst = du;
        }
        mc_jit = worst;
    }
}

void mc_midi(uint32_t pkt, uint32_t now)
{
    uint32_t st = (pkt >> 8) & 0xFFu;
    if (st != 0xF8u && st != 0xFAu && st != 0xFBu && st != 0xFCu)
        return;

    mc_seq++;
    if (st == 0xF8u) {                            /* Clock (24 ppqn) */
        mc_cnt[0]++;
        int32_t dt_ticks = (int32_t)(now - mc_prev_f8);
        int32_t dt_us = dt_ticks / (int32_t)MC_TPU;
        /* Reset measurement window after any pause/gap (> 0.5 s) or first ever clock */
        if (!mc_have_f8 || dt_us > 500000 || dt_us < 0) {
            mc_win_n = 0;
            mc_beat_n = 0;
            mc_fast_cnt = 0;
        }
        if (mc_arm) {                             /* First clock after Start is bar 1, beat 1 */
            mc_arm = 0;
            mc_n = 0;
            mc_run = 1;
        }
        mc_t[mc_win_head % MC_Q] = now;
        mc_win_head++;
        if (mc_win_n < MC_Q)
            mc_win_n++;
        mc_prev_f8 = now;
        mc_have_f8 = 1;
        mc_last_t = now;
        mc_n++;
        mc_update_tempo_isr(now);

        /* Beat-level steady tempo for FX delay (fm1-x0x#51): sample smoothed BPM every 24 clocks
         * with 0.5% hysteresis so USB jitter never bends delay/Space Echo pitch. */
        if (++mc_beat_n >= 24u) {
            mc_beat_n = 0u;
            if (mc_win_n >= 12u && mc_us >= MC_US_MIN && mc_us <= MC_US_MAX) {
                float b = 60000000.0f / (24.0f * mc_us);
                float d = b > mc_bpm_std ? b - mc_bpm_std : mc_bpm_std - b;
                if (mc_bpm_std <= 0.0f || d > mc_bpm_std * 0.005f)
                    mc_bpm_std = b;
            }
        }
    } else if (st == 0xFAu) {                     /* Start: reset phase & clear stale tempo window */
        mc_cnt[1]++;
        mc_arm = 1;
        mc_run = 0;
        mc_n = 0;
        mc_last_t = now;
        mc_win_n = 0;
        mc_beat_n = 0;
        mc_fast_cnt = 0;
    } else if (st == 0xFCu) {                     /* Stop */
        mc_cnt[2]++;
        mc_run = 0;
        mc_arm = 0;
        mc_win_n = 0;
        mc_beat_n = 0;
        mc_fast_cnt = 0;
    } else if (st == 0xFBu) {                     /* Continue: keep mc_n, refresh watchdog timestamp */
        mc_cnt[3]++;
        mc_arm = 0;
        mc_run = 1;
        mc_last_t = now;
        mc_win_n = 0;
        mc_beat_n = 0;
        mc_fast_cnt = 0;
    }
    mc_seq++;
}

void mc_tick(uint32_t now)
{
    if (!mc_int && mc_run && (uint32_t)(now - mc_last_t) > 500000u * MC_TPU) {
        mc_seq++;
        mc_run = 0;
        mc_win_n = 0;
        mc_beat_n = 0;
        mc_seq++;
    }
}

void mc_block(uint32_t now)
{
    if (mc_int) {                                 /* Internal crystal clock: from bar 1 when started */
        float us = 60000000.0f / 24.0f / mc_int_bpm;
        if (!mc_int_on) {
            mc_whole = -1;
            mc_freq_trim = 0.0f;
        } else if (mc_whole < 0) {
            mc_whole = 0;
            mc_frac = 0.0f;
            mc_freq_trim = 0.0f;
        }
        mc_step = 1000000.0f / (us * MC_RATE);
        return;
    }

    /* Consistent lock-free snapshot against nested 1 kHz TIMER5 ISR */
    uint8_t  run;
    uint32_t tn, last_t;
    float    est_us;
    for (;;) {
        uint32_t s1 = mc_seq;
        if (s1 & 1u)
            continue;
        run    = mc_run;
        tn     = mc_n;
        last_t = mc_last_t;
        est_us = mc_us;
        if (mc_seq == s1)
            break;
    }

    if (!run) {
        mc_whole = -1;
        mc_freq_trim = 0.0f;
        mc_step = 1000000.0f / (est_us * MC_RATE);
        return;
    }

    if (tn == 0u) {
        mc_step = 1000000.0f / (est_us * MC_RATE);
        return;
    }

    /* Signed delta prevents uint32 underflow if TIMER5 stamped a tick after plat_ticks24() */
    int32_t ds = (int32_t)(now - last_t);
    float since_us = ds > 0 ? (float)ds / (float)MC_TPU : 0.0f;
    if (since_us > est_us * 1.5f)
        since_us = est_us * 1.5f;

    int32_t tw = (int32_t)tn - 1;
    float tf = since_us / est_us;
    while (tf >= 1.0f) { tf -= 1.0f; tw++; }

    float base_step = 1000000.0f / (est_us * MC_RATE);

    if (mc_whole < 0) {                           /* Fresh Start / Continue: snap cleanly to wire phase */
        mc_whole = tw;
        mc_frac = tf;
        mc_freq_trim = 0.0f;
        mc_step = base_step;
        return;
    }

    /* Phase error in ticks (positive = render is behind wire; negative = render is ahead) */
    float err = (float)(tw - mc_whole) + (tf - mc_frac);

    if (err > 8.0f || err < -8.0f) {              /* Large external discontinuity (> 1/3 beat): hard re-lock */
        mc_whole = tw;
        mc_frac = tf;
        mc_freq_trim = 0.0f;
        mc_step = base_step;
        return;
    }

    /* Type-II PI frequency-only PLL:
     *   - Integrator (KI) eliminates steady-state phase error from crystal clock mismatch.
     *   - Proportional term (KP) pulls phase smoothly into lock without ever stepping backwards
     *     or teleporting mc_frac in discrete block jumps. */
    mc_freq_trim = mc_clampf(mc_freq_trim + err * 0.008f, -0.04f, 0.04f);
    float pull = mc_clampf(err * 0.35f, -0.15f, 0.25f);
    float scale = mc_clampf(1.0f + mc_freq_trim + pull, 0.75f, 1.35f);
    mc_step = base_step * scale;
}

int32_t mc_advance(float *frac)
{
    int32_t w = mc_whole;
    if (frac)
        *frac = mc_frac;
    if (w >= 0) {
        mc_frac += mc_step;
        while (mc_frac >= 1.0f) {
            mc_frac -= 1.0f;
            mc_whole++;
        }
    }
    return w;
}

int mc_running(void) { return mc_int ? mc_int_on : mc_run; }
int mc_armed(void) { return mc_arm; }
float mc_bpm(void) { return mc_int ? mc_int_bpm : (mc_cnt[0] && mc_us > 0.0f ? 60000000.0f / (24.0f * mc_us) : 0.0f); }
float mc_bpm_steady(void)
{
    if (mc_int)
        return mc_int_bpm;
    if (mc_bpm_std > 0.0f)
        return mc_bpm_std;
    return mc_bpm();
}
uint32_t mc_jitter_us(void) { return mc_jit; }
uint32_t mc_count(int what) { return what >= 0 && what < 4 ? mc_cnt[what] : 0u; }

void mc_internal(int on, float bpm)
{
    if (bpm >= 20.0f && bpm <= 400.0f) {
        mc_int_bpm = bpm;
        if (!mc_have_f8)
            mc_us = 60000000.0f / (24.0f * bpm);
    }
    if ((uint8_t)(on != 0) != mc_int) {           /* switch either way: stopped, nothing carried over */
        mc_seq++;
        mc_int = (uint8_t)(on != 0);
        mc_int_on = 0;
        mc_run = 0;
        mc_arm = 0;
        mc_win_n = 0;
        mc_beat_n = 0;
        mc_whole = -1;
        mc_freq_trim = 0.0f;
        mc_seq++;
    }
}

void mc_int_run(int on)
{
    if (mc_int)
        mc_int_on = (uint8_t)(on != 0);
}

int mc_is_internal(void) { return mc_int; }
