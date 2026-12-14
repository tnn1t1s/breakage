/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage pad stabs (shared/stab.c): 16 patterns of chords on two bars (the white keys), in F minor (the bass
 * lines' key: F, mostly Dorian and Aeolian moves), each step a 16th; their 11 variations (the black keys) are
 * stab_vary's; and the sounds (SEL). Roots in semitones from F: G 2, Ab 3, Bb 5, C 7, Db 8, Eb 10. */
enum { C_MIN7, C_MIN9, C_MIN11, C_MAJ7, C_MAJ9, C_DOM9, C_SUS2, C_7SUS4, C_MIN69, C_MIN, C_4THS, C_MIN7LOW };
#define STAB_PATS 16
static const char *const STAB_PAT_NAME[STAB_PATS] = {
    "dub offbeat", "i - bVII", "i - iv", "dorian IV", "fourths", "min9 maj9", "push", "on the snare",
    "descend", "3-3-2", "two step", "sus", "dotted", "rave", "min 6/9", "space"};
static const stab_ev_t STAB_PAT[] = {
    /* dub offbeat */  {6, 2, 0, C_MIN9, 100}, {14, 2, 0, C_MIN9, 90}, {22, 2, 0, C_MIN9, 100}, {30, 2, 0, C_MIN9, 90},
    /* i - bVII */     {0, 3, 0, C_MIN9, 110}, {10, 2, 0, C_MIN9, 90}, {16, 3, 10, C_MAJ9, 110}, {26, 2, 10, C_MAJ9, 90},
    /* i - iv */       {2, 2, 0, C_MIN9, 100}, {10, 2, 0, C_MIN9, 95}, {18, 2, 5, C_MIN9, 100}, {26, 2, 5, C_MIN9, 95},
    /* dorian IV */    {0, 2, 0, C_MIN7, 110}, {6, 2, 0, C_MIN7, 95}, {16, 2, 5, C_DOM9, 110}, {22, 2, 5, C_DOM9, 95},
    /* fourths */      {2, 2, 0, C_4THS, 100}, {10, 2, 0, C_4THS, 95}, {18, 2, 10, C_4THS, 100}, {26, 2, 8, C_4THS, 95},
    /* min9 maj9 */    {0, 14, 0, C_MIN9, 100}, {16, 14, 8, C_MAJ9, 100},
    /* push */         {0, 2, 0, C_MIN11, 110}, {14, 2, 10, C_MAJ9, 100}, {16, 2, 0, C_MIN11, 110}, {30, 2, 8, C_MAJ9, 100},
    /* on the snare */ {4, 2, 0, C_MIN7, 105}, {12, 2, 0, C_MIN7, 100}, {20, 2, 0, C_MIN7LOW, 105}, {28, 2, 0, C_MIN7LOW, 100},
    /* descend */      {0, 6, 0, C_MIN9, 105}, {8, 6, 10, C_MAJ9, 100}, {16, 6, 8, C_MAJ9, 100}, {24, 6, 7, C_MIN7, 100},
    /* 3-3-2 */        {0, 2, 0, C_MIN, 110}, {3, 2, 0, C_MIN, 95}, {6, 2, 0, C_MIN, 100}, {16, 2, 10, C_SUS2, 110},
                       {19, 2, 10, C_SUS2, 95}, {22, 2, 10, C_SUS2, 100},
    /* two step */     {0, 2, 0, C_MIN9, 110}, {3, 1, 0, C_MIN9, 85}, {10, 2, 0, C_MIN9, 100}, {16, 2, 3, C_MAJ9, 110},
                       {19, 1, 3, C_MAJ9, 85}, {26, 2, 3, C_MAJ9, 100},
    /* sus */          {0, 6, 0, C_SUS2, 100}, {8, 6, 0, C_MIN7, 100}, {16, 6, 10, C_SUS2, 100}, {24, 6, 0, C_MIN9, 100},
    /* dotted */       {0, 3, 0, C_MIN9, 110}, {6, 3, 0, C_MIN9, 95}, {12, 3, 0, C_MIN9, 100}, {16, 3, 8, C_MAJ7, 110},
                       {22, 3, 8, C_MAJ7, 95}, {28, 3, 8, C_MAJ7, 100},
    /* rave */         {0, 1, 0, C_MIN, 120}, {3, 1, 0, C_MIN, 100}, {6, 1, 0, C_MIN, 110}, {8, 1, 0, C_MIN, 100},
                       {11, 1, 0, C_MIN, 110}, {14, 1, 0, C_MIN, 100}, {16, 1, 10, C_MIN, 120}, {19, 1, 10, C_MIN, 100},
                       {22, 1, 10, C_MIN, 110}, {24, 1, 10, C_MIN, 100}, {27, 1, 8, C_MAJ7, 110}, {30, 1, 8, C_MAJ7, 100},
    /* min 6/9 */      {2, 4, 0, C_MIN69, 100}, {18, 4, 0, C_MIN69, 100}, {26, 2, 5, C_7SUS4, 95},
    /* space */        {0, 8, 0, C_MIN11, 100}, {28, 4, 10, C_4THS, 90},
};
static const uint8_t STAB_PAT_N[STAB_PATS] = {4, 4, 4, 4, 4, 2, 4, 4, 4, 6, 6, 4, 6, 12, 3, 2};

#define STAB_SOUNDS 10
static const char *const STAB_SOUND_NAME[STAB_SOUNDS] = {
    "dub stab", "analog", "rave", "deep pad", "glass", "hollow",
    "velvet pad", "omni piano", "dark keys", "jv choir"};
static const stab_sound_t STAB_SOUND[STAB_SOUNDS] = {
    /* waves        sync  sub    drift  cut      q     env   fdec     att     dec      sus    rel      notch    nd    nrate  veldev drive level  lfo: depth wave rate restart (off) */
    {STAB_SAWSAW, 1.0f, 0.30f,  6.0f,  380.0f, 1.4f, 3.2f,  180.0f,   2.0f,  260.0f, 0.00f,  220.0f, 1400.0f, 1.2f, 1.50f, 0.50f, 2.0f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SAWSAW, 2.3f, 0.50f,  9.0f,  700.0f, 1.0f, 2.4f,  380.0f,   4.0f,  520.0f, 0.25f,  420.0f,  900.0f, 1.5f, 0.80f, 0.60f, 2.5f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SQRSAW, 1.0f, 0.40f,  4.0f, 1200.0f, 2.0f, 2.5f,  120.0f,   1.0f,  160.0f, 0.00f,  120.0f,    0.0f, 0.0f, 1.00f, 0.30f, 4.0f, -0.5f, 0.0f, 0, 0, 0},
    {STAB_SAWSAW, 1.0f, 0.20f, 12.0f,  900.0f, 0.8f, 0.8f,  900.0f, 250.0f, 1500.0f, 0.70f, 1500.0f,  600.0f, 1.0f, 0.40f, 0.30f, 1.5f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SINSQR, 3.0f, 0.00f,  5.0f, 2500.0f, 1.2f, 1.5f,  300.0f,   2.0f,  400.0f, 0.15f,  600.0f,    0.0f, 0.0f, 1.00f, 0.40f, 1.3f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SQRSQR, 1.0f, 0.60f,  7.0f,  500.0f, 3.0f, 2.8f,  220.0f,   2.0f,  300.0f, 0.00f,  260.0f, 2200.0f, 2.0f, 3.00f, 0.50f, 3.0f,  0.0f, 0.0f, 0, 0, 0},
    /* 90s jungle pad voices: velvet pad, omni piano, dark keys, jv choir */
    {STAB_SAWSAW, 1.0f, 0.10f, 13.0f, 1250.0f, 0.9f, 1.4f, 1100.0f, 150.0f, 1400.0f, 0.85f, 1400.0f,  750.0f, 1.1f, 0.35f, 0.25f, 1.3f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SQRSAW, 1.0f, 0.05f,  4.0f, 1800.0f, 1.0f, 2.0f,  240.0f,   1.5f,  340.0f, 0.10f,  260.0f,    0.0f, 0.0f, 1.00f, 0.35f, 1.6f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SAWSQR, 1.6f, 0.20f, 11.0f,  860.0f, 1.5f, 1.2f, 1200.0f, 200.0f, 1600.0f, 0.80f, 1600.0f,  520.0f, 1.5f, 0.28f, 0.30f, 1.8f,  0.0f, 0.0f, 0, 0, 0},
    {STAB_SINSQR, 2.0f, 0.00f,  8.5f, 2400.0f, 1.2f, 1.0f,  900.0f, 170.0f, 1500.0f, 0.78f, 1500.0f, 1100.0f, 1.3f, 0.45f, 0.25f, 1.2f,  0.0f, 0.0f, 0, 0, 0},
};
