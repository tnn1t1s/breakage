/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage jungle FX (shared/jfx.c): 16, each a sound and its pattern on two bars (the white keys; 11 variations on
 * the black ones: jfx_vary's), all made from the article's parts: one oscillator triangle .. saw .. pulse, an LFO on its
 * pitch restarting with each note, a sweep, hiss and crackle, a vintage low-pass, tube drive, a tilt. Pitches in
 * semitones from F3 (the bass lines' key). */
#define SFX_N 16
static const char *const SFX_NAME[SFX_N] = {
    "wheel up", "dub siren", "wail", "yelp", "laser", "pew", "riser", "bomb drop",
    "air horn", "alarm", "bleeps", "rewind", "vinyl", "gunshot", "ufo", "sonar"};
static const jfx_sound_t SFX_SOUND[SFX_N] = {
    /* shape tune  noise crk  wave       rate  depth  sweep  cut     q     drive tilt  att   rel    fenv  fdec */
    {1.3f, 22.0f, 0.15f, 0.3f, JFX_SQR,   6.0f, 5.0f,  0.0f,  3500.0f, 1.2f, 3.0f, 0.3f, 5.0f, 400.0f, 0.0f, 200.0f},
    {0.2f, 19.0f, 0.10f, 0.0f, JFX_SAWUP, 2.5f, 12.0f, 0.0f,  2500.0f, 2.0f, 2.0f, 0.0f, 10.0f, 600.0f, 0.0f, 200.0f},
    {0.6f, 17.0f, 0.05f, 0.0f, JFX_SINE,  0.4f, 12.0f, 0.0f,  3000.0f, 1.0f, 2.0f, 0.2f, 20.0f, 800.0f, 0.0f, 200.0f},
    {0.8f, 22.0f, 0.05f, 0.0f, JFX_TRI,   7.0f, 9.0f,  0.0f,  3200.0f, 1.2f, 2.5f, 0.2f, 5.0f, 300.0f, 0.0f, 200.0f},
    {1.0f, 24.0f, 0.0f,  0.0f, JFX_SINE,  0.1f, 0.0f, -36.0f, 5000.0f, 3.0f, 2.0f, 0.3f, 1.0f, 80.0f, 2.0f, 80.0f},
    {0.0f, 31.0f, 0.0f,  0.0f, JFX_SINE,  0.1f, 0.0f, -24.0f, 6000.0f, 1.0f, 1.5f, 0.0f, 1.0f, 60.0f, 0.0f, 100.0f},
    {1.0f, 12.0f, 0.55f, 0.0f, JFX_SINE,  8.0f, 0.3f, 24.0f,  900.0f,  2.0f, 2.0f, 0.4f, 300.0f, 200.0f, 1.5f, 3000.0f},
    {1.6f, 24.0f, 0.0f,  0.0f, JFX_SINE,  0.1f, 0.0f, -36.0f, 3000.0f, 1.0f, 2.0f, 0.0f, 5.0f, 300.0f, 0.0f, 200.0f},
    {1.0f, 7.0f,  0.0f,  0.0f, JFX_SINE,  5.0f, 0.3f,  0.0f,  2500.0f, 1.5f, 6.0f, 0.2f, 8.0f, 120.0f, 0.5f, 150.0f},
    {2.0f, 22.0f, 0.0f,  0.0f, JFX_SQR,   3.0f, 4.0f,  0.0f,  3000.0f, 1.0f, 2.0f, 0.0f, 5.0f, 200.0f, 0.0f, 200.0f},
    {0.0f, 29.0f, 0.0f,  0.0f, JFX_SINE,  0.1f, 0.0f,  0.0f,  6000.0f, 1.0f, 1.2f, 0.2f, 1.0f, 70.0f, 0.0f, 100.0f},
    {1.0f, 19.0f, 0.30f, 0.5f, JFX_SINE, 12.0f, 2.0f, -24.0f, 2500.0f, 1.5f, 3.0f, 0.0f, 5.0f, 150.0f, 0.0f, 200.0f},
    {1.0f, 12.0f, 1.0f,  1.0f, JFX_SINE,  0.1f, 0.0f,  0.0f,  5000.0f, 0.8f, 1.5f, 0.3f, 200.0f, 600.0f, 0.0f, 200.0f},
    {1.0f, 0.0f,  1.0f,  0.0f, JFX_SINE,  0.1f, 0.0f, -12.0f, 3000.0f, 1.5f, 5.0f, 0.2f, 0.5f, 250.0f, 3.0f, 60.0f},
    {0.0f, 26.0f, 0.0f,  0.0f, JFX_SINE,  9.0f, 3.0f, 12.0f,  4000.0f, 1.0f, 1.5f, 0.2f, 50.0f, 600.0f, 0.0f, 200.0f},
    {0.0f, 36.0f, 0.0f,  0.0f, JFX_SINE,  0.1f, 0.0f,  0.0f,  4000.0f, 1.0f, 1.2f, 0.3f, 1.0f, 600.0f, 0.0f, 200.0f},
};
static const jfx_ev_t SFX_PAT[] = {
    /* wheel up */  {0, 16, 0, 110},
    /* dub siren */ {0, 8, 0, 110}, {16, 8, 0, 110},
    /* wail */      {0, 30, 0, 100},
    /* yelp */      {0, 8, 0, 105}, {16, 8, 0, 105},
    /* laser */     {6, 1, 0, 110}, {14, 1, 0, 100}, {22, 1, 0, 110}, {30, 1, 0, 100},
    /* pew */       {3, 1, 0, 100}, {11, 1, 5, 100}, {19, 1, 0, 100}, {27, 1, 7, 100},
    /* riser */     {16, 16, 0, 110},
    /* bomb drop */ {16, 15, 0, 110},
    /* air horn */  {0, 2, 0, 115}, {3, 2, 0, 110}, {6, 6, 0, 120}, {16, 2, 0, 115}, {19, 2, 0, 110}, {22, 6, 0, 120},
    /* alarm */     {0, 30, 0, 100},
    /* bleeps */    {24, 1, 0, 100}, {25, 1, 12, 90}, {26, 1, 7, 100}, {27, 1, 19, 90}, {28, 1, 0, 100},
                    {29, 1, 12, 90}, {30, 1, 24, 100}, {31, 1, 19, 90},
    /* rewind */    {24, 8, 0, 115},
    /* vinyl */     {0, 30, 0, 90},
    /* gunshot */   {0, 1, 0, 127}, {2, 1, 0, 110},
    /* ufo */       {0, 30, 0, 100},
    /* sonar */     {0, 1, 0, 110}, {20, 1, 0, 90},
};
static const uint8_t SFX_PAT_N[SFX_N] = {1, 2, 1, 2, 4, 4, 1, 1, 6, 1, 8, 1, 1, 2, 1, 2};
