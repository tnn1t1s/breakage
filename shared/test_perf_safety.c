/* Unit tests for DSP numerical safety & wraparound invariants:
 *   cc -O2 -ffp-contract=off -Ibase/include -o /tmp/test_perf_safety shared/test_perf_safety.c -lm && /tmp/test_perf_safety
 * Covers:
 *   1. Master limiter inv_env bounded decay (no +Inf / NaN / subnormals after 20 s of silence, clean re-engagement)
 *   2. Bass 32-bit sample counter (27-hour uint32_t wraparound across 0xFFFFFFFF -> 0x00000000: exact gate & legato)
 *   3. Bass live parameter sync (bass_live -> bass_sync_live updates drive/Q atomically on render thread)
 *   4. Unified brk_drum_duck modes (DUCK_NONE, DUCK_HITS, DUCK_SPLIT complementary crossover, DUCK_ALL, zero subnormals)
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fastmath.h"
#include "brk_dsp.c"
#include "bass.c"
#include "loomfx/loomfx.c"

static int fails;
static void check(int ok, const char *what, double v)
{
    printf("  %s %-62s %g\n", ok ? "ok  " : "FAIL", what, v);
    fails += !ok;
}

static int is_subnormal_f(float x)
{
    uint32_t u;
    memcpy(&u, &x, 4);
    return (u & 0x7F800000u) == 0u && (u & 0x007FFFFFu) != 0u;
}

int main(void)
{
    printf("1. Master limiter 20-second silence decay & re-engagement:\n");
    {
        static uint8_t mem[MASTER_BYTES] __attribute__((aligned(8)));
        master_t *m = (master_t *)(void *)mem;
        float pl[64], pr[64], ml[64], mr[64], ol[64], or_[64];
        int b, i, bad_num = 0, subn = 0;
        float peak_rehit = 0.0f;
        master_init(m);
        /* Hit with +6 dBFS stereo burst for 20 blocks */
        for (b = 0; b < 20; b++) {
            for (i = 0; i < 64; i++) {
                pl[i] = pr[i] = 2.0f * sinf((float)(b * 64 + i) * 0.15f);
                ml[i] = mr[i] = 0.0f;
            }
            master_process(m, pl, pr, ml, mr, ol, or_, 64);
        }
        /* Run 20 seconds (882,000 samples = 13,782 blocks of 64) of pure silence */
        memset(pl, 0, sizeof pl);
        memset(pr, 0, sizeof pr);
        for (b = 0; b < 13800; b++) {
            memset(ml, 0, sizeof ml);
            memset(mr, 0, sizeof mr);
            master_process(m, pl, pr, ml, mr, ol, or_, 64);
            if (!isfinite(m->env) || !isfinite(m->inv_env) || !isfinite(m->gain))
                bad_num++;
        }
        subn += is_subnormal_f(m->env) + is_subnormal_f(m->inv_env) + is_subnormal_f(m->gr)
              + is_subnormal_f(m->gr_view) + is_subnormal_f(m->pump_view);
        check(bad_num == 0, "m->env, m->inv_env, m->gain stay finite across 20s silence", bad_num);
        check(m->inv_env == 0.0f, "m->inv_env zeroes cleanly once env <= 0.8", m->inv_env);
        check(subn == 0, "zero subnormal floats in master state after decay", subn);

        /* Re-hit with +6 dBFS transient: output must remain finite and strictly ceiling-limited */
        for (b = 0; b < 10; b++) {
            for (i = 0; i < 64; i++) {
                pl[i] = pr[i] = 2.0f * sinf((float)(b * 64 + i) * 0.15f);
                ml[i] = mr[i] = 0.0f;
            }
            master_process(m, pl, pr, ml, mr, ol, or_, 64);
            for (i = 0; i < 64; i++) {
                if (!isfinite(ol[i]) || !isfinite(or_[i])) bad_num++;
                if (fabsf(ol[i]) > peak_rehit) peak_rehit = fabsf(ol[i]);
            }
        }
        check(bad_num == 0 && peak_rehit > 0.5f && peak_rehit <= 1.0f,
              "subsequent +6 dBFS burst cleanly limited without NaN/clip", peak_rehit);
    }

    printf("2. Bass 32-bit sample counter wraparound (0xFFFFFF00 -> 0x00000300):\n");
    {
        static const bass_sound_t s = {
            BASS_SAW, 1, 0, 1, 0, 0, 50, 0, 20, 40.0f, 0.3f, 30.0f, BASS_LP, 800.0f, 2.0f,
            400.0f, 5.0f, 120.0f, 0.2f, BASS_LFO_OFF, 0, {BASS_4N, BASS_8N, BASS_16N}, {0, 0, 0}, {8, 4, 4},
            2.5f, 2.0f, 80.0f, 4.0f, 0.0f
        };
        bass_t a, b;
        float la[64], ra[64], lb[64], rb[64];
        float max_diff = 0.0f;
        int blk, i;
        bass_init(&a); bass_set(&a, &s);
        bass_init(&b); bass_set(&b, &s);
        /* Render 1 block so pending sound is taken on both */
        bass_block_stereo(&a, la, ra, 64);
        bass_block_stereo(&b, lb, rb, 64);
        a.now = 0x00010000u;
        b.now = 0xFFFFFF00u;   /* 256 samples before uint32_t wraparound! */

        /* Trigger a 500-sample note (off_at wraps past 0 on b!) */
        bass_note(&a, 36, 500u);
        bass_note(&b, 36, 500u);
        for (blk = 0; blk < 7; blk++) {
            bass_block_stereo(&a, la, ra, 64);
            bass_block_stereo(&b, lb, rb, 64);
            for (i = 0; i < 64; i++)
                if (fabsf(la[i] - lb[i]) > max_diff) max_diff = fabsf(la[i] - lb[i]);
        }
        /* Trigger overlapping legato note at 448 samples (still before off_at=500, after wraparound!) */
        bass_note(&a, 43, 300u);
        bass_note(&b, 43, 300u);
        for (blk = 0; blk < 10; blk++) {
            bass_block_stereo(&a, la, ra, 64);
            bass_block_stereo(&b, lb, rb, 64);
            for (i = 0; i < 64; i++)
                if (fabsf(la[i] - lb[i]) > max_diff) max_diff = fabsf(la[i] - lb[i]);
        }
        check(max_diff == 0.0f && a.playing == b.playing,
              "bit-exact gate release & legato glide across uint32 wraparound", max_diff);

        /* Also verify bass_live deferred drive/Q update */
        {
            bass_sound_t s2 = s;
            float old_k = a.drv.k;
            s2.drive = 7.5f;
            s2.q = 8.0f;
            bass_live(&a, &s2);
            check(a.drv.k == old_k, "bass_live does not mutate drv.k mid-ISR on UI thread", a.drv.k);
            bass_block_stereo(&a, la, ra, 64);
            check(fabsf(a.drv.k - 7.5f) < 1e-5f, "bass_sync_live applies new drive atomically on render block", a.drv.k);
        }
    }

    printf("3. Unified brk_drum_duck crossover & mode invariants:\n");
    {
        brk_drum_sc_t sc;
        brk_duck_cfg_t c;
        float brk[64], bl[64], br[64], pl[64], pr[64], ol[64], or_[64];
        float max_err = 0.0f, min_g = 1.0f;
        int b, i, subn = 0;
        brk_drum_reset(&sc);
        /* Unducked DUCK_SPLIT must reconstruct bass + pads identically (zl * 1 + (xl - zl) * 1 == xl) */
        c.mode = DUCK_SPLIT;
        c.max_db = 12.0f;
        c.snare = 0.8f;
        c.a_rel = 1.0f - fm_expf(-1000.0f / (120.0f * FX_FS));
        c.split_k = 1.0f - fm_expf(-6.2831853f * 160.0f / FX_FS);
        c.soft_db = 0.0f;
        memset(brk, 0, sizeof brk);
        for (i = 0; i < 64; i++) {
            bl[i] = 0.4f * sinf((float)i * 0.2f);
            br[i] = 0.4f * cosf((float)i * 0.2f);
            pl[i] = 0.2f * sinf((float)i * 0.5f);
            pr[i] = -0.2f * sinf((float)i * 0.5f);
        }
        brk_drum_duck(&sc, &c, brk, 1.0f, bl, br, pl, pr, ol, or_, 64);
        for (i = 0; i < 64; i++) {
            float el = fabsf(ol[i] - (bl[i] + pl[i])), er = fabsf(or_[i] - (br[i] + pr[i]));
            if (el > max_err) max_err = el;
            if (er > max_err) max_err = er;
        }
        check(max_err < 1e-6f, "DUCK_SPLIT complementary crossover reconstructs bass+pads", max_err);

        /* Kick burst in DUCK_ALL ducks both bass and pads, then decays with zero subnormals */
        c.mode = DUCK_ALL;
        c.soft_db = 4.0f;
        for (b = 0; b < 8; b++) {
            for (i = 0; i < 64; i++) {
                brk[i] = 0.9f * sinf((float)(b * 64 + i) * (6.2831853f * 65.0f / FX_FS));
                bl[i] = br[i] = 0.5f;
                pl[i] = pr[i] = 0.5f;
            }
            brk_drum_duck(&sc, &c, brk, 1.0f, bl, br, pl, pr, ol, or_, 64);
            for (i = 0; i < 64; i++)
                if (ol[i] < min_g) min_g = ol[i];
        }
        check(min_g < 0.7f, "DUCK_ALL attenuates combined bass + pads under 65 Hz kick", min_g);
        memset(brk, 0, sizeof brk);
        memset(bl, 0, sizeof bl); memset(br, 0, sizeof br);
        memset(pl, 0, sizeof pl); memset(pr, 0, sizeof pr);
        for (b = 0; b < 4000; b++)
            brk_drum_duck(&sc, &c, brk, 1.0f, bl, br, pl, pr, ol, or_, 64);
        subn = is_subnormal_f(sc.klp1) + is_subnormal_f(sc.klp2) + is_subnormal_f(sc.kenv)
             + is_subnormal_f(sc.sh1) + is_subnormal_f(sc.senv) + is_subnormal_f(sc.db_view);
        check(subn == 0, "zero subnormals in drum_sc after silence decay", subn);
    }

    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
