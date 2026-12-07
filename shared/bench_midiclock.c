/* Comprehensive MIDI clock sync test & benchmark suite for Breakage (shared/midiclock.c).
 * Inspired by hugelton/Felucca (tests/midi_drift_test.c), charlesvestal/fm1-x0x (#51),
 * and midilab/uClock.
 *
 * Build & run:
 *   cc -O2 -Wall -Wextra -o /tmp/bench_midiclock shared/bench_midiclock.c -lm && /tmp/bench_midiclock
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAT_TICKS_PER_US 24u
#include "midiclock.c"

static int g_fails = 0;
static double g_now_us = 1000000.0; /* monotonic simulation time (us) */

static uint32_t ts_us(double us)
{
    return (uint32_t)fmod(us * (double)PLAT_TICKS_PER_US, 4294967296.0);
}

static void check(int ok, const char *name)
{
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        g_fails++;
}

typedef struct {
    double mean_ms;
    double std_ms;
    double rms_ms;
    double max_ms;
    double bar1_max_ms;
    double final_drift_ms;
    double max_step_jump_ms;
    double bpm_end;
    double bpm_min_after_b1;
    double bpm_max_after_b1;
    int steady_bpm_changes;
    int backwards_steps;
} bench_res_t;

/* Simulate Ableton-style external clock:
 * - preroll_ticks: 0 for Ableton (no clocks when stopped), 96 for hardware master
 * - pause_before_s: dead gap after a previous run (tests stale ring-buffer timestamps)
 * - use_continue: 1 to resume with 0xFB instead of 0xFA
 * - usb_jitter_us: random late arrival [0..usb_jitter_us]
 * - in_audio_block_us: simulates FM-1 main_fm1.c deferring usb_poll while in_audio=1
 * - crystal_ppm: DAW vs FM-1 crystal clock mismatch in parts per million
 * - rate_hz: FM-1 I2S sample rate (44100)
 */
static bench_res_t simulate_daw(
    float bpm,
    int bars,
    int preroll_ticks,
    double pause_before_s,
    int use_continue,
    double usb_jitter_us,
    double in_audio_block_us,
    double crystal_ppm)
{
    const double sample_us = 1e6 / 44100.0;
    const double block_us = 256.0 * sample_us;
    const double daw_tick_us = (60e6 / (double)bpm / 24.0) * (1.0 + crystal_ppm * 1e-6);

    bench_res_t res;
    memset(&res, 0, sizeof res);
    res.bpm_min_after_b1 = 1e9;
    res.bpm_max_after_b1 = 0.0;

    /* Advance past dead pause (simulating stopped DAW) */
    g_now_us += pause_before_s * 1e6;
    mc_tick(ts_us(g_now_us));

    double t = g_now_us;
    if (preroll_ticks > 0) {
        for (int p = 0; p < preroll_ticks; p++) {
            mc_midi(0xF800u, ts_us(t));
            t += daw_tick_us;
        }
    }

    /* Send Start (0xFA) or Continue (0xFB) right before first tick */
    double base_ticks = use_continue ? (double)mc_n : 0.0;
    double start_t = t;
    mc_midi(use_continue ? 0xFB00u : 0xFA00u, ts_us(t));
    mc_tick(ts_us(t + 1000.0)); /* 1 ms later, before first F8 arrives! */

    double next_daw_tick = start_t + 2000.0; /* first F8 arrives 2 ms after FA/FB */
    double true_start = next_daw_tick;
    int total_ticks = bars * 96;
    int sent_ticks = 0;

    /* Pending delayed USB ticks (delivered when not blocked by in_audio) */
    double pending_at[32];
    int n_pend = 0;

    double sum_err = 0.0, sum_sq = 0.0;
    long n_meas = 0;
    double prev_c = -1.0;
    float prev_steady = -1.0f;

    /* Run block by block (256 samples = 5.805 ms) */
    double end_t = true_start + total_ticks * daw_tick_us;
    while (t < end_t) {
        double block_end = t + block_us;
        double audio_busy_end = t + in_audio_block_us;

        /* Enqueue any DAW ticks whose wire arrival falls in [t, block_end) */
        while (sent_ticks < total_ticks && next_daw_tick < block_end) {
            double jitter = usb_jitter_us * ((double)rand() / (double)RAND_MAX);
            double arrive = next_daw_tick + jitter;
            /* If it arrives during in_audio render, usb_poll defers it until audio_busy_end */
            if (in_audio_block_us > 0.0 && arrive >= t && arrive < audio_busy_end)
                arrive = audio_busy_end + 100.0; /* next 1 kHz tick after render */
            if (n_pend < 32)
                pending_at[n_pend++] = arrive;
            sent_ticks++;
            next_daw_tick += daw_tick_us;
        }

        /* Deliver any pending ticks due by start of this block (at t) */
        int keep = 0;
        for (int p = 0; p < n_pend; p++) {
            if (pending_at[p] <= t) {
                mc_midi(0xF800u, ts_us(pending_at[p]));
            } else {
                pending_at[keep++] = pending_at[p];
            }
        }
        n_pend = keep;

        mc_tick(ts_us(t));
        mc_block(ts_us(t));

        double cur_bpm = mc_bpm();
        float cur_steady = mc_bpm_steady();
        int in_bar1 = (t - true_start) < (96.0 * daw_tick_us);
        if (!in_bar1 && cur_bpm > 0.0) {
            if (cur_bpm < res.bpm_min_after_b1) res.bpm_min_after_b1 = cur_bpm;
            if (cur_bpm > res.bpm_max_after_b1) res.bpm_max_after_b1 = cur_bpm;
            if (prev_steady > 0.0f && fabs(cur_steady - prev_steady) > 1e-4f)
                res.steady_bpm_changes++;
            prev_steady = cur_steady;
        }

        for (int i = 0; i < 256; i++) {
            float f = 0.0f;
            int32_t w = mc_advance(&f);
            double now = t + i * sample_us;
            if (now < true_start + 5000.0)
                continue;
            if (w >= 0) {
                double c = (double)w + (double)f;
                if (prev_c >= 0.0) {
                    if (c < prev_c - 1e-6)
                        res.backwards_steps++;
                    double step_jump = fabs((c - prev_c) - sample_us / daw_tick_us) * daw_tick_us / 1000.0;
                    if (step_jump > res.max_step_jump_ms)
                        res.max_step_jump_ms = step_jump;
                }
                prev_c = c;

                double truth = base_ticks + (now - true_start) / daw_tick_us;
                double err_ms = (c - truth) * daw_tick_us / 1000.0;
                if (in_bar1) {
                    if (fabs(err_ms) > res.bar1_max_ms)
                        res.bar1_max_ms = fabs(err_ms);
                } else {
                    sum_err += err_ms;
                    sum_sq += err_ms * err_ms;
                    n_meas++;
                    if (fabs(err_ms) > res.max_ms)
                        res.max_ms = fabs(err_ms);
                    res.final_drift_ms = err_ms;
                }
            } else {
                /* Clock died while DAW was still playing! */
                double err_ms = 999.0;
                if (in_bar1) res.bar1_max_ms = err_ms;
                else res.max_ms = err_ms;
                res.final_drift_ms = err_ms;
            }
        }
        t = block_end;
    }

    res.bpm_end = mc_bpm();
    if (n_meas > 0) {
        res.mean_ms = sum_err / (double)n_meas;
        res.rms_ms = sqrt(sum_sq / (double)n_meas);
        double var = (sum_sq / (double)n_meas) - res.mean_ms * res.mean_ms;
        res.std_ms = var > 0.0 ? sqrt(var) : 0.0;
    }

    /* Stop DAW */
    mc_midi(0xFC00u, ts_us(t));
    mc_block(ts_us(t));
    g_now_us = t;
    return res;
}

