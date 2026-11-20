/* midiclock's test on the Mac: cc -O2 -o /tmp/t test_midiclock.c -lm && /tmp/t
 * A made-up clock at several tempos, each tick arriving up to J us late (USB, the 1 kHz tick), run through the calls
 * an app makes; checks the tempo, the phase (the render's clock against the true one, in ms) and Start / Stop. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#define PLAT_TICKS_PER_US 24u
#include "midiclock.c"

static int fails;
static uint32_t ts(double us) { return (uint32_t)fmod(us * 24.0, 4294967296.0); }   /* the timer: it wraps every 179 s */
static double T0;                                  /* each run's start: time goes on between runs */
static void check(int ok, const char *what) { printf("  %s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }

static void run(float bpm, float jitter_us)
{
    double us_tick = 60e6 / bpm / 24.0, t = T0, next_tick = T0 + 1000.0, start_at = 0.0;
    double sample_us = 1e6 / 44100.0, worst = 0.0, sum = 0.0;
    uint32_t k = 0, blocks = 0, measured = 0;
    int started = 0;
    mc_midi(0xFC00u, ts(t));       /* (a clean slate: Stop) */
    printf("%.0f BPM, jitter up to %.0f us\n", bpm, jitter_us);
    while (next_tick < t + 96 * us_tick) {        /* a bar of clock before Start, as a DAW sends */
        mc_midi(0xF800u, ts(next_tick));
        next_tick += us_tick;
    }
    t = next_tick - us_tick / 2;
    mc_tick(ts(t));
    mc_midi(0xFA00u, ts(t));       /* Start */
    while (k < 24u * 4u * 160u) {                 /* 160 bars: long enough for precision to matter */
        double block_end = t + 256 * sample_us;
        uint32_t i;
        while (next_tick < t) {                   /* the ticks before this block, stamped late by up to jitter */
            double late = jitter_us * (rand() / (double)RAND_MAX);
            if (!started) { start_at = next_tick; started = 1; }
            mc_midi(0xF800u, ts(next_tick + (next_tick + late < t ? late : 0.0)));   /* (never after now) */
            k++;
            next_tick += us_tick;
        }
        mc_tick(ts(block_end));
        mc_block(ts(t));
        for (i = 0; i < 256; i++) {
            float f;
            int32_t w = mc_advance(&f);
            double c = w < 0 ? -1.0 : w + (double)f;
            double now = t + i * sample_us;
            if (c >= 0.0f && blocks > 8) {        /* from 50 ms after Start: how far off the true clock */
                double truth = (now - start_at) / us_tick, err_ms = (c - truth) * us_tick / 1000.0;
                sum += err_ms; measured++;
                if (fabs(err_ms) > worst) worst = fabs(err_ms);
            }
        }
        t = block_end;
        blocks++;
    }
    double mean = sum / measured;
    printf("  tempo %.2f BPM, phase %.2f ms late on average, %.2f ms at worst, jitter %u us\n", mc_bpm(), -mean,
           worst, mc_jitter_us());
    check(fabs(mc_bpm() - bpm) < 0.002 * bpm, "tempo within 0.2%");
    check(worst < 3.0 + jitter_us / 1000.0, "phase within 3 ms (plus the jitter)");
    check(mc_running(), "running");
    mc_midi(0xFC00u, ts(t));
    mc_block(ts(t));
    T0 = t + 1e6;
    check(!mc_running() && mc_advance(0) < 0, "Stop: not running, no clock");
}

int main(void)
{
    srand(1);
    run(90.0f, 0.0f);
    run(120.0f, 1000.0f);
    run(153.0f, 2000.0f);
    run(174.0f, 4000.0f);
    printf("timeout: ");
    { uint32_t b = ts(T0);
    mc_midi(0xFA00u, b); mc_midi(0xF800u, b + 24u * 1000u);
    mc_tick(b + 24u * 400000u); printf("%s", mc_running() ? "running at 0.4 s, " : "stopped early, ");
    mc_tick(b + 24u * 600000u); } printf("%s\n", mc_running() ? "FAIL still running at 0.6 s" : "stopped at 0.6 s: ok");
    fails += mc_running();
    {   /* the internal clock: 150 BPM for 10 s: exactly 150 * 24 / 6 ticks... checked as ticks counted */
        uint32_t i, j, blocks = (uint32_t)(10.0 * 44100.0 / 256.0);
        int32_t w = 0;
        mc_internal(1, 150.0f);
        check(!mc_running(), "internal: stopped when switched to");
        mc_int_run(1);
        for (i = 0; i < blocks; i++) {
            mc_block(0);
            for (j = 0; j < 256; j++)
                w = mc_advance(0);
        }
        double want = blocks * 256.0 / 44100.0 * 150.0 * 24.0 / 60.0;
        printf("internal: %d ticks in %.3f s, want %.1f\n", w, blocks * 256.0 / 44100.0, want);
        check(fabs(w - want) < 1.5, "internal: tempo exact");
        check(fabs(mc_bpm() - 150.0f) < 0.01f, "internal: mc_bpm");
        mc_midi(0xFC00u, 0);
        check(mc_running(), "internal: MIDI Stop ignored");
        mc_internal(0, 0.0f);
        check(!mc_is_internal(), "back to MIDI");
    }
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
