/* SPDX-License-Identifier: MPL-2.0 */
/* ui: shared screen helpers for Breakage, large and high-contrast.
 * Include once, in the app's unity build, after the platform. */

static char msg[2][24];
static uint32_t msg_until;
void app_say(const char *a, const char *b)
{
    uint32_t i;
    for (i = 0; i < 23u && a && a[i]; i++)
        msg[0][i] = a[i];
    msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        msg[1][i] = b[i];
    msg[1][i] = 0;
    msg_until = plat_ms() + 1300u;
}

static void u_text(uint32_t v, char *b)
{
    char t[12];
    int k = 0;
    do
        t[k++] = (char)('0' + v % 10u);
    while ((v /= 10u) && k < 11);
    while (k)
        *b++ = t[--k];
    *b = 0;
}

static void cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

static void cat_n(char *d, uint32_t cap, const char *s)
{
    uint32_t i = 0;
    if (!cap)
        return;
    while (i < cap - 1u && d[i])
        i++;
    while (s && *s && i < cap - 1u)
        d[i++] = *s++;
    d[i] = 0;
}

static void s_text(int32_t v, char *b) { if (v < 0) { *b++ = '-'; v = -v; } else if (v > 0) *b++ = '+'; u_text((uint32_t)v, b); }

/* numbers for the knobs' boxes: Hz (1.2k above 1000), one decimal, dB (below -30: OFF), 0..127 as 0..100, upper case */
static void hz_text(float hz, char *b)
{
    char u[8];
    b[0] = 0;
    if (hz >= 999.5f) {
        uint32_t t = (uint32_t)(hz / 100.0f + 0.5f);
        u_text(t / 10u, u); cat(b, u); cat(b, "."); u_text(t % 10u, u); cat(b, u); cat(b, "k");
    } else {
        u_text((uint32_t)(hz + 0.5f), u); cat(b, u);
    }
}
static void f1_text(float x, char *b)
{
    char u[8];
    int32_t t = (int32_t)(x * 10.0f + (x >= 0.0f ? 0.5f : -0.5f));
    b[0] = 0;
    if (t < 0) { cat(b, "-"); t = -t; }
    u_text((uint32_t)t / 10u, u); cat(b, u); cat(b, "."); u_text((uint32_t)t % 10u, u); cat(b, u);
}
static void db_text(int32_t db, char *b) { char u[8]; b[0] = 0; if (db < -30) { cat(b, "OFF"); return; } s_text(db, u); cat(b, u); cat(b, "dB"); }
static void pct_text(int32_t v, char *b) { b[0] = 0; u_text((uint32_t)(v * 100 / 127), b); }
static void upper(const char *s, char *b) { int i; for (i = 0; s[i] && i < 15; i++) b[i] = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 32) : s[i]; b[i] = 0; }
/* the bottom bar: one line on a dark panel, what the two or three controls at hand do now (white, large if it fits) */
static void bottom_bar(const char *left, const char *right)
{
    const felucca_font_t *f = text_w(&FONT_B, left) + text_w(&FONT_B, right) <= 216 ? &FONT_B : &FONT_XS;
    cv_begin(240, 30, C_LINE);
    cv_text(10, (int32_t)(30 - f->h) / 2, f, left, C_WHITE);
    cv_text(230 - text_w(f, right), (int32_t)(30 - f->h) / 2, f, right, C_WHITE);
    cv_blit(0, 210);
}

static void knob_box(int32_t x, int32_t y, const char *label, const char *val, int32_t num, int32_t lo, int32_t hi)
{
    int32_t w = 116, h = 84, bw;
    cv_begin((uint32_t)w, (uint32_t)h, C_BLACK);
    cv_rect(0, 0, w, h, C_LINE);
    cv_rect(2, 2, w - 4, h - 4, C_BLACK);
    cv_text(8, 4, &FONT_B, label, C_GRAY);
    {   /* (a long value, a reverb's name: the smaller font) */
        const felucca_font_t *vf = text_w(&FONT_L, val) <= w - 8 ? &FONT_L : &FONT_B;
        cv_text((w - text_w(vf, val)) / 2, vf == &FONT_L ? 26 : 34, vf, val, C_WHITE);
    }
    bw = hi > lo ? (num - lo) * (w - 16) / (hi - lo) : 0;   /* where the knob sits in its range */
    cv_rect(8, h - 12, w - 16, 6, C_LINE);
    cv_rect(8, h - 12, bw < 3 ? 3 : bw, 6, C_HI);
    cv_blit((uint32_t)x, (uint32_t)y);
}

/* the bottom bar as the four knobs: each one's name small, its value large, in the knobs' order (K1 .. K4) */
static void bottom_knobs(const char *const name[4], const char *const val[4])
{
    int32_t k;
    cv_begin(240, 30, C_LINE);
    for (k = 0; k < 4; k++) {
        int32_t x = k * 60;
        const felucca_font_t *f = text_w(&FONT_B, val[k]) <= 56 ? &FONT_B : &FONT_XS;
        if (k)
            cv_rect(x, 3, 1, 24, C_BLACK);       /* (a thin line between cells) */
        cv_text(x + (60 - text_w(&FONT_XS, name[k])) / 2, 1, &FONT_XS, name[k], C_GRAY);
        cv_text(x + (60 - text_w(f, val[k])) / 2, 13, f, val[k], C_WHITE);
    }
    cv_blit(0, 210);
}
