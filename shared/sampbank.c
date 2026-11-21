/* SPDX-License-Identifier: MPL-2.0 */
/* sampbank: sounds built into an app (tools/make_bank.py -> a header: BANK_N, BANK_NAME, BANK_LEN, BANK_RATE,
 * BANK_DATA: 4-bit IMA ADPCM, low nibble first), decoded into RAM as 8-bit mu-law for Breakage.
 * Include once, after the bank's header. */

static const int16_t SB_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767};
static const int8_t SB_IDX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
static int16_t ulaw[256];                         /* mu-law -> linear */

static uint8_t to_ulaw(int32_t x)                 /* G.711 mu-law */
{
    int32_t sign = x < 0 ? 0x80 : 0, e = 7, m;
    if (x < 0) x = -x;
    x += 132;
    if (x > 32767) x = 32767;
    while (e > 0 && !(x & (0x4000 >> (7 - e)))) e--;
    m = (x >> (e + 3)) & 15;
    return (uint8_t)~(sign | e << 4 | m);
}
static void ulaw_init(void)
{
    int32_t i;
    for (i = 0; i < 256; i++) {
        int32_t u = ~i & 0xFF, e = (u >> 4) & 7, m = u & 15, x = ((m << 3) + 132) << e;
        ulaw[i] = (int16_t)(u & 0x80 ? 132 - x : x - 132);
    }
}

/* a sound (ADPCM data, n samples at rate) into d (mu-law), out_rate a second: decoded, and resampled (linearly) when
 * the rates differ. Returns the samples written (at most max). For any bank: sb_decode is the app's BANK_ one */
static uint32_t sb_decode_raw(const uint8_t *data, uint32_t n, float rate, uint8_t *d, uint32_t max, float out_rate)
{
    int32_t pred = 0, idx = 0, prev = 0;
    uint32_t i, o = 0;
    float step = rate / out_rate, at = 0.0f;      /* source samples an output sample */
    for (i = 0; i < n && o < max; i++) {
        int32_t c = (data[i >> 1] >> ((i & 1u) * 4u)) & 15, st = SB_STEP[idx], df = st >> 3;
        if (c & 4) df += st;
        if (c & 2) df += st >> 1;
        if (c & 1) df += st >> 2;
        pred += c & 8 ? -df : df;
        pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
        idx += SB_IDX[c & 7];
        idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
        while (at <= (float)i && o < max) {       /* the output samples that fall between i - 1 and i */
            float f = at - (float)(i - 1u);
            d[o++] = to_ulaw(i ? prev + (int32_t)((float)(pred - prev) * f) : pred);
            at += step;
        }
        prev = pred;
    }
    return o;
}
#ifdef BANK_RATE
static uint32_t sb_decode(uint32_t k, uint8_t *d, uint32_t max, float out_rate)
{
    return sb_decode_raw(BANK_DATA[k], BANK_LEN[k], (float)BANK_RATE, d, max, out_rate);
}
#endif