static void print_res(const char *label, bench_res_t r)
{
    printf("  %-34s | b1=%5.2fms | mean=%+5.2fms std=%4.2fms max=%5.2fms | end=%+5.2fms | jmp=%4.2fms back=%d | fx_chg=%d | bpm=[%.2f..%.2f]\n",
           label, r.bar1_max_ms, r.mean_ms, r.std_ms, r.max_ms,
           r.final_drift_ms, r.max_step_jump_ms, r.backwards_steps,
           r.steady_bpm_changes, r.bpm_min_after_b1, r.bpm_max_after_b1);
}

int main(void)
{
    srand(42);
    printf("=== BREAKAGE MIDI CLOCK BENCHMARK SUITE ===\n\n");

    /* 1. Cold start at 160 BPM, ZERO pre-roll (Ableton default after boot) */
    printf("1. Ableton Cold Start (0 pre-roll, 160 BPM, 32 bars)\n");
    bench_res_t r1 = simulate_daw(160.0f, 32, 0, 0.0, 0, 1500.0, 3500.0, 0.0);
    print_res("cold_start_160", r1);
    check(r1.bar1_max_ms < 25.0, "Bar 1 max phase error < 25 ms (no 120 BPM stumble)");
    check(r1.rms_ms < 3.0, "Steady RMS phase error < 3.0 ms");
    check(r1.max_ms < 8.0, "Steady max phase error < 8.0 ms");
    check(r1.backwards_steps == 0, "Zero backward clock steps");

    /* 2. Stop -> 10s pause -> Start at 160 BPM (stale ring buffer bug!) */
    printf("\n2. Stop -> 10s Pause -> Start (160 BPM, stale ring test)\n");
    bench_res_t r2 = simulate_daw(160.0f, 32, 0, 10.0, 0, 1500.0, 3500.0, 0.0);
    print_res("pause10s_restart_160", r2);
    check(r2.bar1_max_ms < 15.0, "Bar 1 after 10s pause < 15 ms (no 2 BPM lurch)");
    check(r2.rms_ms < 3.0, "Steady RMS < 3.0 ms");
    check(fabs(r2.bpm_min_after_b1 - 160.0) < 2.0 && fabs(r2.bpm_max_after_b1 - 160.0) < 2.0,
          "BPM stays within +-2 BPM of 160");

    /* 3. Stop -> 5s pause -> Continue (0xFB) test! */
    printf("\n3. Stop -> 5s Pause -> Continue 0xFB (Ableton Song mode)\n");
    bench_res_t r3 = simulate_daw(160.0f, 16, 0, 5.0, 1, 1500.0, 3500.0, 0.0);
    print_res("pause5s_continue_0xFB", r3);
    check(r3.max_ms < 10.0, "Continue (0xFB) stays running and locked (not killed by 0.5s watchdog)");

    /* 4a. 20-minute endurance drift + USB jitter + FM-1 in_audio blocking + 500 ppm crystal mismatch */
    printf("\n4a. 20-Min Endurance (160 BPM, 800 bars, 4ms jitter + 4.5ms in_audio + 500ppm)\n");
    bench_res_t r4 = simulate_daw(160.0f, 800, 0, 2.0, 0, 4000.0, 4500.0, 500.0);
    print_res("endurance_20min_jitter_500ppm", r4);
    check(r4.std_ms < 0.75, "20-min phase jitter std_dev < 0.75 ms");
    check(r4.rms_ms < 3.5, "20-min RMS phase error < 3.5 ms");
    check(fabs(r4.final_drift_ms - r4.mean_ms) < 2.0, "20-min cumulative drift < 2.0 ms (zero drift)");
    check(r4.max_step_jump_ms < 0.5, "No hard phase teleports (max step jump < 0.5 ms)");
    check(r4.backwards_steps == 0, "Zero backward clock steps over 20 minutes");
    check(r4.steady_bpm_changes <= 2, "FX steady BPM changes <= 2 over 20 min (zero delay warble)");

    /* 4b. Pure crystal clock mismatch (+1000 ppm, zero jitter): proves Type-II PI eliminates lag */
    printf("\n4b. Pure Crystal Clock Mismatch (+1000 ppm, 160 BPM, 128 bars)\n");
    bench_res_t r4b = simulate_daw(160.0f, 128, 0, 1.0, 0, 0.0, 0.0, 1000.0);
    print_res("crystal_1000ppm_clean", r4b);
    check(fabs(r4b.mean_ms) < 0.10, "Type-II PI steady-state error < 0.10 ms under +1000 ppm mismatch");
    check(r4b.std_ms < 0.10, "Pure crystal mismatch std_dev < 0.10 ms");

    /* 5. Nested ISR timestamp inversion (now slightly < mc_t[last] -> unsigned underflow bug!) */
    printf("\n5. Nested TIMER5 ISR Race (mc_block now < last mc_midi timestamp)\n");
    {
        g_now_us += 2e6;
        mc_midi(0xFA00u, ts_us(g_now_us));
        for (int k = 0; k < 24; k++)
            mc_midi(0xF800u, ts_us(g_now_us + k * 15625.0));
        double t_last = g_now_us + 23.0 * 15625.0;
        /* Simulate TIMER5 stamping a tick 200 us AFTER plat_ticks24() was read in app_render */
        mc_block(ts_us(t_last - 200.0));
        float f = 0.0f;
        int32_t w = mc_advance(&f);
        double pos = w + (double)f;
        /* Should be near tick 23.0, NOT jumped ahead to 24.0 via uint32 underflow! */
        printf("  nested race pos=%.3f (expected ~23.00)\n", pos);
        check(pos >= 22.8 && pos <= 23.25, "Nested ISR timestamp inversion does not underflow/jump +1 tick");
        mc_midi(0xFC00u, ts_us(t_last + 1000.0));
        mc_block(ts_us(t_last + 1000.0));
    }

    /* 6. Live Tempo Step (120 -> 174 -> 90 BPM without stopping) */
    printf("\n6. Live Tempo Step (120 -> 174 -> 90 BPM)\n");
    {
        g_now_us += 2e6;
        double t = g_now_us;
        mc_midi(0xFA00u, ts_us(t));
        float tempos[3] = {120.0f, 174.0f, 90.0f};
        int ok_all = 1;
        for (int s = 0; s < 3; s++) {
            double tick_us = 60e6 / tempos[s] / 24.0;
            for (int k = 0; k < 192; k++) { /* 2 bars each */
                mc_midi(0xF800u, ts_us(t));
                mc_tick(ts_us(t));
                mc_block(ts_us(t));
                for (int i = 0; i < 64; i++) mc_advance(0);
                t += tick_us;
            }
            float got = mc_bpm();
            printf("  step -> %.0f BPM: locked=%.2f BPM\n", tempos[s], got);
            if (fabs(got - tempos[s]) > 1.5f) ok_all = 0;
        }
        check(ok_all, "All tempo steps lock within +-1.5 BPM within 2 bars");
        mc_midi(0xFC00u, ts_us(t));
        mc_block(ts_us(t));
        g_now_us = t;
    }

    printf("\n=== SUMMARY: %s (%d failures) ===\n", g_fails ? "FAILED" : "ALL PASSED", g_fails);
    return g_fails != 0;
}
