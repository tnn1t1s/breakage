/* fx.h's test on the Mac: cc -O2 -I../base/include -o /tmp/t test_fx.c -lm && /tmp/t
 * The SVF against the RBJ biquad Web Audio uses (the same cutoff and Q: the same impulse response), the tan
 * polynomial, DC and Nyquist, stability under a cutoff swept every sample, the drive's normalisation, the smoother's
 * time constant. */
#include <math.h>
#include <stdio.h>
#include "fx.h"

static int fails;
static void check(int ok, const char *what, double v)
{
    printf("  %s %-58s %g\n", ok ? "ok  " : "FAIL", what, v);
    fails += !ok;
}

/* Web Audio's BiquadFilterNode (the spec's formulas, RBJ's cookbook), in double: type 0 lowpass, 1 bandpass,
 * 2 highpass; q linear */
static double rbj_err(int type, double hz, double q)
{
    double w = 2 * M_PI * hz / FX_FS, cw = cos(w), al = sin(w) / (2 * q), b0, b1, b2, a0 = 1 + al, a1 = -2 * cw,
           a2 = 1 - al, x1 = 0, x2 = 0, y1 = 0, y2 = 0, worst = 0, peak = 0;
    fx_svf_t s = {0};
    int n;
    if (type == 0) b0 = (1 - cw) / 2, b1 = 1 - cw, b2 = (1 - cw) / 2;
    else if (type == 1) b0 = al, b1 = 0, b2 = -al;          /* constant 0 dB peak gain: the SVF's bp * r */
    else b0 = (1 + cw) / 2, b1 = -(1 + cw), b2 = (1 + cw) / 2;
    fx_svf_set(&s, (float)hz, (float)q);
    for (n = 0; n < 4000; n++) {
        double x = n == 0 ? 1.0 : 0.0, y = (b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        float l, b, h, got;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        fx_svf_tick(&s, (float)x, &l, &b, &h);
        got = type == 0 ? l : type == 1 ? b * s.r : h;
        if (fabs(got - y) > worst) worst = fabs(got - y);
        if (fabs(y) > peak) peak = fabs(y);
    }
    return worst / peak;
}

int main(void)
{
    static const double HZ[] = {40, 150, 450, 2000, 9000, 18000};
    static const double Q[] = {0.707, 1.7, 4, 12};
    double worst = 0, e;
    int i, j, t, n;

    printf("the SVF against Web Audio's biquad (impulse response, worst error / peak):\n");
    for (t = 0; t < 3; t++)
        for (i = 0; i < 6; i++)
            for (j = 0; j < 4; j++) {
                e = rbj_err(t, HZ[i], Q[j]);
                if (e > worst) worst = e;
            }
    check(worst < 2e-3, "lp, bp, hp: 40 Hz..18 kHz, Q 0.7..12", worst);

    for (worst = 0, i = 1; i <= 450; i++) {           /* the tan polynomial, f = 0.001 .. 0.45 */
        double f = i / 1000.0;
        e = fabs(fx_tan_pi((float)f) - tan(M_PI * f)) / tan(M_PI * f);
        if (e > worst) worst = e;
    }
    check(worst < 1e-3, "tan(pi f) polynomial, relative error up to 0.45 fs", worst);

    {   /* DC through the low-pass, Nyquist through the high-pass */
        fx_svf_t s = {0};
        float l = 0, h = 0, x;
        fx_svf_set(&s, 1000, 0.707f);
        for (n = 0; n < 20000; n++) fx_svf_tick(&s, 1.0f, &l, 0, 0);
        check(fabsf(l - 1.0f) < 1e-4f, "lp passes DC at unity", l);
        fx_svf_reset(&s);
        for (n = 0; n < 20000; n++) { x = n & 1 ? -1.0f : 1.0f; fx_svf_tick(&s, x, 0, 0, &h); }
        check(fabsf(fabsf(h) - 1.0f) < 1e-3f, "hp passes Nyquist at unity", h);
    }

    {   /* stability: noise in, cutoff swept 40 Hz..18 kHz every sample at Q 40 */
        fx_svf_t s = {0};
        uint32_t r = 1;
        float l, peak = 0;
        for (n = 0; n < 441000; n++) {
            r = r * 1664525u + 1013904223u;
            fx_svf_set(&s, 40.0f * powf(450.0f, 0.5f + 0.5f * sinf(n * 0.003f)), 40.0f);
            l = fx_svf_lp(&s, (float)(int32_t)r / 2147483648.0f);
            if (!(fabsf(l) < 1e6f)) { peak = 1e30f; break; }
            if (fabsf(l) > peak) peak = fabsf(l);
        }
        check(peak < 200.0f, "swept every sample at Q 40 for 10 s: bounded (peak)", peak);
    }

    {   /* drive: tanh(kx)/tanh(k) is 1 at 1, odd, and close to k x / tanh(k) when small */
        fx_drive_t d;
        fx_drive_set(&d, 3.0f);
        check(fabsf(fx_drive(&d, 1.0f) - 1.0f) < 1e-5f, "drive k 3: full scale stays full scale", fx_drive(&d, 1.0f));
        check(fabsf(fx_drive(&d, -0.5f) + fx_drive(&d, 0.5f)) < 1e-6f, "drive is odd", fx_drive(&d, -0.5f));
        e = fabs(fx_drive(&d, 0.5f) - tanh(1.5) / tanh(3.0));
        check(e < 1e-5, "drive k 3 at 0.5 against libm", e);
    }

    {   /* smoother: 63 % of the way after its time constant */
        fx_smooth_t s;
        fx_smooth_init(&s, 10.0f, 0.0f);
        for (n = 0; n < 441; n++) fx_smooth(&s, 1.0f);
        check(fabsf(s.y - 0.632f) < 0.005f, "smoother, 10 ms: 63 % after 10 ms", s.y);
    }

    {   /* DC blocker: a step decays to nothing */
        fx_dc_t d = {0};
        float y = 0;
        for (n = 0; n < 44100; n++) y = fx_dc(&d, 1.0f);
        check(fabsf(y) < 1e-3f, "dc blocker: a step is gone after 1 s", y);
    }

    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
