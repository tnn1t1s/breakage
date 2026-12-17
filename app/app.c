/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage: a one-bar break looped in time with MIDI clock over USB, with bass, jungle FX, dub chord stabs,
 * mixer, FX bus, and two 3-stage LFOs. Part of the unity build (device/unity.c, host/plat_host.c), after the platform.
 *
 * The clock is the shared module (../shared/midiclock.h). Where the break plays is computed from the clock every
 * sample, not played on its own and corrected: (ticks since bar 1, mod the loop's ticks) over the loop's ticks,
 * times the break's length. So it cannot drift: a bar of clock is always one pass of the break.
 *   white keys 1..16  on the BASS pages, the bass line; elsewhere the break (either at the next bar line; the key
 *             blinks until then): each on its own
 *   black keys 1..11  on the BASS pages, the bass line's variants; elsewhere the break's variations, its 16 slices in
 *             another order (again: back to the original; either at the next bar line)
 *   K2        (main page) the bass's level, -30..+6 dB, below -30 off
 * The bass track (tools/basslines): the bass voice in C (shared/bass.c), its lines, variants and sounds
 * (bass_data.h, made by tools/basslines/make_bass_h.py), on the same clock as the break.
 *   K1 XFADE  0..20 ms: the end of the loop fades out (a 0.5 ms fade in at the start)
 *   K2 FIT    varispeed (the Akai way: faster is higher) or slice (16 slices, each from its 16th, at the
 *             break's own pitch: too slow leaves gaps, too fast cuts the slices short)
 *   K3 BARS   the break as 1/2, 1 or 2 bars
 *   K4 NUDGE  -20..+20 ms: the break earlier or later against the clock
 *   CLOCK     (GLO's K1) SYNC follows the DAW's clock; INT (at power-on), the internal clock (SEQ, REC: unused):
 *   K1        (main page, SYNC off) the tempo, 1 BPM a click, 40..250   PLAY  (SYNC off) start from bar 1 / stop
 * The pages (four large boxes, as the knobs sit; HOME: back to the main page):
 *   EDIT      BREAK (the four above) -> BASS (ALGO: 1 FILTER cut, rez, envelope, decay / 2 MOTION glide,
 *             release, drive, sub: the sound of the line playing, live; its movement is LFO 1 / 2's) -> SFX (jungle FX, made: shared/jfx.c; the
 *             white keys their patterns, the black their variations; LEVEL, PITCH, DELAY, VERB (its send to the
 *             reverb); ALGO: OSC, MOTION, TONE, ENV and its own channel's COMP, DELAY) -> PADS -> MIX (ALGO: BREAK / BASS / SFX / PADS: the
 *             level and its sends to the delay, the reverb and the mod) -> BREAK ...
 *   FX        MASTER (compressor, pump, its release, level into the limiter), then ALGO: TONE (low, mid, high, tape),
 *             DELAY (time, repeats, tone, width), REVERB (SEL: plate, the PlayStation's eight, one echo, lush), MOD
 *             (SEL: chorus, phaser, lofi). FX again: back
 *   LFO       two LFOs the same, LFO 1 and LFO 2 (each three stages, the threecycle); a SEL tap picks the one the
 *             pages edit (the title: "LFO 1" or "LFO 2"). Its view (the cycle, the place now); the knobs there and on
 *             OUT: ROUTE (BASS the bass's cutoff; BRK 1, BRK 2, DRUMS a low-pass on Break 1, Break 2 or both; PADS the
 *             pads' cutoff), DEPTH (octaves), CUT and REZ: the filter of what ROUTE names (the bass sound's own, or the
 *             breaks', at CUT when DEPTH is 0); then ALGO: STAGE 1..3 (RATE, SHAPE, LENGTH in 16ths, SPAN); SEL+PRESET
 *             its presets. Both may route to one place: their octaves add (a break's low-pass: the CUT and REZ of the
 *             lower-numbered LFO routed there). LFO again: back
 * The effects are loom's (shared/loomfx: the plate, the delay, the compressor, the pump and the limiter 9W9's): three
 * send slots fed at true 1.0x headroom whose returns join the unducked bus in the master section (the pump ducks the
 * bass and pads alone, so delay and reverb tails breathe through each beat).
 * From the Mac (tools/breakage_ctl.py): 0x10 the state; 0x50 k a break (0..15); 0x51 knob value+64 (knob 0..3);
 * 0x52 0/1 SYNC off / on; 0x53 hi lo the internal tempo (hi * 128 + lo BPM); 0x54 0/1 stop / play (SYNC off);
 * 0x55 what a v: 0 the send a (source * 3 + slot) to v, 1 slot a's pick v, 2 slot a / 4's knob a % 4 to v, 3 the
 * master's setting a to v (0..127; not MS_PUMP_BY: the pump is keyed by the beat alone), 4 the LFOs: a 0 LFO 1's route,
 * 1 its depth (tenths of an octave), 2 its preset; 3, 4, 5 LFO 2's */
#include <stddef.h>                              /* (offsetof: the knob table) */
#include "fastmath.h"
#include "../shared/midiclock.h"
#ifdef APP_VERSION
#define FW_VERSION APP_VERSION                    /* the release's full version, -RCn included (build.py --release) */
#else
#define FW_VERSION "DEV"
#endif
#include "../shared/wire.c"
#include "../shared/ui.c"
#if defined(__has_include)
#  if __has_include("breaks.h") && !defined(BREAKAGE_NO_BUILTIN_BREAKS)
#    include "breaks.h"
#    define HAS_BUILTIN_BREAKS 1
#  endif
#endif
#ifndef HAS_BUILTIN_BREAKS
#  define HAS_BUILTIN_BREAKS 0
#endif
#include "../shared/bass.h"
#include "bass_data.h"
#include "../shared/stab.h"
#include "../shared/jfx.h"

/* ---- the patterns as they play: each its built-in one (bass_data.h, break_vars.h, stab_data.h, sfx_data.h) or the
 * pattern bank's in flash (PATB, below), which may replace any of them; read through these */
#define PT_N 16u                                  /* the bass lines, breaks, pad and SFX patterns: one a white key */
static const bass_note_t *pt_bass(uint32_t l, uint32_t v);   /* bass line l (v 0) or its variant v (1..11) */
static uint32_t pt_bass_n(uint32_t l, uint32_t v);
static uint32_t pt_bass_sound(uint32_t l);
static const char *pt_bass_name(uint32_t l);
static const char *pt_bass_vname(uint32_t l, uint32_t v);    /* variant v + 1's name (v 0..10) */
static const uint8_t *pt_korder(uint32_t b, uint32_t v);     /* break b's variation v + 1: the slice each 16th plays */
static const char *pt_kvar_name(uint32_t b, uint32_t v);
static const uint8_t *k_order(int32_t b, int32_t v);   /* break b's variation v (0: the original) as it plays, the box's
                                                   * step edits first: the slice each 16th plays (0: 0..15) */
static volatile uint32_t ped_ver;                 /* (a step edit made: the render takes the order again) */
static const stab_ev_t *pt_stab(uint32_t l);                 /* the pads' pattern l */
static uint32_t pt_stab_n(uint32_t l);
static const char *pt_stab_name(uint32_t l);
static const jfx_ev_t *pt_sfx(uint32_t l);                   /* the SFX's pattern l (its name is its sound's) */
static uint32_t pt_sfx_n(uint32_t l);
#include "../shared/loomfx/loomfx.h"
#include "../shared/brk_dsp.h"

#define BK_MAX 31232u

/* ---- the MIDI in, stamped (1 kHz) */
void app_tick(void)
{
    uint32_t pkt, now = plat_ticks24();
    int port;
    while (plat_midi_in(&pkt, &port))
        mc_midi(pkt, now);
    mc_tick(now);
}

/* ---- the parts (the break, the bass, the hits, the pads): each its pattern (white keys) and variation (black keys:
 * 0 the original, 1..11). Tapping a key alone switches to that singleton (or unsets it on release if it was already
 * the sole key); holding multiple keys in a row together chords them to iterate; holding OCT- (Shift) + tapping a key
 * adds or removes it without resetting. At each bar line the part plays the next key set after the one playing (left
 * to right, round: one set, it stays; two, back and forth); no white key set: the part rests (silent); no black key
 * set: the original. Stopped, a key set plays at once. And each its mixer strip: its level and its sends */
enum { FX_DLY, FX_REV, FX_MOD, NFX };
enum { FX_SDLY = NFX, NFXS };                     /* (and the SFX channel's own delay: not a send) */
typedef struct { volatile int8_t now, next; volatile uint16_t set; volatile uint8_t rest; } sel_t;   /* next: the break
                                                                                    * decoded ahead (-1 none); set: the keys set; rest: none set, silent */
typedef struct {
    sel_t pat, var;
    volatile int32_t db;                          /* -30..+6 dB, below -30 off */
    volatile uint8_t send[NFX];                   /* to the delay, the reverb, the mod: 0..127 */
    volatile uint8_t mute;                        /* muted (MIX's white keys 1..4): faded out, its sends too */
} part_t;
enum { P_BREAK, P_BASS, P_HITS, P_PADS, P_BRK2, NPART };
#define NMIX 5
static const uint8_t MIX_ORD[NPART] = {P_BREAK, P_BRK2, P_BASS, P_HITS, P_PADS};
static uint8_t mix_win;                           /* MIX 4-knob focus window: 0 = strips 1..4, 1 = strips 2..5 */
static const part_t PART_DEF[NPART] = {
    {{-1, -1, 1, 0}, {0, -1, 0, 0}, 0, {0, 40, 0}, 0},   /* Break 1 (pattern: break, set by app_init: key 1) */
    {{0, -1, 1, 0}, {0, -1, 0, 0}, 0, {0, 0, 0}, 0},     /* Bass (pattern: bass line, key 1) */
    {{0, -1, 0, 1}, {0, -1, 0, 0}, -3, {0, 70, 0}, 0},   /* SFX (send[FX_REV] taps post-SFX-delay stereo into FX_REV) */
    {{0, -1, 0, 1}, {0, -1, 0, 0}, -4, {85, 75, 0}, 0},  /* Pads (stabs/pads: two bars; resting at boot) */
    {{-1, -1, 0, 1}, {0, -1, 0, 0}, -4, {0, 20, 0}, 0},  /* Break 2 (classic jungle top-break; resting until picked) */
};
static part_t part[NPART] = {
    {{-1, -1, 1, 0}, {0, -1, 0, 0}, 0, {0, 40, 0}, 0},
    {{0, -1, 1, 0}, {0, -1, 0, 0}, 0, {0, 0, 0}, 0},
    {{0, -1, 0, 1}, {0, -1, 0, 0}, -3, {0, 70, 0}, 0},
    {{0, -1, 0, 1}, {0, -1, 0, 0}, -4, {85, 75, 0}, 0},
    {{-1, -1, 0, 1}, {0, -1, 0, 0}, -4, {0, 20, 0}, 0},
};
#define BRK (&part[P_BREAK])
#define BAS (&part[P_BASS])
#define BRK2 (&part[P_BRK2])
static int32_t set_next(uint32_t m, int32_t cur, int32_t n)   /* the next key set after cur, round (-1: none set) */
{
    int32_t i;
    for (i = 1; i <= n; i++)
        if (m >> ((cur + i + n) % n) & 1u)
            return (cur + i + n) % n;
    return -1;
}
/* a bar line (base 0 a pattern, 1 a variation: key k is variation k + 1); adv 0, the first bar: the one playing stays
 * if it is set */
static void sel_commit(sel_t *s, int32_t n, int32_t base, int adv)
{
    uint32_t m = s->set;
    if (!m) {
        if (base)
            s->now = 0;
        s->rest = (uint8_t)!base;
        return;
    }
    s->rest = 0;
    if (adv || s->now < base || !(m >> (s->now - base) & 1u))
        s->now = (int8_t)(set_next(m, s->now - base, n) + base);
}
static void sel_set_mask(sel_t *s, uint16_t m, int32_t n, int32_t base, int32_t focus_k)
{
    s->set = m;
    if (mc_running())
        return;
    if (focus_k >= 0 && (m >> focus_k & 1u))
        s->now = (int8_t)(focus_k + base), s->rest = 0;
    else
        sel_commit(s, n, base, 0);
}
/* ---- the breaks (flash BRKB bank, optional compiled-in breaks.h, or procedural synth fallback), decoded into
 * three mu-law buffers (Break 1 active, Layer Break 2 active, and 1 shared staging buffer for glitch-free bar-line
 * switching on both decks). buf2 is split across .bss and .pool so both RAM regions keep >4 KiB headroom. */
#include "../shared/sampbank.c"
#define BK_SPLIT 22784u
static uint8_t buf0[BK_MAX];                      /* mu-law, 8 bits: .bss */
static uint8_t buf1[BK_MAX] PLAT_POOL;            /* mu-law, 8 bits: .pool */
static uint8_t buf2_a[BK_SPLIT];                  /* mu-law split buffer lo: .bss */
static uint8_t buf2_b[BK_MAX - BK_SPLIT] PLAT_POOL; /* mu-law split buffer hi: .pool */
static const brkbuf_t BBUF[3] = {
    {buf0, 0, BK_MAX},
    {buf1, 0, BK_MAX},
    {buf2_a, buf2_b, BK_SPLIT},
};
static volatile uint8_t play_b = 0;               /* Break 1 active buffer (0..2) */
static volatile uint8_t play_b2 = 1;              /* Break 2 active buffer (0..2, always != play_b) */
static volatile uint8_t pend_ready;               /* Break 1 staging buffer ready */
static volatile uint8_t pend2_ready;              /* Break 2 staging buffer ready */
static volatile int8_t stage_owner = -1;          /* -1 free, 0 Break 1, 1 Break 2 */
static volatile uint8_t stage_turn;               /* tie-break priority when both decks stage: 0 Break 1, 1 Break 2 */

/* Flash Break Bank (BRKB): stored in free flash outside APP_STORE_MAP (0xC2000..0xDFFFF) so uploaded breaks survive
 * firmware updates and public .fwsc releases need zero third-party audio compiled in.
 *   Header:  0x97000 (4 KB, written LAST as atomic commit)
 *   Data A:  0x98000..0xC2000 (42 * 4096 = 172,032 B, PLAT_DATA)
 *   Data B:  0xD4000..0xDC000 ( 8 * 4096 =  32,768 B, PLAT_DATA)
 *   Data C:  0xE5000..0xFA000 (21 * 3840 =  80,640 B, PLAT_XDATA1: last 256 B/sector kept 0xFF for bootloader;
 *            0xFA000..0xFC000 the step edits', PED_*) */
#define BRKB_MAGIC     0x424B5242u                /* "BRKB" */
#define BRKB_VER       1u
#define BRKB_CMD       0x48u                      /* APP_USB_CMD: upload .brkb break bank */
#define BRKB_OK_ADDR   0xC0000000u
#define BRKB_FAIL_ADDR 0xCF000000u
#define BRKB_HDR_SEC   0x97000u
#define BRKB_REG_A_SZ  (42u * 4096u)
#define BRKB_REG_B_SZ  (8u * 4096u)
#define BRKB_REG_C_SZ  (21u * 3840u)              /* (its last two sectors, 0xFA000 and 0xFB000: the step edits') */
#define BRKB_MAX_DATA  (BRKB_REG_A_SZ + BRKB_REG_B_SZ + BRKB_REG_C_SZ)   /* 285,440 B */
#define BRKB_SYNTH_LEN 31129u                     /* 1 bar @ 170 BPM, 22,050 Hz */
#define BRKB_RATE      22050u                     /* the format's only rate (BK_RATE): the tools convert every loop
                                                   * to it, and a bank at any other rate is refused, never played */

typedef struct {
    uint32_t data_off;
    uint32_t nsamples;
    uint32_t nbytes;
    char name[16];
} brkb_slot_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
    uint32_t rate;
    uint32_t data_bytes;
    uint32_t data_crc;
    uint32_t hdr_crc;
    brkb_slot_t slot[16];
} brkb_hdr_t;

static const brkb_hdr_t *brkb;                    /* XIP flash pointer to valid BRKB header (0 = none loaded) */

static uint32_t brkb_crc_step(uint32_t crc, const uint8_t *p, uint32_t n)
{
    uint32_t i, j;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (j = 0; j < 8u; j++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static uint32_t brkb_hdr_crc(const brkb_hdr_t *h)
{
    brkb_hdr_t tmp;
    memcpy(&tmp, h, sizeof tmp);
    tmp.hdr_crc = 0;
    return ~brkb_crc_step(0xFFFFFFFFu, (const uint8_t *)&tmp, (uint32_t)sizeof tmp);
}
static uint32_t brkb_phys(uint32_t off, uint32_t *avail)
{
    if (off < BRKB_REG_A_SZ) {
        if (avail) *avail = BRKB_REG_A_SZ - off;
        return 0x98000u + off;
    }
    off -= BRKB_REG_A_SZ;
    if (off < BRKB_REG_B_SZ) {
        if (avail) *avail = BRKB_REG_B_SZ - off;
        return 0xD4000u + off;
    }
    off -= BRKB_REG_B_SZ;
    {
        uint32_t sec = off / 3840u, in = off % 3840u;
        if (avail) *avail = 3840u - in;
        return 0xE5000u + sec * 4096u + in;
    }
}
static int brkb_hdr_valid(const brkb_hdr_t *h)
{
    uint32_t k;
    if (!h || h->magic != BRKB_MAGIC || h->version != BRKB_VER || h->count != 16u)
        return 0;
    if (h->rate != BRKB_RATE || h->data_bytes == 0u || h->data_bytes > BRKB_MAX_DATA)   /* one rate, always */
        return 0;
    if (brkb_hdr_crc(h) != h->hdr_crc)
        return 0;
    for (k = 0; k < 16u; k++) {
        uint32_t ns = h->slot[k].nsamples, nb = h->slot[k].nbytes, df = h->slot[k].data_off;
        if (ns == 0u || ns > BK_MAX || nb < (ns + 1u) / 2u || df > h->data_bytes || nb > h->data_bytes - df
            || h->slot[k].name[15] != 0)
            return 0;
    }
    return 1;
}
static void brkb_scan(void)
{
    const uint8_t *p = plat_data(BRKB_HDR_SEC);
    const brkb_hdr_t *h = (const brkb_hdr_t *)(const void *)p;
    brkb = (p && brkb_hdr_valid(h)) ? h : 0;
}
static const char *brk_name(uint32_t k)
{
    k &= 15u;
    if (brkb)
        return brkb->slot[k].name;
#if HAS_BUILTIN_BREAKS
    return BANK_NAME[k];
#else
    {
        static const char *const SYN[16] = {
            "synth 1", "synth 2", "synth 3", "synth 4", "synth 5", "synth 6", "synth 7", "synth 8",
            "synth 9", "synth 10", "synth 11", "synth 12", "synth 13", "synth 14", "synth 15", "synth 16"
        };
        return SYN[k];
    }
#endif
}
static uint32_t brk_len(uint32_t k)
{
    k &= 15u;
    if (brkb)
        return brkb->slot[k].nsamples;
#if HAS_BUILTIN_BREAKS
    return BANK_LEN[k];
#else
    return BRKB_SYNTH_LEN;
#endif
}
#if !HAS_BUILTIN_BREAKS
static void synth_break_decode(uint32_t k, const brkbuf_t *d)   /* procedural 1-bar jungle kit fallback when no bank is loaded */
{
    uint32_t i, sl_len = BRKB_SYNTH_LEN / 16u, rng = 0x12345678u ^ (k * 0x9E3779B9u);
    static const uint16_t KICK[4] = {0x0405u, 0x0401u, 0x0501u, 0x0805u};
    static const uint16_t SNARE[4] = {0x1290u, 0x1090u, 0x5210u, 0x1490u};
    uint16_t km = KICK[k & 3u], sm = SNARE[(k >> 2) & 3u];
    for (i = 0; i < BRKB_SYNTH_LEN; i++) {
        uint32_t s = i / sl_len, p = i - s * sl_len;
        int32_t v = 0;
        if (s > 15u) s = 15u;
        rng = rng * 1664525u + 1013904223u;
        if ((km >> s) & 1u) {
            float t = (float)p * (1.0f / 22050.0f);
            float env = fm_expf(-t * 28.0f);
            float ph = (160.0f * env + 52.0f) * t * 6.2831853f;
            v += (int32_t)(fm_sinf(ph) * env * 22000.0f);
        }
        if ((sm >> s) & 1u) {
            float t = (float)p * (1.0f / 22050.0f);
            float env = fm_expf(-t * 24.0f);
            int32_t nz = (int32_t)(rng >> 17) - 16384;
            v += (int32_t)((float)nz * env * 1.15f + fm_sinf(t * 1180.0f) * env * 9000.0f);
        }
        if (p < 700u) {
            float env = 1.0f - (float)p * (1.0f / 700.0f);
            int32_t nz = (int32_t)(rng >> 18) - 8192;
            v += (int32_t)((float)nz * env * env * ((s & 1u) ? 0.55f : 0.35f));
        }
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        bset(d, i, to_ulaw(v));
    }
}
#endif
static uint32_t brkb_decode_flash(uint32_t k, const brkbuf_t *d, uint32_t max)
{
    const brkb_slot_t *sl = &brkb->slot[k & 15u];
    uint32_t n = sl->nsamples < max ? sl->nsamples : max, i;
    int32_t pred = 0, idx = 0;
    uint32_t loff = sl->data_off, avail = 0;
    const uint8_t *ptr = 0;
    for (i = 0; i < n; i++) {
        uint8_t byte;
        int32_t c, st, df;
        if ((i & 1u) == 0u) {
            if (!avail) {
                uint32_t phys = brkb_phys(loff, &avail);
                ptr = plat_data(phys);
                if (!ptr) break;
            }
            byte = *ptr++;
            avail--;
            loff++;
            c = byte & 15;
        } else {
            c = (ptr[-1] >> 4) & 15;
        }
        st = SB_STEP[idx];
        df = st >> 3;
        if (c & 4) df += st;
        if (c & 2) df += st >> 1;
        if (c & 1) df += st >> 2;
        pred += c & 8 ? -df : df;
        pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
        idx += SB_IDX[c & 7];
        idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
        bset(d, i, to_ulaw(pred));
    }
    return i;
}
#if HAS_BUILTIN_BREAKS
static uint32_t sb_decode_buf(uint32_t k, const brkbuf_t *d, uint32_t max)
{
    const uint8_t *data = BANK_DATA[k & 15u];
    uint32_t n = BANK_LEN[k & 15u], i;
    int32_t pred = 0, idx = 0;
    if (n > max) n = max;
    for (i = 0; i < n; i++) {
        int32_t c = (data[i >> 1] >> ((i & 1u) * 4u)) & 15, st = SB_STEP[idx], df = st >> 3;
        if (c & 4) df += st;
        if (c & 2) df += st >> 1;
        if (c & 1) df += st >> 2;
        pred += c & 8 ? -df : df;
        pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
        idx += SB_IDX[c & 7];
        idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
        bset(d, i, to_ulaw(pred));
    }
    return i;
}
#endif
static void decode(uint32_t k, const brkbuf_t *d)
{
    if (brkb)
        brkb_decode_flash(k, d, BK_MAX);
#if HAS_BUILTIN_BREAKS
    else
        sb_decode_buf(k, d, BK_MAX);
#else
    else
        synth_break_decode(k, d);
#endif
}

static uint32_t stage_buf_idx(void) { return 3u - play_b - play_b2; }
static void choose(uint32_t k)                    /* Break 1: decoded into staging buffer for next bar line (at once when stopped) */
{
    uint32_t st;
    if ((int32_t)k == BRK->pat.now && BRK->pat.next < 0)
        return;
    pend_ready = 0;
    if (stage_owner == 1)
        pend2_ready = 0, BRK2->pat.next = -1;
    stage_owner = 0;
    __asm__ volatile("" ::: "memory");
    st = stage_buf_idx();
    decode(k, &BBUF[st]);
    BRK->pat.next = (int8_t)k;
    __asm__ volatile("" ::: "memory");
    pend_ready = 1;
    if (!mc_running() || BRK->pat.now < 0) {
        play_b = (uint8_t)st;
        __asm__ volatile("" ::: "memory");
        BRK->pat.now = (int8_t)k;
        BRK->pat.next = -1;
        pend_ready = 0;
        stage_owner = -1;
    }
}
static void choose2(uint32_t k)                   /* Layer Break 2: decoded into staging buffer for next bar line (at once when stopped) */
{
    uint32_t st;
    if ((int32_t)k == BRK2->pat.now && BRK2->pat.next < 0)
        return;
    pend2_ready = 0;
    if (stage_owner == 0)
        pend_ready = 0, BRK->pat.next = -1;
    stage_owner = 1;
    __asm__ volatile("" ::: "memory");
    st = stage_buf_idx();
    decode(k, &BBUF[st]);
    BRK2->pat.next = (int8_t)k;
    __asm__ volatile("" ::: "memory");
    pend2_ready = 1;
    if (!mc_running() || BRK2->pat.now < 0) {
        play_b2 = (uint8_t)st;
        __asm__ volatile("" ::: "memory");
        BRK2->pat.now = (int8_t)k;
        BRK2->pat.next = -1;
        pend2_ready = 0;
        stage_owner = -1;
    }
}
static void brk_set_mask(uint16_t m, int32_t focus_k)
{
    BRK->pat.set = m;
    if (!m)                                       /* (the last unset: silent at once, running or not) */
        BRK->pat.rest = 1;
    if (mc_running())
        return;
    BRK->pat.rest = (uint8_t)!m;
    if (focus_k >= 0 && (m >> focus_k & 1u))
        choose((uint32_t)focus_k);
    else if (m && (BRK->pat.now < 0 || !(m >> BRK->pat.now & 1u)))
        choose((uint32_t)set_next(m, focus_k >= 0 ? focus_k : BRK->pat.now, 16));
}
static void brk2_set_mask(uint16_t m, int32_t focus_k)
{
    BRK2->pat.set = m;
    if (!m)
        BRK2->pat.rest = 1;
    if (mc_running())
        return;
    BRK2->pat.rest = (uint8_t)!m;
    if (focus_k >= 0 && (m >> focus_k & 1u))
        choose2((uint32_t)focus_k);
    else if (m && (BRK2->pat.now < 0 || !(m >> BRK2->pat.now & 1u)))
        choose2((uint32_t)set_next(m, focus_k >= 0 ? focus_k : BRK2->pat.now, 16));
}
static void brk_ahead(void)                       /* the main loop: next bar's Break 1 / Layer Break 2 decoded ahead (fair round-robin on ties) */
{
    int32_t w = -1, w2 = -1;
    int need1 = 0, need2 = 0;
    if (!mc_running())
        return;
    if (BRK->pat.set && BRK->pat.now >= 0) {
        w = (BRK->pat.set >> BRK->pat.now & 1u) ? set_next(BRK->pat.set, BRK->pat.now, 16) : set_next(BRK->pat.set, -1, 16);
        if (w == BRK->pat.now) {
            if (BRK->pat.next >= 0) {
                pend_ready = 0, BRK->pat.next = -1;
                if (stage_owner == 0) stage_owner = -1;
            }
        } else {
            need1 = (w >= 0);
        }
    } else if (BRK->pat.next >= 0) {
        pend_ready = 0, BRK->pat.next = -1;
        if (stage_owner == 0) stage_owner = -1;
    }
    if (BRK2->pat.set) {
        if (BRK2->pat.now < 0) {
            w2 = set_next(BRK2->pat.set, -1, 16);
            if (w2 >= 0)
                choose2((uint32_t)w2);            /* immediate first-arm swap frees staging buffer right away */
        } else {
            w2 = (BRK2->pat.set >> BRK2->pat.now & 1u) ? set_next(BRK2->pat.set, BRK2->pat.now, 16) : set_next(BRK2->pat.set, -1, 16);
            if (w2 == BRK2->pat.now) {
                if (BRK2->pat.next >= 0) {
                    pend2_ready = 0, BRK2->pat.next = -1;
                    if (stage_owner == 1) stage_owner = -1;
                }
            } else {
                need2 = (w2 >= 0);
            }
        }
    } else if (BRK2->pat.next >= 0) {
        pend2_ready = 0, BRK2->pat.next = -1;
        if (stage_owner == 1) stage_owner = -1;
    }
    if (need1 && (!need2 || !stage_turn)) {
        if (BRK->pat.next != w || !pend_ready || stage_owner != 0)
            choose((uint32_t)w);
    } else if (need2) {
        if (BRK2->pat.next != w2 || !pend2_ready || stage_owner != 1)
            choose2((uint32_t)w2);
    }
}

/* ---- the settings (the knobs) */
static volatile int32_t xf_ms = 4, nudge_ms = 0;
static volatile uint8_t fit_slice, bars_i = 1;    /* bars_i: 0 1/2 bar, 1 one bar, 2 two bars */
static volatile float b1_hpf = 60.0f;             /* Break 1: 2-pole HPF (<= 62 Hz = OFF; full-range default) */
static volatile int32_t b1_tight = 100;           /* Break 1: per-16th slice decay gate (20..100%) */
static volatile int32_t b1_pitch = 0;             /* Break 1: whole-break pitch (-12..+12 ST, adds to pitch lane) */
static volatile int32_t b1_pan = 0;               /* Break 1: constant-power stereo pan (-100..+100, 0 = C) */
static fx_svf_t k1flt;                            /* Break 1: 2-pole Butterworth high-pass filter */
static volatile float l2_hpf = 320.0f;            /* Break 2: 2-pole HPF (<= 62 Hz = OFF; default 320 Hz kick-free tops) */
static volatile int32_t l2_tight = 80;            /* Break 2: per-16th slice decay gate (20..100%; default 80% tight) */
static volatile int32_t l2_pitch = 0;             /* Break 2: whole-break pitch (-12..+12 ST) */
static volatile int32_t l2_pan = 15;              /* Break 2: constant-power stereo pan (-100..+100, default R15) */
static volatile uint8_t l2_fit_slice = 0;         /* Break 2: 0 VARI, 1 SLICE */
static volatile uint8_t l2_bars_i = 1;            /* Break 2: 0 1/2 bar, 1 one bar, 2 two bars */
static volatile int32_t l2_nudge_ms = 0;          /* Break 2: timing offset (-20..+20 ms) */
static volatile int32_t l2_xf_ms = 4;             /* Break 2: crossfade (0..20 ms, independent of Break 1) */
static fx_svf_t k2flt;                            /* Break 2: 2-pole Butterworth high-pass filter */
static const uint32_t BARS_T[3] = {48u, 96u, 192u};   /* the loop, in clock ticks */
static const char *const BARS_S[3] = {"1/2 bar", "1 bar", "2 bars"};
/* the break's pitch (BREAK's PITCH page): a lane of 2 bars x 16 steps in semitones, and each bar's own; the sampler's
 * repitch, with TAIL RUN reading on into the next slice (as an Akai triggered from a start point) and TAIL CUT ending
 * a raised slice at its own end (the gap before the next step). Every other bar line (tk / 96) picks the bar. All 0: plays as without it */
static volatile int8_t bp_st[2][16], bp_bar[2];
static volatile uint8_t bp_any;                   /* (any of it not 0: VARI plays by steps) */
static volatile uint8_t bp_tail;                  /* upward pitch tail: 0 CUT (ends at its slice's end), 1 RUN (reads on) */
static volatile uint8_t bp_mode;                  /* the break's voice: 0 S950 (the Akai's way, below), 1 CLEAN (cubic) */
static float BP_R[49];                            /* 2^(st / 12), st -24..+24 (app_init) */
static uint8_t bp_cur, bp_eb;                     /* the PITCH page's: the step picked, the bar shown (0, 1) */
static uint16_t bp_held;                          /* (its white keys held: the steps K1 and OCT change together) */
static void bp_sync(void)
{
    int i, a = bp_bar[0] | bp_bar[1];
    for (i = 0; i < 32; i++)
        a |= bp_st[i >> 4][i & 15];
    bp_any = (uint8_t)(a != 0);
}

/* ---- the bass voice: the line and variant of its part (BAS) */
static bass_t bass;
static int8_t bass_for_line = -1, bass_for_var = -1;
static volatile uint32_t brk_pct, brk_pct_max, bass_pct, bass_pct_max, pads_pct, pads_pct_max;  /* each voice's share of a block's time, % */
#define BASS_MIX 0.36f                            /* calibrated bass mix against dense Gen-2 breaks */

static bass_sound_t snd[BASS_SOUNDS] PLAT_POOL;    /* the sounds, as the BASS pages left them (from BASS_SOUND) */
static int8_t bass_snd_ov[BASS_LINES];            /* optional per-line bass sound override (-1 = factory BASS_LINE_SOUND) */
static int8_t bass_for_snd = -1;
static int bass_sound_idx(int32_t l)
{
    int32_t i = clamp(l, 0, (int32_t)BASS_LINES - 1);
    return bass_snd_ov[i] >= 0 && bass_snd_ov[i] < (int8_t)BASS_SOUNDS ? bass_snd_ov[i] : (int)pt_bass_sound(i);
}
static void bass_follow(void)                     /* the line and variant playing -> the voice (in the render) */
{
    int32_t l = BAS->pat.now, v = BAS->var.now, s;
    if (l < 0)
        return;
    s = bass_sound_idx(l);
    if (l == bass_for_line && v == bass_for_var && s == bass_for_snd)
        return;
    bass_set(&bass, &snd[s]);
    bass_line(&bass, pt_bass(l, v), pt_bass_n(l, v));
    bass_for_line = (int8_t)l, bass_for_var = (int8_t)v, bass_for_snd = (int8_t)s;
}
/* the break's variations: each break's own 11 (break_vars.h, from app/break_vars.json: the slice each 16th of the
 * bar plays, built from where that break's kicks and snares are; made by make_break_vars_h.py), 0 the original */
#include "break_vars.h"

/* ---- the pads (PADS): chord stabs, shared/stab.c (an analog synth's dub chords), sequenced like the bass: a white
 * key the pattern (two bars of chords, stab_data.h), a black key its variation (stab_vary); SEL the sound */
#include "../shared/stab.h"
#include "stab_data.h"
static stab_t stab PLAT_POOL __attribute__((aligned(32)));
static stab_sound_t stab_next;
static volatile uint8_t stab_pend;
static int8_t stab_pre;
static stab_ev_t stab_ev[32];                     /* the pattern playing, varied + bass-harmonized (the render's) */
static int8_t stab_for_pat = -1, stab_for_var = -1, stab_for_bpat = -1, stab_for_bvar = -1, stab_for_bon = -1;
static int stab_chord_fits(int rpc, uint8_t ch, int bp)
{
    const stab_chord_t *c = stab_chord_at(ch);
    int i, has_bass = 0;
    for (i = 0; i < (int)c->n; i++) {
        int iv = (rpc + c->st[i] - bp) % 12;
        if (iv < 0) iv += 12;
        if (iv == 0) has_bass = 1;
        if (iv == 1 || iv == 6) return 0;
        if (iv == 11 && rpc != bp) return 0;
    }
    if (bp != 0 && rpc != bp && !has_bass)
        return 0;
    return 1;
}
static uint8_t stab_pc_chord(int pc, uint8_t orig)
{
    static const uint8_t MAJ[12] = {0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0}; /* F,Gb,G,Ab,A,Bb,B,C,Db,D,Eb,E */
    int n = stab_chord_at(orig)->n;
    int maj = MAJ[(pc % 12 + 12) % 12];
    if (n >= 5)
        return (uint8_t)(maj ? C_MAJ9 : (orig == C_MIN11 ? C_MIN11 : C_MIN9));
    if (n == 4) {
        if ((orig == C_7SUS4 || orig == C_4THS) && !maj)
            return C_7SUS4;
        return (uint8_t)(maj ? C_MAJ7 : C_MIN7);
    }
    return (uint8_t)(maj ? C_SUS2 : C_MIN);
}
/* the pads' key when they follow the bass: F minor with the flat 9 (Gb) and the Dorian 6th (D); semitones from F */
#define PAD_KEY ((1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 10))
static int stab_in_key(int rpc, uint8_t ch)
{
    const stab_chord_t *c = stab_chord_at(ch);
    int i;
    for (i = 0; i < (int)c->n; i++)
        if (!(PAD_KEY >> (((rpc + c->st[i]) % 12 + 12) % 12) & 1u))
            return 0;
    return 1;
}
static int stab_nearest(int rpc, int bp, uint8_t orig, uint8_t *out)   /* the root it found (rpc or bp), or -1 */
{
    static const uint8_t TRY[] = {C_MIN9, C_MAJ9, C_MIN7, C_MAJ7, C_MIN11, C_DOM9, C_7SUS4, C_MIN69, C_SUS2, C_MIN,
                                  C_4THS};
    int n = stab_chord_at(orig)->n, pass, ri, k;
    for (pass = 0; pass < 2; pass++)              /* the same number of notes first, then any */
        for (ri = 0; ri < 2; ri++) {
            int r = ri ? bp : rpc;
            for (k = 0; k < (int)sizeof TRY; k++)
                if ((pass || stab_chord_at(TRY[k])->n == n) && stab_chord_fits(r, TRY[k], bp) && stab_in_key(r, TRY[k])) {
                    *out = TRY[k];
                    return r;
                }
        }
    return -1;
}
static void stab_keep_key(stab_ev_t *ev, uint32_t ne)   /* no bass to follow: the chords as written, kept in key */
{
    uint32_t i;
    for (i = 0; i < ne; i++) {
        stab_ev_t *e = &ev[i];
        int rpc = ((int)e->root % 12 + 12) % 12;
        uint8_t c1;
        if (e->chord >= STAB_NCHORDS || stab_in_key(rpc, e->chord))
            continue;
        if (stab_nearest(rpc, rpc, e->chord, &c1) < 0)
            e->vel = 0;
        else
            e->chord = c1;
    }
}
static void stab_harmonize(stab_ev_t *ev, uint32_t ne, const bass_note_t *bn, uint32_t nb)
{
    int8_t bpc[32];
    uint32_t i, s, b;
    int last = 0;
    for (s = 0; s < 32u; s++)
        bpc[s] = -1;
    for (i = 0; i < nb; i++) {
        int pc = ((int)bn[i].note - 29) % 12;
        uint32_t end = (uint32_t)bn[i].step + (uint32_t)bn[i].len;
        if (pc < 0) pc += 12;
        if (end > 32u) end = 32u;
        for (s = bn[i].step; s < end; s++)
            bpc[s] = (int8_t)pc;
    }
    for (b = 0; b < 2u; b++) {                    /* fill bar-start rests with that bar's first bass pitch */
        uint32_t s0 = b * 16u, s1 = s0 + 16u;
        int first = -1;
        for (s = s0; s < s1; s++)
            if (bpc[s] >= 0) { first = bpc[s]; break; }
        if (first >= 0)
            for (s = s0; s < s1 && bpc[s] < 0; s++)
                bpc[s] = (int8_t)first;
    }
    for (s = 0; s < 32u; s++) {
        if (bpc[s] < 0) bpc[s] = (int8_t)last;
        else last = bpc[s];
    }
    for (i = 0; i < ne; i++) {
        stab_ev_t *e = &ev[i];
        int bp = bpc[e->step & 31u];
        int oct = e->root >= 12 ? 12 : 0;
        int rpc = ((int)e->root % 12 + 12) % 12;
        uint8_t ch = e->chord, k;
        if (ch >= STAB_NCHORDS)                   /* a pattern bank's own chord: voiced as written, never harmonized */
            continue;
        if (!stab_chord_fits(rpc, ch, bp) || !stab_in_key(rpc, ch)) {
            uint8_t c1 = stab_pc_chord(rpc, ch);
            if (stab_chord_fits(rpc, c1, bp) && stab_in_key(rpc, c1)) {
                ch = c1;
            } else if (stab_chord_fits(bp, stab_pc_chord(bp, ch), bp) && stab_in_key(bp, stab_pc_chord(bp, ch))) {
                e->root = (int8_t)(bp + oct);
                rpc = bp;
                ch = stab_pc_chord(bp, ch);
            } else {                              /* the nearest chord on the written root, then on the bass, that
                                                   * fits the bass and keeps to the key; none: this chord rests */
                int r2 = stab_nearest(rpc, bp, ch, &c1);
                if (r2 < 0) {
                    e->vel = 0;
                    continue;
                }
                if (r2 != rpc) {
                    e->root = (int8_t)(r2 + oct);
                    rpc = r2;
                }
                ch = c1;
            }
            e->chord = ch;
        }
        for (k = 1u; k < e->len; k++) {           /* release cleanly before a clashing bass note enters */
            int bp2 = bpc[(e->step + k) & 31u];
            if (bp2 != bp && !stab_chord_fits(rpc, ch, bp2)) {
                e->len = k;
                break;
            }
        }
    }
}
static void stab_sound(int i)                     /* a preset (staged for the render: no torn struct copy) */
{
    const stab_sound_t *cur = stab_pend ? &stab_next : &stab.p;
    stab_sound_t q = STAB_SOUND[i];
    stab_pre = (int8_t)i;
    q.ldepth = cur->ldepth, q.lwave = cur->lwave, q.lrate = cur->lrate, q.lsync = cur->lsync;   /* (the LFO
                                                   * stays: SEL the sound under it) */
    stab_pend = 0;
    __asm__ volatile("" ::: "memory");
    stab_next = q;
    __asm__ volatile("" ::: "memory");
    stab_pend = 1;
}
static void stab_follow_snap(int32_t l, int32_t v, int32_t bl, int32_t bv, int bass_on)
{
    uint32_t ne;
    if (l < 0 || (l == stab_for_pat && v == stab_for_var
                  && bl == stab_for_bpat && bv == stab_for_bvar && bass_on == stab_for_bon))
        return;
    ne = stab_vary(pt_stab(l), pt_stab_n(l), v, stab_ev);
    if (bass_on && bl >= 0 && bl < (int32_t)BASS_LINES && bv >= 0 && bv < 12)
        stab_harmonize(stab_ev, ne, pt_bass(bl, bv), pt_bass_n(bl, bv));
    else
        stab_keep_key(stab_ev, ne);
    stab_line(&stab, stab_ev, ne);
    stab_for_pat = (int8_t)l, stab_for_var = (int8_t)v;
    stab_for_bpat = (int8_t)bl, stab_for_bvar = (int8_t)bv, stab_for_bon = (int8_t)bass_on;
}
/* ---- the jungle FX (SFX): shared/jfx.c (made, not sampled: an oscillator, its LFO and sweep, hiss, crackle, a low-pass,
 * a tube), sequenced like the pads: a white key a pattern (a sound and its notes on two bars, sfx_data.h), a black key
 * its variation; then a channel of their own: a delay (its repeats: feedback), a reverb, a compressor */
#include "../shared/jfx.h"
#include "sfx_data.h"
static jfx_t sfx PLAT_POOL __attribute__((aligned(32)));
static jfx_sound_t sfx_snd[SFX_N] PLAT_POOL;      /* the sounds, as the SFX pages left them (from SFX_SOUND) */
static jfx_ev_t sfx_ev[32];                       /* the pattern playing, varied (the render's) */
static int8_t sfx_for_pat = -1, sfx_for_var = -1, sfx_snd_cur = -1;
static volatile uint8_t sfx_dirty = 1;            /* UI edited sfx_snd[]: synced to sfx.p on CPU0 while CPU1 is idle */
static volatile int32_t sfx_pitch;                /* PITCH: semitones on every note */
static volatile int8_t bass_oct, pad_oct;         /* OCT- / OCT+ on the BASS and PADS pages: octaves on the bass line,
                                                   * the chords' root (-1..+1, -2..+1); the SFX's: PITCH by 12 */
static uint8_t slot_qi = 1;                        /* GLO's LOAD: a slot loads at the next 1, 2, 4-bar line */
static volatile uint8_t sfx_dmix = 70;            /* SFX private delay mix, 0..127 (reverb uses part[P_HITS].send[FX_REV]) */
static jfx_comp_t sfx_comp;
static volatile uint32_t sfx_pct, sfx_pct_max;
static volatile uint8_t sfx_cut;                  /* the last pattern unset: silent now, the delay's tail too */
static float sfx_cg = 1.0f;                       /* (its fade: 6 ms) */
static int32_t sfx_clr = -1;                      /* (then the delay's lines emptied, a little a sub-block: 46 ms;
                                                   *  -1: not) */
static jfx_sound_t *sfx_edited(void)
{
    int32_t l = part[P_HITS].pat.now;
    return &sfx_snd[l >= 0 && l < SFX_N ? l : 0];
}
static void sfx_follow_snap(int32_t l, int32_t v, int32_t pitch)   /* the pattern and variation playing -> the voice (in the render) */
{
    sfx.key = (int8_t)(53 + pitch);
    if (l < 0 || (l == sfx_for_pat && v == sfx_for_var))
        return;
    jfx_line(&sfx, sfx_ev, jfx_vary(pt_sfx(l), pt_sfx_n(l), v, sfx_ev));
    sfx.up = (int8_t)(v == JV_UP ? 12 : v == JV_DOWN ? -12 : 0);
    sfx.flip = (int8_t)(v == JV_FLIP);
    sfx_for_pat = (int8_t)l, sfx_for_var = (int8_t)v;
}
/* where in the break slice k of the loop plays from, and whether it joins its neighbours (no fade there) */
static uint32_t kslice(uint32_t k) { const uint8_t *o = k_order(BRK->pat.now, BRK->var.now); return o ? o[k & 15u] : k & 15u; }
static int kjoins_prev(uint32_t k) { return k == 0u ? kslice(0) == 0u && kslice(15) == 15u : kslice(k) == kslice(k - 1u) + 1u; }
static uint32_t kslice2(uint32_t k) { const uint8_t *o = k_order(BRK2->pat.now, BRK2->var.now); return o ? o[k & 15u] : k & 15u; }
static int kjoins2_prev(uint32_t k) { return k == 0u ? kslice2(0) == 0u && kslice2(15) == 15u : kslice2(k) == kslice2(k - 1u) + 1u; }

/* ---- pattern banks (PATB): any bass line, break's variations, pad or SFX pattern, and up to 16 chords of the pads'
 * own (exact voicings, never harmonized), uploaded over USB-MIDI as break banks are (tools/breakage_patterns.py) and
 * kept in flash in PLAT_XDATA0, which Breakage doesn't otherwise use:
 *   0x93000 the header (written LAST, so an interrupted upload leaves the built-in patterns), then from 0x93018 to
 *   0x96FFF the records (16,360 B): each a patb_rec_t and its payload, padded to 4 bytes
 * Payloads (a name: 16 bytes, NUL-terminated):
 *   PK_BASS  index line:  sound, 12 counts (the line, its 11 variants), 11 variant names, then the notes (3 bytes each)
 *   PK_KORD  index break: 11 x (a variation's name, the 16 slices' order)
 *   PK_STAB  index pattern: count (1..16), the chords (5 bytes each: step, len, root, chord, vel)
 *   PK_SFXP  index pattern: count (1..16), the notes (4 bytes each: step, len, note, vel)
 *   PK_CHRD  index k (chord STAB_NCHORDS + k): count (1..STAB_MAXN), 5 semitones from the root
 * A pattern the bank doesn't hold plays its built-in one. */
#define PATB_MAGIC    0x42544150u                 /* "PATB" */
#define PATB_VER      1u
#define PATB_CMD      0x49u                       /* APP_USB_CMD: upload a .patb pattern bank */
#define PATB_HDR_SEC  0x93000u
#define PATB_DATA     (PATB_HDR_SEC + 24u)       /* (just after the header: sizeof (patb_hdr_t)) */
#define PATB_MAX_DATA (4u * 4096u - 24u)
#define PATB_NAME     16u
enum { PK_BASS = 1, PK_KORD, PK_STAB, PK_SFXP, PK_CHRD, PK_KGL };   /* (PK_KGL: the step edits' only, below) */
typedef struct { uint32_t magic, version, nrec, data_bytes, data_crc, hdr_crc; } patb_hdr_t;
typedef struct { uint8_t kind, index; uint16_t bytes; char name[PATB_NAME]; } patb_rec_t;
_Static_assert(sizeof(patb_rec_t) == 20u && sizeof(patb_hdr_t) == 24u, "PATB layout (tools/breakage_patterns.py)");
_Static_assert(sizeof(bass_note_t) == 3u && sizeof(stab_ev_t) == 5u && sizeof(jfx_ev_t) == 4u,
               "PATB pattern layouts (tools/breakage_patterns.py)");
static const patb_hdr_t *patb;                    /* the bank playing (0: the built-in patterns) */
static const uint8_t *pt_rec[PK_SFXP][PT_N];      /* each pattern's payload in the bank, [kind - 1][key] (0: built-in) */
static stab_chord_t pt_chord[STAB_NCHORDS_X];     /* the bank's chords (their names in the flash) */
static uint32_t pt_nchord;
#define PT_REC(kind, l) pt_rec[(kind) - 1][(l) & 15u]
#define PT_NAME(p) ((const char *)(p) - PATB_NAME)   /* (a payload's record name: just before it) */
#define PT_BASS_NOTES (13u + 11u * PATB_NAME)     /* (a PK_BASS payload: where its notes start) */

static const bass_note_t *pt_bass(uint32_t l, uint32_t v)
{
    const uint8_t *p = PT_REC(PK_BASS, l);
    uint32_t o = PT_BASS_NOTES, i;
    if (!p)
        return &BASS_PAT[BASS_OFF[l & 15u][v % 12u]];
    for (i = 0; i < v % 12u; i++)
        o += 3u * p[1u + i];
    return (const bass_note_t *)(const void *)(p + o);
}
static uint32_t pt_bass_n(uint32_t l, uint32_t v) { const uint8_t *p = PT_REC(PK_BASS, l); return p ? p[1u + v % 12u] : BASS_N[l & 15u][v % 12u]; }
static uint32_t pt_bass_sound(uint32_t l) { const uint8_t *p = PT_REC(PK_BASS, l); return p ? p[0] : BASS_LINE_SOUND[l & 15u]; }
static const char *pt_bass_name(uint32_t l) { const uint8_t *p = PT_REC(PK_BASS, l); return p ? PT_NAME(p) : BASS_LINE_NAME[l & 15u]; }
static const char *pt_bass_vname(uint32_t l, uint32_t v)
{
    const uint8_t *p = PT_REC(PK_BASS, l);
    return p ? (const char *)p + 13u + (v % 11u) * PATB_NAME : BASS_VAR_NAME[l & 15u][v % 11u];
}
static const uint8_t *pt_korder(uint32_t b, uint32_t v)
{
    const uint8_t *p = PT_REC(PK_KORD, b);
    return p ? p + (v % 11u) * (PATB_NAME + 16u) + PATB_NAME : KORDER[b & 15u][v % 11u];
}
static const char *pt_kvar_name(uint32_t b, uint32_t v)
{
    const uint8_t *p = PT_REC(PK_KORD, b);
    return p ? (const char *)p + (v % 11u) * (PATB_NAME + 16u) : KVAR_NAME[b & 15u][v % 11u];
}
static uint32_t pt_off(const uint8_t *n, uint32_t l) { uint32_t o = 0, i; for (i = 0; i < (l & 15u); i++) o += n[i]; return o; }
static const stab_ev_t *pt_stab(uint32_t l) { const uint8_t *p = PT_REC(PK_STAB, l); return p ? (const stab_ev_t *)(const void *)(p + 1) : &STAB_PAT[pt_off(STAB_PAT_N, l)]; }
static uint32_t pt_stab_n(uint32_t l) { const uint8_t *p = PT_REC(PK_STAB, l); return p ? p[0] : STAB_PAT_N[l & 15u]; }
static const char *pt_stab_name(uint32_t l) { const uint8_t *p = PT_REC(PK_STAB, l); return p ? PT_NAME(p) : STAB_PAT_NAME[l & 15u]; }
static const jfx_ev_t *pt_sfx(uint32_t l) { const uint8_t *p = PT_REC(PK_SFXP, l); return p ? (const jfx_ev_t *)(const void *)(p + 1) : &SFX_PAT[pt_off(SFX_PAT_N, l)]; }
static uint32_t pt_sfx_n(uint32_t l) { const uint8_t *p = PT_REC(PK_SFXP, l); return p ? p[0] : SFX_PAT_N[l & 15u]; }

static void patb_builtin(void)                    /* every pattern its built-in one */
{
    uint32_t i;
    memset(pt_rec, 0, sizeof pt_rec);
    for (i = 0; i < STAB_NCHORDS_X; i++)
        pt_chord[i] = STAB_CHORD[0];
    pt_nchord = 0;
    patb = 0;
}
static int patb_named(const char *s) { return s[0] != 0 && s[PATB_NAME - 1u] == 0; }
static int patb_events(const uint8_t *p, uint32_t n, uint32_t esz, uint32_t chord_at)   /* count, then events */
{
    uint32_t i;
    if (p[0] < 1u || p[0] > 16u || n != 1u + esz * p[0])
        return 0;
    for (i = 0; i < p[0]; i++)
        if (p[1u + i * esz] > 31u || (chord_at && p[1u + i * esz + chord_at] >= STAB_NCHORDS + STAB_NCHORDS_X))
            return 0;
    return 1;
}
static int patb_rec(const patb_rec_t *r)          /* one record: checked, then playing; 0 = a bad bank */
{
    const uint8_t *p = (const uint8_t *)(r + 1);
    uint32_t n = r->bytes, l = r->index, v, k;
    if (!patb_named(r->name))
        return 0;
    switch (r->kind) {
    case PK_BASS:
        if (l >= PT_N || n < PT_BASS_NOTES || p[0] >= BASS_SOUNDS)
            return 0;
        for (v = 0, k = PT_BASS_NOTES; v < 12u; v++)
            k += 3u * p[1u + v];
        if (k != n)
            return 0;
        for (v = 0; v < 11u; v++)
            if (!patb_named((const char *)p + 13u + v * PATB_NAME))
                return 0;
        break;
    case PK_KORD:
        if (l >= PT_N || n != 11u * (PATB_NAME + 16u))
            return 0;
        for (v = 0; v < 11u; v++) {
            const uint8_t *q = p + v * (PATB_NAME + 16u);
            if (!patb_named((const char *)q))
                return 0;
            for (k = 0; k < 16u; k++)
                if (q[PATB_NAME + k] > 15u)
                    return 0;
        }
        break;
    case PK_STAB:
        if (l >= PT_N || !patb_events(p, n, 5u, 3u))
            return 0;
        break;
    case PK_SFXP:
        if (l >= PT_N || !patb_events(p, n, 4u, 0u))
            return 0;
        break;
    case PK_CHRD:
        if (l >= STAB_NCHORDS_X || n != 1u + STAB_MAXN || p[0] < 1u || p[0] > STAB_MAXN)
            return 0;
        pt_chord[l].name = r->name, pt_chord[l].n = p[0];
        for (k = 0; k < STAB_MAXN; k++)
            pt_chord[l].st[k] = (int8_t)p[1u + k];
        if (pt_nchord < l + 1u)
            pt_nchord = l + 1u;
        return 1;
    default:
        return 0;
    }
    PT_REC(r->kind, l) = p;
    return 1;
}
static uint32_t patb_hdr_crc(const patb_hdr_t *h)
{
    patb_hdr_t t = *h;
    t.hdr_crc = 0;
    return ~brkb_crc_step(0xFFFFFFFFu, (const uint8_t *)&t, (uint32_t)sizeof t);
}
static int patb_hdr_ok(const patb_hdr_t *h)
{
    return h->magic == PATB_MAGIC && h->version == PATB_VER && h->data_bytes <= PATB_MAX_DATA && h->nrec <= 256u
        && patb_hdr_crc(h) == h->hdr_crc;
}
static void patb_load(void)                       /* the bank in flash, if a good one, over the built-in patterns */
{
    const patb_hdr_t *h = (const patb_hdr_t *)(const void *)plat_data(PATB_HDR_SEC);
    const uint8_t *d = plat_data(PATB_DATA);
    uint32_t i, o = 0;
    patb_builtin();
    if (h && d && patb_hdr_ok(h) && ~brkb_crc_step(0xFFFFFFFFu, d, h->data_bytes) == h->data_crc) {
        for (i = 0; i < h->nrec; i++) {
            const patb_rec_t *r = (const patb_rec_t *)(const void *)(d + o);
            if (o + (uint32_t)sizeof *r > h->data_bytes || o + (uint32_t)sizeof *r + r->bytes > h->data_bytes || !patb_rec(r))
                break;
            o += (uint32_t)sizeof *r + ((r->bytes + 3u) & ~3u);
        }
        if (i == h->nrec)
            patb = h;
        else
            patb_builtin();                       /* (a bad record: none of it) */
    }
    stab_chords_extra(pt_chord, pt_nchord);
    bass_for_var = -1, stab_for_var = -1, sfx_for_var = -1;   /* the voices take the patterns again (their sounds kept) */
}

/* ---- step edits (#47): the patterns changed on the box (SEQ: the STEPS page), played over the pattern bank's and the
 * built-in ones. Kept in the flash a moment after the clock stops, in two sectors of their own (A/B: the good one with
 * the higher seq is read): 0xFA000 and 0xFB000, the last two of the break bank's Data C, which a bank of 16 one-bar
 * breaks (250 KB at most) never reaches (BRKB_REG_C_SZ leaves them out). 3840 B of each (plat.h: 0xF00.. kept erased).
 *   a ped_hdr_t, then records: kind (PK_*), key (0..15), variation (0: the original), bytes, then the payload:
 *   PK_KORD  the 16 slices' order
 *   PK_KGL   the 16 steps' gate and level: gate cut << 4 | level cut, 0..7 each (0: all of the step, 0 dB)
 * A record of a kind this firmware doesn't know is passed over. An edit that matches the pattern under it is dropped. */
#define PED_SEC_A  0xFA000u
#define PED_SEC_B  0xFB000u
#define PED_MAX    3840u
#define PED_MAGIC  0x54444550u                    /* "PEDT" */
#define PED_VER    1u
#define PED_NK     64u                            /* the break orders the box can hold changed */
typedef struct { uint32_t magic, version, seq, bytes, crc; } ped_hdr_t;
/* (the tables in the pool: .data+.bss is nearly full, and the editors for bass, pads and SFX come next; the save
 * writes record by record, with no buffer) */
static uint8_t ped_kord[PED_NK][16] PLAT_POOL;
static uint8_t ped_kgl[PED_NK][16] PLAT_POOL;     /* (each edit's steps' gate and level: 0, as the pattern) */
static uint8_t ped_kown[PED_NK] PLAT_POOL;        /* key * 12 + variation + 1 (0: free) */
static int8_t ped_ki[16][12] PLAT_POOL;           /* break, variation: its order in ped_kord (-1: none) */
static uint32_t ped_seq, ped_on_b, ped_dirty, ped_saved, ped_t_edit;

static const uint8_t *k_base(int32_t b, int32_t v) { return v > 0 ? pt_korder((uint32_t)b, (uint32_t)(v - 1)) : 0; }
static const uint8_t *k_order(int32_t b, int32_t v)
{
    int8_t i;
    if (b < 0)
        return 0;
    i = ped_ki[b & 15][(uint32_t)v % 12u];
    return i >= 0 ? ped_kord[i] : k_base(b, v);
}
static const uint8_t *k_gl(int32_t b, int32_t v)  /* break b's variation v: its steps' gate and level (0: none) */
{
    int8_t i;
    if (b < 0)
        return 0;
    i = ped_ki[b & 15][(uint32_t)v % 12u];
    return i >= 0 ? ped_kgl[i] : 0;
}
static uint32_t ped_kcount(void) { uint32_t i, n = 0; for (i = 0; i < PED_NK; i++) n += ped_kown[i] != 0; return n; }
static void ped_clear(void)
{
    memset(ped_ki, 0xFF, sizeof ped_ki);
    memset(ped_kown, 0, sizeof ped_kown);
    ped_ver++;
}
static int32_t ped_kslot(int32_t b, int32_t v)    /* break b's variation v, to change: its edit, made a copy of what
                                                   * plays the first time (-1: full) */
{
    int8_t i;
    uint32_t j, k;
    if (b < 0)
        return -1;
    b &= 15, v = (int32_t)((uint32_t)v % 12u);
    i = ped_ki[b][v];
    if (i >= 0)
        return i;
    for (j = 0; j < PED_NK && ped_kown[j]; j++)
        ;
    if (j == PED_NK)
        return -1;
    {
        const uint8_t *o = k_base(b, v);
        for (k = 0; k < 16u; k++)
            ped_kord[j][k] = o ? o[k] : (uint8_t)k;
        memset(ped_kgl[j], 0, 16);
    }
    ped_kown[j] = (uint8_t)(b * 12 + v + 1);
    ped_ki[b][v] = (int8_t)j;
    return (int32_t)j;
}
static uint8_t *ped_kedit(int32_t b, int32_t v) { int32_t i = ped_kslot(b, v); return i < 0 ? 0 : ped_kord[i]; }
static uint8_t *ped_gledit(int32_t b, int32_t v) { int32_t i = ped_kslot(b, v); return i < 0 ? 0 : ped_kgl[i]; }
static void ped_changed(void) { ped_ver++, ped_dirty = 1, ped_t_edit = plat_ms(); }
static void ped_drop_same(void)                    /* the edits back to the pattern under them: dropped */
{
    uint32_t i;
    for (i = 0; i < PED_NK; i++)
        if (ped_kown[i]) {
            int32_t b = (ped_kown[i] - 1) / 12, v = (ped_kown[i] - 1) % 12;
            const uint8_t *o = k_base(b, v);
            uint32_t k, same = 1;
            for (k = 0; k < 16u; k++)
                same &= ped_kord[i][k] == (o ? o[k] : k) && !ped_kgl[i][k];
            if (same)
                ped_ki[b][v] = -1, ped_kown[i] = 0;
        }
}
static int ped_rec(uint32_t sec, uint32_t *off, uint32_t *crc, uint32_t kind, uint32_t own, const uint8_t *p16)
{                                                 /* one record written at *off (no buffer: straight to the flash) */
    uint8_t r[20];
    if (*off + sizeof r > PED_MAX)
        return -1;
    r[0] = (uint8_t)kind, r[1] = (uint8_t)((own - 1u) / 12u), r[2] = (uint8_t)((own - 1u) % 12u), r[3] = 16u;
    memcpy(r + 4, p16, 16);
    *crc = brkb_crc_step(*crc, r, sizeof r);
    if (plat_data_write(sec + *off, r, sizeof r) != 0)
        return -1;
    *off += sizeof r;
    return 0;
}
static int ped_save(void)                         /* into the older sector, record by record, its header last; 0 = done */
{
    ped_hdr_t h;
    uint32_t i, k, gl, off = (uint32_t)sizeof h, crc = 0xFFFFFFFFu, sec = ped_on_b ? PED_SEC_A : PED_SEC_B;
    ped_drop_same();
    if (plat_data_erase(sec) != 0)
        return -1;
    for (i = 0; i < PED_NK; i++)
        if (ped_kown[i]) {
            for (k = 0, gl = 0; k < 16u; k++)
                gl |= ped_kgl[i][k];
            if (ped_rec(sec, &off, &crc, PK_KORD, ped_kown[i], ped_kord[i]) != 0
                || (gl && ped_rec(sec, &off, &crc, PK_KGL, ped_kown[i], ped_kgl[i]) != 0))
                return -1;
        }
    h.magic = PED_MAGIC, h.version = PED_VER, h.seq = ped_seq + 1u, h.bytes = off - (uint32_t)sizeof h, h.crc = ~crc;
    if (plat_data_write(sec, &h, (uint32_t)sizeof h) != 0)
        return -1;
    ped_seq = h.seq, ped_on_b = sec == PED_SEC_B;
    ped_saved++;
    return 0;
}
static const ped_hdr_t *ped_good(uint32_t sec)
{
    const ped_hdr_t *h = (const ped_hdr_t *)(const void *)plat_data(sec);
    if (!h || h->magic != PED_MAGIC || h->version != PED_VER || h->bytes > PED_MAX - sizeof *h
        || ~brkb_crc_step(0xFFFFFFFFu, (const uint8_t *)(h + 1), h->bytes) != h->crc)
        return 0;
    return h;
}
static void ped_load(void)                        /* the edits kept, if any */
{
    const ped_hdr_t *a = ped_good(PED_SEC_A), *b = ped_good(PED_SEC_B), *h;
    const uint8_t *d;
    uint32_t o = 0;
    ped_clear();
    ped_seq = 0, ped_on_b = 1;                    /* (none: the first save goes to A) */
    h = a && (!b || a->seq >= b->seq) ? a : b;
    if (!h)
        return;
    ped_seq = h->seq, ped_on_b = h == b;
    d = (const uint8_t *)(h + 1);
    while (o + 4u <= h->bytes && o + 4u + d[o + 3] <= h->bytes) {
        const uint8_t *r = d + o;
        if (r[0] == PK_KORD && r[1] < 16u && r[2] < 12u && r[3] == 16u) {
            uint8_t *q = ped_kedit(r[1], r[2]);
            uint32_t k;
            if (!q)
                break;
            for (k = 0; k < 16u; k++)
                q[k] = r[4 + k] & 15u;
        } else if (r[0] == PK_KGL && r[1] < 16u && r[2] < 12u && r[3] == 16u) {
            uint8_t *q = ped_gledit(r[1], r[2]);
            uint32_t k;
            if (!q)
                break;
            for (k = 0; k < 16u; k++)
                q[k] = r[4 + k] & 0x77u;
        }
        o += 4u + r[3];
    }
    ped_ver++;
}
static void ped_keep(void)                        /* the main loop: saved a moment after the clock stops (and the last
                                                   * edit a second old) */
{
    static uint32_t t_stop;
    uint32_t now = plat_ms();
    if (mc_running()) {
        t_stop = now;
        return;
    }
    if (!ped_dirty || now - t_stop < 2000u || now - ped_t_edit < 1000u)
        return;
    if (ped_save() == 0)
        ped_dirty = 0;
    else
        ped_t_edit = now;                         /* (tried again in a second) */
}


/* ---- the effects: three send slots (the delay, the reverb, the mod) and the master section, loom's (compiled in dsp_o2.c) */
static uint32_t fxs_mem[NFXS][(FXSLOT_BYTES + 3u) / 4u] PLAT_POOL __attribute__((aligned(32)));
static uint32_t mst_mem[(MASTER_BYTES + 3u) / 4u] PLAT_POOL __attribute__((aligned(32)));
static inline fxslot_t *fxslot_at(int k) { return (fxslot_t *)(void *)fxs_mem[k]; }
#define MST ((master_t *)(void *)mst_mem)
static void bs_zero16(int16_t *b, int32_t n) { int32_t i; for (i = 0; i < n; i++) b[i] = 0; }
static int16_t dly_l[FX_DLY_LEN] PLAT_POOL, dly_r[FX_DLY_LEN] PLAT_POOL, rv_line[FX_RV_LEN] PLAT_POOL;
static int16_t sdly_l[FX_DLY_LEN] PLAT_POOL __attribute__((aligned(32))), sdly_r[FX_DLY_LEN] PLAT_POOL __attribute__((aligned(32)));
static uint8_t fx_pick[NFXS] = {FXT_DELAY, FXT_REVERB + RV_PLATE, FXT_CHORUS, FXT_DELAY};
static uint8_t fx_kn[NFXS][4], dly_width = 127;
#define DLY_LO_DEF 43                             /* the delays' low cut: ~150 Hz (0 = 20 Hz, off .. 127 = 8 kHz) */
static uint8_t dly_lo = DLY_LO_DEF, sdly_lo = DLY_LO_DEF;   /* (SHIFT + TONE on DELAY and on the SFX's delay) */
static float dly_lo_hz(int v) { return 20.0f * fm_exp2f((float)v * (8.64f / 127.0f)); }   /* (loomfx's fx_filter) */
static volatile uint32_t fx_pct, fx_pct_max;      /* the effects' and the master's share of a block's time, % */
#define MIX_IN 2.5f                               /* the master takes the groups 8 dB down (MST_HEADROOM): made up */

static void fx_load(int k, int pick)              /* a slot's effect and its own defaults */
{
    const uint8_t *d = pick < FXT_REVERB ? FXT_DEFAULT[pick] : pick == FXT_REVERB + RV_PLATE ? FXT_DEFAULT[FXT_REVERB]
                     : pick == FXT_REVERB + RV_LUSH ? RV_LUSH_DEFAULT : RV_SPU_DEFAULT;
    int i;
    for (i = 0; i < 4; i++)
        fx_kn[k][i] = d[i];
    fx_pick[k] = (uint8_t)pick;
    fx_set(fxslot_at(k), pick, fx_kn[k]);
}
static brk_drum_sc_t drum_sc PLAT_POOL;           /* unified drum-keyed sidechain ducking & transient softener (#13-15) */
static int pump_norm_by(int v) { return (v == PB_KICK || v == PB_T1 || v == PB_HITS || v == PB_SPLIT) ? v : PB_METRO; }
static float pump_shown_db(void)
{
    return master_get(MST, MS_PUMP_BY) == PB_METRO ? master_pump_db(MST) : drum_sc.db_view;
}
static const char *pump_mode_name(int v)
{
    return v == PB_KICK ? "KICK>BASS" : v == PB_HITS ? "HITS>BASS" : v == PB_SPLIT ? "SPLIT>BASS" : v == PB_T1 ? "KICK>ALL"
                                                                                                    : "BEAT>ALL";
}
static int pump_next_by(int v, int dir)
{
    static const uint8_t M[5] = {PB_KICK, PB_HITS, PB_SPLIT, PB_T1, PB_METRO};
    int i = 0;
    while (i < 4 && M[i] != v) i++;
    return M[(i + (dir >= 0 ? 1 : 4)) % 5];
}
static void fx_start(void)
{
    fx_init(fxslot_at(FX_DLY), dly_l, dly_r, 0);
    fx_init(fxslot_at(FX_REV), 0, 0, rv_line);
    fx_init(fxslot_at(FX_MOD), 0, 0, 0);
    fx_load(FX_DLY, fx_pick[FX_DLY]);
    fx_load(FX_REV, fx_pick[FX_REV]);
    fx_load(FX_MOD, fx_pick[FX_MOD]);
    fx_init(fxslot_at(FX_SDLY), sdly_l, sdly_r, 0);    /* the SFX channel's: a dotted 1/8, dub repeats */
    fx_load(FX_SDLY, FXT_DELAY);
    fx_kn[FX_SDLY][0] = (uint8_t)((8 * 128 + 64) / FX_DL_N);
    fx_kn[FX_SDLY][2] = 92;
    fx_set(fxslot_at(FX_SDLY), FXT_DELAY, fx_kn[FX_SDLY]);
    fx_filter(fxslot_at(FX_DLY), dly_lo, 127);    /* the low cut on the sends, before the line: the repeats stay thin */
    fx_filter(fxslot_at(FX_SDLY), sdly_lo, 127);
    sfx_comp.thr = -18.0f, sfx_comp.ratio = 4.0f, sfx_comp.att = 3.0f, sfx_comp.rel = 150.0f;
    jfx_comp_init(&sfx_comp);
    master_init(MST);
    master_set(MST, MS_PUMP_BY, PB_METRO);       /* PB_KICK (KICK>BASS), PB_T1 (KICK>ALL), or PB_METRO (BEAT>ALL) */
    master_set(MST, MS_PUMP_ACC, 0);
    brk_drum_reset(&drum_sc);
}

/* ---- the LFOs (LFO): two the same, LFO 1 and LFO 2 (issue #17), each one threecycle, three stages (each its rate,
 * shape and length in 16ths: shared/bass.c's lens / stage_at / lfo_shape, as the simulator's), locked to the clock;
 * each its ROUTE, DEPTH (octaves), CUT and REZ and preset. On the bass it multiplies the cutoff, on the pads it moves
 * their cutoff, on a break it moves a low-pass of its own from CUT up DEPTH octaves. Both may go to the same place:
 * their octaves add (a break's low-pass takes CUT and REZ from the lower-numbered LFO routed there). The simulator's
 * ten presets on SEL+PRESET; a SEL tap picks the LFO the pages edit */
static const struct { const char *name; uint8_t l[3], s[3]; } LFO_PRE[10] = {
    {"speed up", {BASS_4N, BASS_8N, BASS_16N}, {8, 4, 4}},
    {"speed up 2", {BASS_4N, BASS_8N, BASS_16N}, {16, 8, 8}},
    {"slow riser", {BASS_2N, BASS_4N, BASS_8N}, {16, 8, 8}},
    {"faster still", {BASS_8N, BASS_16N, BASS_32N}, {8, 4, 4}},
    {"slow down", {BASS_16N, BASS_8N, BASS_4N}, {4, 4, 8}},
    {"wub to trip", {BASS_4N, BASS_8N, BASS_8T}, {4, 4, 8}},
    {"triplet roll", {BASS_8N, BASS_8T, BASS_16T}, {8, 4, 4}},
    {"neuro switch", {BASS_16N, BASS_8T, BASS_16T}, {4, 8, 4}},
    {"end fill", {BASS_4N, BASS_8N, BASS_32N}, {12, 2, 2}},
    {"half-time", {BASS_1M, BASS_4N, BASS_8T}, {16, 8, 8}},
};
enum { LTO_BASS, LTO_BREAK, LTO_BRK2, LTO_DRUMS, LTO_PADS, LTO_NONE, NLTO };   /* (PADS, NONE appended: presets keep 0..4) */
#define NLFO 2
typedef struct {
    lfo_cyc_t c;                                  /* the threecycle: its lfo (the span), l, h, s */
    volatile float oct, base, q;                  /* DEPTH (octaves, 0: off); a break's low-pass: CUT, REZ */
    volatile float shown_w;                       /* for the view: its value now (0..1) */
    float g[3];                                   /* the render's: each stage's gain (a 1 ms crossfade) */
    float q_cached, inv_q;                        /* (REZ as the filter takes it) */
    int32_t last16;
    volatile int8_t pre;                          /* the preset (-1: changed by hand) */
    volatile uint8_t to;                          /* LTO_BASS..LTO_PADS, or LTO_NONE (completely off) */
    uint8_t k;                                    /* the stage playing */
} glfo_t;
static glfo_t lfo[NLFO];                          /* (set up by lfo_start; in .bss: .pool's headroom is less) */
static uint8_t lfo_cur;                           /* the LFO the pages edit (0: LFO 1, 1: LFO 2) */
#define LE (&lfo[lfo_cur])
static volatile float lfo_shown_pos = -1.0f;      /* for the view: the clock in 16ths (-1: stopped) */
static volatile float lfo_shown_hz[2];            /* for the breaks' views: their low-pass now (0: none moving) */
static float lfo_pos;
static fx_svf_t kflt, kflt2;                      /* the LFOs' low-passes on Break 1 and Break 2 */
static void lfo_preset(glfo_t *f, int i)
{
    int k;
    for (k = 0; k < 3; k++) {
        f->c.l[k] = LFO_PRE[i].l[k];
        f->c.s[k] = LFO_PRE[i].s[k];
    }
    f->pre = (int8_t)i;
}
static void lfo_reset(glfo_t *f)                  /* as at power-on: off, to the bass, the first preset, sine stages
                                                   * (the render's own state left as it is: it may be playing) */
{
    int k;
    f->oct = 0.0f, f->to = LTO_BASS, f->base = 400.0f, f->q = 4.0f;
    memset(&f->c, 0, sizeof f->c);
    f->c.lfo = BASS_THREE;
    for (k = 0; k < 3; k++)
        f->c.h[k] = BASS_W_SINE;
    lfo_preset(f, 0);
}
static void lfo_start(void)
{
    int i;
    for (i = 0; i < NLFO; i++) {
        memset(&lfo[i], 0, sizeof lfo[i]);
        lfo[i].q_cached = -1.0f, lfo[i].last16 = -1;
        lfo_reset(&lfo[i]);
    }
}
/* an LFO's value at a place (16ths since bar 1) in stage k: 0..1 */
static float lfo_at(const glfo_t *f, int k, float pos)
{
    return lfo_shape(f->c.h[k], pos * B_INV_PERIOD[BASS_IS_RATE(f->c.l[k]) ? f->c.l[k] : BASS_4N], 1.0f);
}

/* ---- the render */
#define RB 64u                                    /* the render's sub-block: the effects and the master take it */
static float rb_pad_l[RB] PLAT_POOL __attribute__((aligned(32)));
static float rb_pad_r[RB] PLAT_POOL __attribute__((aligned(32)));
static float rb_sfx[RB] PLAT_POOL __attribute__((aligned(32)));
static float rb_pl[RB] PLAT_POOL, rb_pr[RB] PLAT_POOL;
static float rb_brk[RB] PLAT_POOL, rb_brk2[RB] PLAT_POOL, rb_bass_l[RB] PLAT_POOL, rb_bass_r[RB] PLAT_POOL, rb_l[RB] PLAT_POOL, rb_r[RB] PLAT_POOL;
/* double-buffered block FX sends & sub-block lag-compensated FX returns (CPU1 reads prev while CPU0 fills cur;
 * only one RB=64 sub-block of fx_ret_l/r is ever live between CPU1's write and CPU0's sum before the next dispatch) */
static float fx_snd_buf[2][NFX][APP_BLOCK] PLAT_POOL __attribute__((aligned(32)));
static float fx_ret_l[NFX][RB] PLAT_POOL __attribute__((aligned(32)));
static float fx_ret_r[NFX][RB] PLAT_POOL __attribute__((aligned(32)));
static uint8_t fx_buf_idx;
static uint8_t fx_any_prev[NFX];
static int32_t last_beat = -1;
static float gain_now, amp, kon = 1.0f, k2on = 0.0f, bon = 1.0f, pon = 1.0f;   /* (kon, k2on, bon, pon: resting ramps) */
/* what the views show, from each block: the peaks (the break, the bass, the three returns, the output L R) and a history
 * of the dry and the wet, a column a block (240 of them: 1.4 s), in dB above -48 (0..48) */
enum { MT_BRK, MT_BASS, MT_HITS, MT_PADS, MT_DLY, MT_REV, MT_MOD, MT_L, MT_R, MT_BRK2, NMT };
static volatile float mt_pk[NMT];
static volatile uint8_t hist_dry[240] PLAT_POOL, hist_wet[240] PLAT_POOL;
static volatile uint8_t hist_w;
static float rb_tl[RB] PLAT_POOL __attribute__((aligned(32))), rb_tr[RB] PLAT_POOL __attribute__((aligned(32)));
static uint8_t db48(float pk) { float d = pk > 1e-6f ? 6.0206f * fm_log2f(pk) + 48.0f : 0.0f; return (uint8_t)(d < 0.0f ? 0.0f : d > 48.0f ? 48.0f : d); }                       /* amp: a 5 ms fade on Start / Stop (no click) */
static volatile int32_t shown_tick = -1;
static volatile float shown_phase = -1.0f;        /* where the playhead is in Break 1, 0..1 (-1: stopped) */
static volatile float shown_phase2 = -1.0f;       /* where the playhead is in Layer Break 2, 0..1 (-1: stopped) */
static int32_t last_bar = -1;
static int32_t vc_bar = -1;                       /* (the pads' and the SFX's: their bar lines, ahead of the dispatch) */

/* CPU1 worker descriptors (cache-line aligned; disjoint fields between voice job and lag-FX job) */
static struct {
    uint32_t o, m;
    int psil, hsil, do_fx0, do_sdly;
    float hgain;
    int8_t pad_pat, pad_var, sfx_pat, sfx_var, bass_pat, bass_var;
    uint8_t bass_on;
    int32_t sfx_pitch;
    float spt;
    int32_t tk[RB];                               /* the sub-block's clock, a tick a sample (CPU0's pre-pass, before
                                                   * the dispatch: the triggers at their samples) */
    uint8_t pr[RB], sr[RB];                       /* the pads' and the SFX's resting, a sample each */
    uint32_t tp __attribute__((aligned(32)));
    uint32_t ts, tf;
    uint8_t sdly_ran;
} c1_vjob __attribute__((aligned(32)));

static struct {
    uint32_t o, m;
    uint8_t prev_idx;
    uint8_t lag_on[NFX];
    uint8_t any_prev[NFX];
    uint32_t tf __attribute__((aligned(32)));
    uint8_t ran[4][NFX];
} c1_fjob __attribute__((aligned(32)));

static uint32_t c1_run_lag_fx(uint32_t sb, uint32_t o, uint32_t m)
{
    uint32_t q0 = plat_ticks24();
    int k;
    for (k = 0; k < NFX; k++) {
        if (!c1_fjob.lag_on[k]) {
            c1_fjob.ran[sb][k] = 0;
            continue;
        }
        if (c1_fjob.any_prev[k] || (k != FX_MOD && fx_awake(fxslot_at(k)))) {
            c1_fjob.ran[sb][k] = 1;
            brk_zero2(fx_ret_l[k], fx_ret_r[k], m);
            fx_process_lag(fxslot_at(k), fx_snd_buf[c1_fjob.prev_idx][k] + o,
                           fx_ret_l[k], fx_ret_r[k], m, (int)APP_BLOCK);
        } else {
            c1_fjob.ran[sb][k] = 0;
        }
    }
    return plat_ticks24() - q0;
}

static void c1_fx_job(uint32_t sb)
{
    c1_fjob.tf = c1_run_lag_fx(sb, c1_fjob.o, c1_fjob.m);
}

static int clk_due(int32_t tick, int32_t last16)  /* (a voice's clock at tick: does it start or let go of a note) */
{
    return tick < 0 ? last16 >= 0 : tick / 6 != last16;
}
/* the pads and the SFX: each voice's clock at its own samples (the ticks CPU0 worked out before the dispatch), the
 * voice rendered up to a 16th that triggers and on from it, as the bass is (at an even sample: both voices run at
 * half the rate), so a chord or an SFX note starts with the break and the bass, not a sub-block after */
static void c1_voices_job(uint32_t sb)
{
    uint32_t m = c1_vjob.m, j, q0, done;
    int k, psil = c1_vjob.psil, hsil = c1_vjob.hsil;
    int32_t prev_ctk;
    uint8_t prev_r;
    q0 = plat_ticks24();
    if (psil) {
        for (k = 0; k < STAB_SLOTS; k++)
            stab.v[k].on = 0, stab.v[k].gate = 0, stab.v[k].amp.v = 0.0f;
        brk_zero2(rb_pad_l, rb_pad_r, m);
    } else
        stab_follow_snap(c1_vjob.pad_pat, c1_vjob.pad_var, c1_vjob.bass_pat, c1_vjob.bass_var, c1_vjob.bass_on);
    for (j = 0, done = 0, prev_ctk = -2, prev_r = 2; j < m; j++) {
        int32_t tk = c1_vjob.tk[j];
        uint8_t pr = c1_vjob.pr[j];
        if (j == 0u || tk != prev_ctk || pr != prev_r) {
            uint32_t at = j & ~1u;
            if (!psil && at > done && clk_due(pr ? -1 : tk, stab.last16)) {
                stab_block_stereo(&stab, rb_pad_l + done, rb_pad_r + done, at - done);
                done = at;
            }
            stab_clock(&stab, pr || psil ? -1 : tk, c1_vjob.spt);
            prev_ctk = tk, prev_r = pr;
        }
    }
    if (!psil) {
        if (m > done)
            stab_block_stereo(&stab, rb_pad_l + done, rb_pad_r + done, m - done);
#ifdef PLAT_HOST
        {   /* (the notes sounding: the tests' padnotes, the most since asked) */
            extern int pad_notes_max;
            int nn = 0;
            for (k = 0; k < STAB_SLOTS; k++)
                nn += stab.v[k].on ? stab.v[k].n : 0;
            if (nn > pad_notes_max)
                pad_notes_max = nn;
        }
#endif
    }
    c1_vjob.tp = plat_ticks24() - q0;
    q0 = plat_ticks24();
    if (hsil) {
        sfx.gate = 0, sfx.on = 0, sfx.amp = 0.0f, sfx.last_ev = -1;
        brk_zero(rb_sfx, m);
        c1_vjob.sdly_ran = 0;
    } else
        sfx_follow_snap(c1_vjob.sfx_pat, c1_vjob.sfx_var, c1_vjob.sfx_pitch);
    for (j = 0, done = 0, prev_ctk = -2, prev_r = 2; j < m; j++) {
        int32_t tk = c1_vjob.tk[j];
        uint8_t sr = c1_vjob.sr[j];
        if (j == 0u || tk != prev_ctk || sr != prev_r) {
            uint32_t at = j & ~1u;
            if (!hsil && at > done && clk_due(sr ? -1 : tk, sfx.last16)) {
                jfx_block(&sfx, rb_sfx + done, at - done);
                done = at;
            }
            jfx_clock(&sfx, sr || hsil ? -1 : tk, c1_vjob.spt);
            prev_ctk = tk, prev_r = sr;
        }
    }
    if (!hsil) {
        if (m > done)
            jfx_block(&sfx, rb_sfx + done, m - done);
        brk_scale(rb_sfx, c1_vjob.hgain, m);
        if (c1_vjob.do_sdly && (sfx.on || fx_awake(fxslot_at(FX_SDLY)))) {
            brk_zero2(rb_tl, rb_tr, m);
            fx_process(fxslot_at(FX_SDLY), rb_sfx, rb_tl, rb_tr, m);
            c1_vjob.sdly_ran = 1;
        } else {
            c1_vjob.sdly_ran = 0;
        }
    }
    c1_vjob.ts = plat_ticks24() - q0;
    c1_vjob.tf = c1_vjob.do_fx0 ? c1_run_lag_fx(sb, c1_vjob.o, m) : 0u;
}

/* ---- the S950 voice & break renderers live in shared/brk_dsp.c (compiled at -O2 via app/dsp_o2.c) */
static s9_state_t s9_st;

#ifdef PLAT_HOST
/* the simulator only: with BREAKAGE_NOTELOG=FILE, at each new 16th of the bass or pads, the notes sounding (the bass
 * note while it is held, every note of every pad chord held) and the parts' patterns, for tools/key_check.py */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
int app_expect(const char *what, int *got);
static void host_note_log(void)
{
    static FILE *f;
    static int opened, l16 = -2, s16 = -2;
    static uint32_t blocks;
    int k, i, bl = 0, bv = 0, pp = 0, pv = 0, prest = 0, brest = 0;
    blocks++;
    if (!opened) {
        const char *p = getenv("BREAKAGE_NOTELOG");
        opened = 1;
        f = p ? fopen(p, "w") : 0;
    }
    if (!f || (bass.last16 == l16 && stab.last16 == s16))
        return;
    l16 = bass.last16;
    s16 = stab.last16;
    app_expect("bassline", &bl); app_expect("bassvar", &bv); app_expect("padpat", &pp); app_expect("padvar", &pv);
    app_expect("padrest", &prest); app_expect("bassrest", &brest);
    fprintf(f, "%u %d %d bass %d %d %d pads %d %d %d :", blocks, (int)bass.last16, (int)stab.last16, bl, bv, brest,
            pp, pv, prest);
    if (bass.playing && bass.ftarget > 1.0f)
        fprintf(f, " B%.2f", 69.0f + 12.0f * log2f(bass.ftarget / 440.0f));
    for (k = 0; k < STAB_SLOTS; k++)
        if (stab.v[k].gate)
            for (i = 0; i < stab.v[k].n; i++)
                fprintf(f, " P%.2f", stab.v[k].nt[i].note);
    fputc('\n', f);
    fflush(f);
}
#endif

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, o, sb, L = BARS_T[bars_i], L2 = BARS_T[l2_bars_i];
#ifdef PLAT_HOST
    host_note_log();
#endif
    float gain = (float)master_q12 / 4096.0f * 8300000.0f, bpm = mc_bpm();
    float us_tick = bpm > 1.0f ? 60000000.0f / 24.0f / bpm : 20833.3f;
    float nudge_t = (float)nudge_ms * 1000.0f / us_tick;   /* NUDGE, in ticks */
    float xf = (float)xf_ms * 0.001f * BK_RATE, fin = 0.0005f * BK_RATE;   /* fades, in break samples */
    float inv_L = 1.0f / (float)L, inv_xf = xf > 0.0f ? 1.0f / xf : 0.0f, inv_fin = 1.0f / fin;
    float xf2 = (float)l2_xf_ms * 0.001f * BK_RATE;
    float inv_L2 = 1.0f / (float)L2, inv_xf2 = xf2 > 0.0f ? 1.0f / xf2 : 0.0f;
    float slice_scale = us_tick * 1e-6f * BK_RATE;
    int s9 = bp_mode == 0;                        /* the break's voice: S950 */
    int b1_any = bp_any || b1_pitch != 0;
    float b1_tg = (float)clamp(b1_tight, 20, 100) * 0.01f;
    float b1_inv_tail = b1_tg < 0.995f ? 1.0f / (0.85f * b1_tg) : 0.0f;
    float tps = 1.0f / (us_tick * 1e-6f * FX_FS);  /* clock ticks an output sample */
    float spt = 44100.0f * 60.0f / 24.0f / (bpm > 1.0f ? bpm : 170.0f);   /* samples a clock tick (the bass's) */
    float bgain = (BAS->db < -30 ? 0.0f : fm_db2lin((float)BAS->db) * BASS_MIX) * MIX_IN;
    float kgain = (BRK->db < -30 ? 0.0f : fm_db2lin((float)BRK->db)) * 0.6f * MIX_IN;
    float k2gain = (BRK2->db < -30 ? 0.0f : fm_db2lin((float)BRK2->db)) * 0.6f * MIX_IN;
    float l2_nudge_t = (float)l2_nudge_ms * 1000.0f / us_tick;
    float l2_r = BP_R[clamp(l2_pitch, -12, 12) + 24];
    float l2_tg = (float)clamp(l2_tight, 20, 100) * 0.01f;
    float l2_inv_tail = l2_tg < 0.995f ? 1.0f / (0.85f * l2_tg) : 0.0f;
    float p1a = (float)(clamp(b1_pan, -100, 100) + 100) * (0.25f * 0.005f);
    float b1_pl = fm_sin_turns(0.25f - p1a) * 1.41421356f, b1_pr = fm_sin_turns(p1a) * 1.41421356f;
    float p2a = (float)(clamp(l2_pan, -100, 100) + 100) * (0.25f * 0.005f);
    float b2_pl = fm_sin_turns(0.25f - p2a) * 1.41421356f, b2_pr = fm_sin_turns(p2a) * 1.41421356f;
    float hgain = (part[P_HITS].db < -30 ? 0.0f : fm_db2lin((float)part[P_HITS].db)) * 0.6f;   /* 1.0x into FX_SDLY; MIX_IN after */
    float pgain = (part[P_PADS].db < -30 ? 0.0f : fm_db2lin((float)part[P_PADS].db)) * MIX_IN;
    float sg[NPART][NFX];
    int any[NFX], k, pp;
    uint32_t tk_brk = 0, tb = 0, tf = 0, tp = 0, ts = 0;
    float pk[NMT] = {0};
    static float mg[NPART] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};   /* the mutes' gains, eased (5 ms) */
    uint8_t cur_idx = fx_buf_idx, prev_idx = fx_buf_idx ^ 1u;
    int use_c2 = 0, fx_inflight = 0, fx_any_lag = 0;
    int32_t prev_tk = -2;
    float tc1ms_16;
    const uint8_t *ko1_prev = (const uint8_t *)(uintptr_t)1, *ko2_prev = (const uint8_t *)(uintptr_t)1;
    uint32_t pv_prev = 0;
    brk_slices_t sl1, sl2;
    brk_duck_cfg_t dc;
    if (stab_pend) {
        stab.p = stab_next;
        __asm__ volatile("" ::: "memory");
        stab_pend = 0;
    }
    if (stab.key != (int8_t)(53 + 12 * pad_oct))  /* (PADS' OCT: here, the second core idle, as the sound above) */
        stab.key = (int8_t)(53 + 12 * pad_oct);
    for (k = 0; k < NLFO; k++)
        if (lfo[k].q != lfo[k].q_cached) {
            lfo[k].q_cached = lfo[k].q;
            lfo[k].inv_q = 1.0f / fm_clampf(fx_q_db(lfo[k].q_cached), 0.5f, 40.0f);
        }
    {
        float r = 1.0f - bass.tc1ms;
        r *= r; r *= r; r *= r; r *= r;
        tc1ms_16 = 1.0f - r;
    }
#if FM1B_CPU2
    use_c2 = plat_cpu2_on() && n == APP_BLOCK;
#endif
    for (k = 0; k < NFX; k++) {                   /* the sends: 0..127, squared (100 is -4 dB, 127 unity), at 1.0x (pre-MIX_IN) */
        for (any[k] = 0, pp = 0; pp < NPART; pp++) {
            float a = (float)part[pp].send[k] * (1.0f / 127.0f);
            sg[pp][k] = a * a * (1.0f / MIX_IN);
            any[k] |= part[pp].send[k] != 0;
        }
        c1_fjob.lag_on[k] = (uint8_t)(use_c2 && fx_lags(fxslot_at(k)));
        c1_fjob.any_prev[k] = fx_any_prev[k];
        fx_any_lag |= c1_fjob.lag_on[k];
    }
    c1_fjob.prev_idx = prev_idx;
    {
        float fxbpm = mc_bpm_steady();
        fx_tempo(fxslot_at(FX_DLY), fxbpm > 1.0f ? fxbpm : 170.0f);
        fx_tempo(fxslot_at(FX_SDLY), fxbpm > 1.0f ? fxbpm : 170.0f);
    }
    {   /* precompute drum-keyed sidechain ducking config once per 256-sample block (zero transcendentals when idle) */
        int pby = master_get(MST, MS_PUMP_BY);
        dc.mode = (pby == PB_HITS || pby == PB_KICK) ? DUCK_HITS : pby == PB_SPLIT ? DUCK_SPLIT
                : pby == PB_T1 ? DUCK_ALL : DUCK_NONE;
        dc.max_db = 24.0f * (float)master_get(MST, MS_PUMP) * (1.0f / 127.0f);
        dc.snare = (pby == PB_HITS || pby == PB_SPLIT) ? (float)master_get(MST, MS_SNARE) * (1.0f / 127.0f) : 0.0f;
        dc.soft_db = 6.0f * (float)master_get(MST, MS_SOFT) * (1.0f / 127.0f);
        if ((dc.mode != DUCK_NONE && dc.max_db > 0.01f) || dc.soft_db > 0.01f) {
            float rel_ms = master_pump_ms(master_get(MST, MS_PUMP_REL));
            dc.a_rel = 1.0f - fm_expf(-1000.0f / ((rel_ms < 10.0f ? 10.0f : rel_ms) * FX_FS));
            dc.split_k = dc.mode == DUCK_SPLIT
                       ? 1.0f - fm_expf(-6.2831853f * master_split_hz(master_get(MST, MS_SPLIT)) * (1.0f / FX_FS))
                       : 0.0f;
        } else {
            dc.a_rel = 0.0f;
            dc.split_k = 0.0f;
        }
    }
    mc_block(plat_ticks24());
    for (sb = 0, o = 0; o < n; sb++, o += RB) {
        uint32_t m = n - o < RB ? n - o : RB, j, q, k0;
        /* a part muted and faded out: not rendered at all (its CPU back); on its clock again when unmuted */
        int bsil = BAS->mute && mg[P_BASS] < 1e-3f, psil = part[P_PADS].mute && mg[P_PADS] < 1e-3f;
        int hsil = part[P_HITS].mute && mg[P_HITS] < 1e-3f;
        int c2_voices = 0;
        int32_t *tk_buf = c1_vjob.tk;             /* (read by CPU1 too: written before the dispatch only) */
        uint8_t *pad_rest_buf = c1_vjob.pr, *sfx_rest_buf = c1_vjob.sr;
        float mg_pad_buf[RB], f_sb[RB];
        /* if lag-FX for this sub-block was running on CPU1 during previous sub-block's master_process, join now */
        if (fx_inflight) {
#if FM1B_CPU2
            if (plat_cpu2_wait() < 0)
                c1_fx_job(sb);                    /* cpu2_fallback: CPU1 retired mid-job, run locally */
#endif
            tf += c1_fjob.tf;
            fx_inflight = 0;
        }
        /* the sub-block's clock first, a tick a sample, and the pads' and the SFX's bar lines (every other one: their
         * lines are two bars) with their resting: CPU1 triggers them at their samples (the break's and the bass's bar
         * lines below, as they were) */
        for (j = 0; j < m; j++) {
            int32_t tk = mc_advance(&f_sb[j]);
            tk_buf[j] = tk;
            if (tk < 0)
                vc_bar = -1;
            else if (tk / 96 != vc_bar) {
                int adv = vc_bar >= 0;            /* (the first bar: the ones playing stay) */
                vc_bar = tk / 96;
                if (!(vc_bar & 1)) {
                    sel_commit(&part[P_PADS].var, 11, 1, adv);
                    sel_commit(&part[P_PADS].pat, 16, 0, adv);
                    sel_commit(&part[P_HITS].var, 11, 1, adv);
                    sel_commit(&part[P_HITS].pat, 16, 0, adv);
                }
            }
            pad_rest_buf[j] = part[P_PADS].pat.rest;
            sfx_rest_buf[j] = part[P_HITS].pat.rest;
        }
        {   /* sync edited SFX sound on CPU0 while CPU1 is idle (no cross-core race with jfx_block) */
            int32_t sl = part[P_HITS].pat.now;
            if (sl >= 0 && sl < SFX_N && (sfx_dirty || sl != sfx_snd_cur)) {
                sfx.p = sfx_snd[sl];
                sfx_snd_cur = (int8_t)sl;
                __asm__ volatile("" ::: "memory");
                sfx_dirty = 0;
            }
        }
        /* snapshot voice inputs and dispatch Pads + SFX (+ sub-block 0 lag-FX) to CPU1 in parallel with Break + LFO + Bass */
        c1_vjob.spt = spt;
        c1_vjob.o = o;
        c1_vjob.m = m;
        c1_vjob.psil = psil;
        c1_vjob.hsil = hsil;
        c1_vjob.do_fx0 = (sb == 0u && fx_any_lag);
        c1_vjob.do_sdly = (sfx_clr < 0);
        c1_vjob.hgain = hgain;
        c1_vjob.pad_pat = part[P_PADS].pat.now;
        c1_vjob.pad_var = part[P_PADS].var.now;
        c1_vjob.bass_pat = BAS->pat.now;
        c1_vjob.bass_var = BAS->var.now;
        c1_vjob.bass_on = (uint8_t)(!BAS->mute && BAS->db >= -30 && !BAS->pat.rest && BAS->pat.now >= 0);   /* (level OFF: no bass to fit) */
        c1_vjob.sfx_pat = part[P_HITS].pat.now;
        c1_vjob.sfx_var = part[P_HITS].var.now;
        c1_vjob.sfx_pitch = sfx_pitch;
#if FM1B_CPU2
        if (use_c2)
            c2_voices = plat_cpu2_run(c1_voices_job, sb);
#endif
        if (!c2_voices)
            c1_voices_job(sb);
        /* Break + global LFO (k-rate 16) + Bass (bass_block 16) on CPU0 in parallel with CPU1 */
        for (k0 = 0; k0 < m; k0 += 16u) {
            uint32_t km = m - k0 < 16u ? m - k0 : 16u, jj;
            float f_buf[16], bon_buf[16], mg_bass_buf[16], b1_g_buf[16], b2_g_buf[16];
            int mg_steady = (mg[P_BREAK] == (part[P_BREAK].mute ? 0.0f : 1.0f)
                          && mg[P_BASS]  == (part[P_BASS].mute  ? 0.0f : 1.0f)
                          && mg[P_PADS]  == (part[P_PADS].mute  ? 0.0f : 1.0f)
                          && mg[P_BRK2]  == (part[P_BRK2].mute  ? 0.0f : 1.0f));
            q = plat_ticks24();
            for (jj = 0; jj < km; jj++) {
                int32_t tk;
                j = k0 + jj;
                i = o + j;
                tk = tk_buf[j];                   /* (the clock: the pre-pass's, above) */
                f_buf[jj] = f_sb[j];
                if (tk >= 0) {
                    if (tk != prev_tk) {
                        int32_t bar = tk / 96, beat = tk / 24;
                        prev_tk = tk;
                        if (bar != last_bar) {            /* a bar line: each part to its next key set */
                            int adv = last_bar >= 0;      /* (the first bar: the ones playing stay) */
                            last_bar = bar;
                            BRK->pat.rest = (uint8_t)!BRK->pat.set;
                            if (BRK->pat.next >= 0 && pend_ready && stage_owner == 0 && (adv || !(BRK->pat.set >> BRK->pat.now & 1u))) {
                                play_b = (uint8_t)stage_buf_idx();   /* (Break 1 decoded ahead: brk_ahead) */
                                BRK->pat.now = BRK->pat.next;
                                BRK->pat.next = -1;
                                pend_ready = 0;
                                stage_owner = -1;
                                stage_turn = 1;
                            }
                            BRK2->pat.rest = (uint8_t)!BRK2->pat.set;
                            if (BRK2->pat.next >= 0 && pend2_ready && stage_owner == 1 && (adv || BRK2->pat.now < 0 || !(BRK2->pat.set >> BRK2->pat.now & 1u))) {
                                play_b2 = (uint8_t)stage_buf_idx();  /* (Layer Break 2 decoded ahead: brk_ahead) */
                                BRK2->pat.now = BRK2->pat.next;
                                BRK2->pat.next = -1;
                                pend2_ready = 0;
                                stage_owner = -1;
                                stage_turn = 0;
                            }
                            if (!(bar & 1)) {             /* the bass: its lines are two bars, so every other bar line
                                                           * (the pads' and the SFX's: the pre-pass) */
                                sel_commit(&BAS->var, 11, 1, adv);
                                sel_commit(&BAS->pat, 16, 0, adv);
                            }
                            sel_commit(&BRK->var, 11, 1, adv);
                            sel_commit(&BRK2->var, 11, 1, adv);
                        }
                        if (beat != last_beat) {          /* a beat: the pump (if it is up) */
                            last_beat = beat;
                            master_key(MST, PB_METRO, 127, 1);
                        }
                    }
                    if (i == 0u)
                        shown_tick = tk;
                } else {
                    prev_tk = -1;
                    last_bar = -1;
                    last_beat = -1;
                    if (i == 0u)
                        shown_tick = -1, shown_phase = -1.0f, shown_phase2 = -1.0f;
                }
                {
                    float at = tk >= 0 ? 1.0f : 0.0f;
                    if (amp != at) { amp += (at - amp) * 0.005f; if (fm_fabsf(at - amp) < 1e-4f) amp = at; }
                    float kt = BRK->pat.rest ? 0.0f : 1.0f;
                    if (kon != kt) { kon += (kt - kon) * 0.005f; if (fm_fabsf(kt - kon) < 1e-4f) kon = kt; }
                    float k2t = BRK2->pat.rest ? 0.0f : 1.0f;
                    if (k2on != k2t) { k2on += (k2t - k2on) * 0.005f; if (fm_fabsf(k2t - k2on) < 1e-4f) k2on = k2t; }
                    float bt = BAS->pat.rest ? 0.0f : 1.0f;
                    if (bon != bt) { bon += (bt - bon) * 0.005f; if (fm_fabsf(bt - bon) < 1e-4f) bon = bt; }
                }
                if (!mg_steady) {
                    for (k = 0; k < NPART; k++)
                        if (k != P_HITS) {
                            float mt = part[k].mute ? 0.0f : 1.0f;
                            if (mg[k] != mt) {
                                mg[k] += (mt - mg[k]) * 0.005f;
                                if (fm_fabsf(mt - mg[k]) < 1e-4f) mg[k] = mt;
                            }
                        }
                }
                bon_buf[jj] = bon;
                mg_bass_buf[jj] = mg[P_BASS];
                mg_pad_buf[j] = mg[P_PADS];
                b1_g_buf[jj] = amp * kgain * kon * mg[P_BREAK];
                b2_g_buf[jj] = amp * k2gain * k2on * mg[P_BRK2];
            }
            {   /* Break 1 & Break 2 chunk renderers compiled at -O2 in shared/brk_dsp.c */
                int32_t b = BRK->pat.now, b2 = BRK2->pat.now;
                const uint8_t *ko1 = k_order(b, BRK->var.now), *ko2 = k_order(b2, BRK2->var.now);
                uint32_t pv = ped_ver;
                float ph1 = shown_phase, ph2 = shown_phase2;
                brk_b1_cfg_t c1;
                brk_b2_cfg_t c2;
                if (ko1 != ko1_prev || pv != pv_prev) {
                    brk_prep_slices(&sl1, ko1), brk_prep_steps(&sl1, k_gl(b, BRK->var.now));
                    ko1_prev = ko1;
                }
                if (ko2 != ko2_prev || pv != pv_prev) {
                    brk_prep_slices(&sl2, ko2), brk_prep_steps(&sl2, k_gl(b2, BRK2->var.now));
                    ko2_prev = ko2;
                }
                pv_prev = pv;
                c1.bb = &BBUF[play_b];
                c1.ulaw = ulaw;
                c1.bp_r = BP_R;
                c1.sl = &sl1;
                c1.bp_st0 = (const int8_t *)bp_st[0];
                c1.bp_st1 = (const int8_t *)bp_st[1];
                c1.bp_bar0 = bp_bar[0];
                c1.bp_bar1 = bp_bar[1];
                c1.b1_pitch = b1_pitch;
                c1.N = b >= 0 ? brk_len((uint32_t)b) : 1u;
                c1.L = L;
                c1.inv_L = inv_L;
                c1.tps = tps;
                c1.slice_scale = slice_scale;
                c1.nudge_t = nudge_t;
                c1.xf = xf; c1.inv_xf = inv_xf;
                c1.fin = fin; c1.inv_fin = inv_fin;
                c1.tg = b1_tg; c1.inv_tail = b1_inv_tail;
                c1.fit_slice = (uint8_t)fit_slice;
                c1.b1_any = (uint8_t)b1_any;
                c1.bp_tail = (uint8_t)bp_tail;
                c1.s9_on = (uint8_t)s9;
                c1.active = (uint8_t)(b >= 0 && amp > 0.0001f);
                brk_render_b1(&c1, &s9_st, tk_buf + k0, f_buf, b1_g_buf, rb_brk + k0, km, (o == 0u && k0 == 0u) ? &ph1 : 0);

                c2.bb = &BBUF[play_b2];
                c2.ulaw = ulaw;
                c2.sl = &sl2;
                c2.N = b2 >= 0 ? brk_len((uint32_t)b2) : 1u;
                c2.L = L2;
                c2.inv_L = inv_L2;
                c2.slice_scale = slice_scale;
                c2.nudge_t = l2_nudge_t;
                c2.ratio = l2_r;
                c2.xf = xf2; c2.inv_xf = inv_xf2;
                c2.fin = fin; c2.inv_fin = inv_fin;
                c2.tg = l2_tg; c2.inv_tail = l2_inv_tail;
                c2.pitch = l2_pitch;
                c2.fit_slice = (uint8_t)l2_fit_slice;
                c2.active = (uint8_t)(b2 >= 0 && amp > 0.0001f && k2on > 0.0001f && k2gain > 0.0f && mg[P_BRK2] > 0.0001f);
                brk_render_b2(&c2, tk_buf + k0, f_buf, b2_g_buf, rb_brk2 + k0, km, (o == 0u && k0 == 0u) ? &ph2 : 0);
                if (o == 0u && k0 == 0u)
                    shown_phase = ph1, shown_phase2 = ph2;
            }
            /* Break 1: 2-pole Butterworth high-pass filter (off when b1_hpf <= 62 Hz) */
            if (b1_hpf > 62.0f && (kon > 0.0001f || fm_fabsf(k1flt.s1) > 1e-6f || fm_fabsf(k1flt.s2) > 1e-6f)) {
                fx_svf_set_r(&k1flt, b1_hpf, 1.41421356f);
                brk_svf_hp(&k1flt, rb_brk + k0, km);
            }
            /* Break 2: 2-pole Butterworth high-pass filter (off when l2_hpf <= 62 Hz) */
            if (l2_hpf > 62.0f && (k2on > 0.0001f || fm_fabsf(k2flt.s1) > 1e-6f || fm_fabsf(k2flt.s2) > 1e-6f)) {
                fx_svf_set_r(&k2flt, l2_hpf, 1.41421356f);
                brk_svf_hp(&k2flt, rb_brk2 + k0, km);
            }
            /* LFO 1 and 2 at 16-sample k-rate: each its stage (per 16th) and value; their octaves summed where they go
             * (BASS, BRK 1, BRK 2, DRUMS: both breaks, PADS). A break's low-pass: CUT and REZ of the lower-numbered LFO
             * routed there, at CUT when the DEPTHs are 0 */
            {
                const glfo_t *f1 = 0, *f2 = 0;
                float ob = 0.0f, op = 0.0f, o1 = 0.0f, o2 = 0.0f;
                int32_t ltk = tk_buf[k0];
                int li, mv1 = 0, mv2 = 0;
                if (ltk >= 0)
                    lfo_pos = ((float)ltk + f_buf[0]) * (1.0f / 6.0f);
                for (li = 0; li < NLFO; li++) {
                    glfo_t *lf = &lfo[li];
                    uint8_t to = lf->to;
                    float w = 0.0f, oct;
                    if (to >= LTO_NONE) {         /* ROUTE = NONE: LFO & drum low-pass completely off */
                        lf->last16 = -1;
                        lf->g[0] = lf->g[1] = lf->g[2] = 0.0f;
                        if (o == 0u && k0 == 0u)
                            lf->shown_w = 0.0f;
                        continue;
                    }
                    oct = lf->oct;
                    if (oct > 0.0f) {
                        int kk;
                        float tc = km == 16u ? tc1ms_16 : bass.tc1ms * (float)km;
                        if (ltk >= 0) {
                            int32_t s16 = ltk / 6;
                            if (s16 != lf->last16) {
                                lf->last16 = s16;
                                lf->k = (uint8_t)stage_at(&lf->c, s16);
                            }
                        } else
                            lf->last16 = -1;
                        for (kk = 0; kk < 3; kk++) {
                            lf->g[kk] += ((kk == lf->k ? 1.0f : 0.0f) - lf->g[kk]) * tc;
                            if (lf->g[kk] > 1e-4f)
                                w += lf->g[kk] * lfo_at(lf, kk, lfo_pos);
                        }
                    }
                    if (o == 0u && k0 == 0u)
                        lf->shown_w = w;
                    oct *= w;
                    if (to == LTO_BASS) ob += oct;
                    else if (to == LTO_PADS) op += oct;
                    else {
                        if (to != LTO_BRK2) { o1 += oct; mv1 |= lf->oct > 0.0f; if (!f1) f1 = lf; }   /* BRK 1, DRUMS */
                        if (to != LTO_BREAK) { o2 += oct; mv2 |= lf->oct > 0.0f; if (!f2) f2 = lf; }  /* BRK 2, DRUMS */
                    }
                }
                if (f1) {
                    fx_svf_set_r(&kflt, f1->base * fm_exp2f(o1), f1->inv_q);
                    brk_svf_lp(&kflt, rb_brk + k0, km);
                } else {
                    kflt.s1 = kflt.s2 = 0.0f;
                }
                if (f2) {
                    if (f2 == f1 && o2 == o1) {
                        kflt2.g = kflt.g; kflt2.r = kflt.r; kflt2.h = kflt.h;
                    } else
                        fx_svf_set_r(&kflt2, f2->base * fm_exp2f(o2), f2->inv_q);
                    brk_svf_lp(&kflt2, rb_brk2 + k0, km);
                } else {
                    kflt2.s1 = kflt2.s2 = 0.0f;
                }
                bass.xmul = ob != 0.0f ? fm_exp2f(ob) : 1.0f;
                stab.xoct = op;                   /* (the pads' cutoff, octaves: core 1 reads it) */
                if (o == 0u && k0 == 0u) {
                    lfo_shown_pos = ltk >= 0 ? lfo_pos : -1.0f;
                    lfo_shown_hz[0] = f1 && mv1 ? f1->base * fm_exp2f(o1) : 0.0f;
                    lfo_shown_hz[1] = f2 && mv2 ? f2->base * fm_exp2f(o2) : 0.0f;
                }
            }
            brk_peak2(rb_brk + k0, rb_brk2 + k0, km, &pk[MT_BRK], &pk[MT_BRK2]);
            tk_brk += plat_ticks24() - q;
            /* Bass: sub-block renderer with exact sample-accurate clock triggers (measured once per 16 samples) */
            q = plat_ticks24();
            bass_follow();
            if (bsil) {
                bass_clock(&bass, -1, 0.0f, spt);
                brk_zero2(rb_bass_l + k0, rb_bass_r + k0, km);
            } else {
                uint32_t done = 0;
                for (jj = 0; jj < km; jj++) {
                    int32_t btk = tk_buf[k0 + jj];
                    if (btk < 0) {
                        if (bass.last16 >= 0) {
                            if (jj > done) { bass_block_stereo(&bass, rb_bass_l + k0 + done, rb_bass_r + k0 + done, jj - done); done = jj; }
                            bass_clock(&bass, -1, 0.0f, spt);
                        }
                    } else if (jj == 0u || btk != tk_buf[k0 + jj - 1u]) {
                        int32_t s16 = btk / 6;
                        if (s16 != bass.last16) {
                            if (jj > done) { bass_block_stereo(&bass, rb_bass_l + k0 + done, rb_bass_r + k0 + done, jj - done); done = jj; }
                            bass_clock(&bass, btk, f_buf[jj], spt);
                        }
                    }
                }
                if (km > done)
                    bass_block_stereo(&bass, rb_bass_l + k0 + done, rb_bass_r + k0 + done, km - done);
                pk[MT_BASS] = brk_scale_bass(rb_bass_l + k0, rb_bass_r + k0, bon_buf, mg_bass_buf, bgain, km, pk[MT_BASS]);
            }
            tb += plat_ticks24() - q;
        }
        /* join CPU1's Pads + SFX (+ sub-block 0 lag-FX) before touching stab, sfx, rb_pad, rb_sfx */
        if (c2_voices) {
#if FM1B_CPU2
            if (plat_cpu2_wait() < 0)
                c1_voices_job(sb);                /* cpu2_fallback: CPU1 retired mid-job, run locally */
#endif
        }
        tp += c1_vjob.tp;
        ts += c1_vjob.ts;
        tf += c1_vjob.tf;
        {
            for (j = 0; j < m; j++) {             /* (the pads' and the SFX's clocks: c1_voices_job, at their samples) */
                uint8_t pr = pad_rest_buf[j];
                float p_l, p_r, pg;
                pon += ((pr ? 0.0f : 1.0f) - pon) * 0.005f;       /* (no key set: the pads rest, */
                if (pr && pon < 1e-4f)                            /*  their chords emptied) */
                    for (k = 0; k < STAB_SLOTS; k++)
                        stab.v[k].on = 0, stab.v[k].gate = 0, stab.v[k].amp.v = 0.0f;
                pg = pon * mg_pad_buf[j] * pgain;
                p_l = rb_pad_l[j] * pg;
                p_r = rb_pad_r[j] * pg;
                rb_pad_l[j] = p_l;
                rb_pad_r[j] = p_r;
                pk[MT_PADS] = fm_maxf(pk[MT_PADS], fm_maxf(fm_fabsf(p_l), fm_fabsf(p_r)));
            }
            for (k = 0; k < NFX; k++) {
                float *dst = fx_snd_buf[cur_idx][k] + o;
                if (any[k]) {
                    const float sb_k = sg[P_BREAK][k], sb2_k = sg[P_BRK2][k], sba_k = 0.5f * sg[P_BASS][k];
                    /* P_HITS FX_REV taps post-SFX-delay stereo below (single unified wire, no pre-delay duplicate) */
                    const float sh_k = (k == FX_REV) ? 0.0f : sg[P_HITS][k] * MIX_IN * mg[P_HITS];
                    const float sp_k = 0.5f * sg[P_PADS][k];
                    brk_accum_send(dst, rb_brk, rb_brk2, rb_bass_l, rb_bass_r, rb_sfx, rb_pad_l, rb_pad_r,
                                   sb_k, sb2_k, sba_k, sh_k, sp_k, m);
                } else if (fx_any_prev[k] || (k != FX_MOD && fx_awake(fxslot_at(k)))) {
                    brk_zero(dst, m);
                }
            }
            /* unified drum-keyed sidechain ducking + transient softener + stereo melodic bus sum (-O2) */
            brk_drum_duck(&drum_sc, &dc, rb_brk, 1.0f / MIX_IN, rb_bass_l, rb_bass_r, rb_pad_l, rb_pad_r, rb_l, rb_r, m);
        }
        q = plat_ticks24();                       /* the SFX channel: the dry and its delay's return, compressed; with the
                                                   * break. Its reverb taps post-delay via part[P_HITS].send[FX_REV] */
        if (sfx_clr >= 0) {                       /* (the delay being emptied: the channel silent meanwhile) */
            bs_zero16(sdly_l + sfx_clr, 175);
            bs_zero16(sdly_r + sfx_clr, 175);
            if ((sfx_clr += 175) >= FX_DLY_LEN) {
                fx_reset_states(fxslot_at(FX_SDLY));
                sfx_clr = -1;
            }
            brk_pan_breaks(rb_pl, rb_pr, rb_brk, rb_brk2, b1_pl, b1_pr, b2_pl, b2_pr, m);
        } else if (c1_vjob.sdly_ran || sfx.on || fx_awake(fxslot_at(FX_SDLY))) {
            float dm = part[P_HITS].var.now == JV_THROW ? 1.0f : (float)sfx_dmix * (1.0f / 127.0f);
            float vm = (float)part[P_HITS].send[FX_REV] * (1.0f / 127.0f);
            vm *= vm * 0.5f;                      /* (squared, as the sends; half: two sides into one, at 1.0x headroom) */
            if (!c1_vjob.sdly_ran) {
                brk_zero2(rb_tl, rb_tr, m);
                fx_process(fxslot_at(FX_SDLY), rb_sfx, rb_tl, rb_tr, m);
            }
            for (j = 0; j < m; j++) {
                float g;
                mg[P_HITS] += ((part[P_HITS].mute ? 0.0f : 1.0f) - mg[P_HITS]) * 0.005f;
                g = mg[P_HITS];                   /* (muted: the channel's output, its delay's ringing too) */
                if (sfx_cut) {                    /* (unset: faded out, then the voice and the delay emptied) */
                    sfx_cg -= 1.0f / 256.0f;
                    if (sfx_cg <= 0.0f) {
                        sfx_cg = 1.0f, sfx_cut = 0, sfx_clr = 0;
                        sfx.gate = 0, sfx.on = 0, sfx.amp = 0.0f, sfx.last_ev = -1;
                        brk_zero2(rb_pl + j, rb_pr + j, m - j);
                        break;
                    }
                    g *= sfx_cg;
                }
                rb_pl[j] = (rb_sfx[j] + rb_tl[j] * dm) * g;   /* true 1.0x into jfx_comp (MIX_IN applied after) */
                rb_pr[j] = (rb_sfx[j] + rb_tr[j] * dm) * g;
                if (vm > 0.0f)
                    fx_snd_buf[cur_idx][FX_REV][o + j] += (rb_pl[j] + rb_pr[j]) * vm;
            }
            jfx_comp(&sfx_comp, rb_pl, rb_pr, m);
            pk[MT_HITS] = brk_mix_hits_breaks(rb_pl, rb_pr, rb_brk, rb_brk2, MIX_IN, b1_pl, b1_pr, b2_pl, b2_pr, m, pk[MT_HITS]);
        } else {
            mg[P_HITS] = part[P_HITS].mute ? 0.0f : 1.0f;
            sfx_cut = 0, sfx_cg = 1.0f;           /* (unset while silent: nothing to cut; not left for the next) */
            brk_pan_breaks(rb_pl, rb_pr, rb_brk, rb_brk2, b1_pl, b1_pr, b2_pl, b2_pr, m);
        }
        ts += plat_ticks24() - q;
        q = plat_ticks24();                       /* the sends' returns join the unducked bus (out of PUMP); the master; out */
        for (k = 0; k < NFX; k++) {
            if (c1_fjob.lag_on[k]) {
                if (c1_fjob.ran[sb][k])
                    pk[MT_DLY + k] = brk_add_ret(rb_pl, rb_pr, fx_ret_l[k], fx_ret_r[k], MIX_IN, m, pk[MT_DLY + k]);
            } else if (any[k] || (k != FX_MOD && fx_awake(fxslot_at(k)))) {   /* (in-time FX: Lofi/Phaser, or single-core) */
                brk_zero2(rb_tl, rb_tr, m);
                fx_process(fxslot_at(k), fx_snd_buf[cur_idx][k] + o, rb_tl, rb_tr, m);
                pk[MT_DLY + k] = brk_add_ret(rb_pl, rb_pr, rb_tl, rb_tr, MIX_IN, m, pk[MT_DLY + k]);
            }
        }
        /* overlap next sub-block's lag-FX on CPU1 with this sub-block's master_process + output conversion on CPU0 */
        if (fx_any_lag && o + RB < n) {
            c1_fjob.o = o + RB;
            c1_fjob.m = n - (o + RB) < RB ? n - (o + RB) : RB;
#if FM1B_CPU2
            fx_inflight = plat_cpu2_run(c1_fx_job, sb + 1u);
            if (!fx_inflight) {
                c1_fx_job(sb + 1u);
                tf += c1_fjob.tf;
            }
#endif
        }
        master_process(MST, rb_pl, rb_pr, rb_l, rb_r, rb_l, rb_r, m);
        tf += plat_ticks24() - q;
        brk_out_dac(lr + 2u * o, rb_l, rb_r, m, &gain_now, gain, &pk[MT_L], &pk[MT_R]);
    }
    for (k = 0; k < NFX; k++)
        fx_any_prev[k] = (uint8_t)any[k];
    if (n == APP_BLOCK)
        fx_buf_idx ^= 1u;
    for (k = 0; k < NMT; k++)                     /* (the parts and returns as the master hears them: 8 dB down) */
        mt_pk[k] = (k != MT_L && k != MT_R) ? pk[k] * MST_HEADROOM : pk[k];
    hist_dry[hist_w] = db48(fm_maxf(fm_maxf(fm_maxf(mt_pk[MT_BRK], mt_pk[MT_BRK2]), mt_pk[MT_BASS]), fm_maxf(mt_pk[MT_HITS], mt_pk[MT_PADS])));
    hist_wet[hist_w] = db48(fm_maxf(mt_pk[MT_DLY], fm_maxf(mt_pk[MT_REV], mt_pk[MT_MOD])));
    hist_w = (uint8_t)(hist_w + 1u >= 240u ? 0u : hist_w + 1u);
    {   /* the shares of the block's time (256 samples: 5805 us) */
        uint32_t pb = tk_brk * 100u / (24u * 5805u), pc = tb * 100u / (24u * 5805u), pf = tf * 100u / (24u * 5805u);
        brk_pct = pb;
        if (pb > brk_pct_max)
            brk_pct_max = pb;
        bass_pct = pc;
        if (pc > bass_pct_max)
            bass_pct_max = pc;
        fx_pct = pf;
        pads_pct = tp * 100u / (24u * 5805u);
#ifdef PLAT_HOST
        { extern uint32_t pad_tp_max, pad_tp_sum, pad_blocks; if (tp > pad_tp_max) pad_tp_max = tp; pad_tp_sum += tp; pad_blocks++; }
#endif
        sfx_pct = ts * 100u / (24u * 5805u);
        if (sfx_pct > sfx_pct_max)
            sfx_pct_max = sfx_pct;
        if (pads_pct > pads_pct_max)
            pads_pct_max = pads_pct;
        if (pf > fx_pct_max)
            fx_pct_max = pf;
    }
}

void app_panic(void) { amp = 0.0f; }
void app_init(void)
{
    uint32_t i;
    ulaw_init();
    patb_load();                                  /* the patterns: the bank in flash, or the built-in ones */
    ped_load();                                   /* and the box's step edits over them */
    for (i = 0; i < BASS_SOUNDS; i++)
        snd[i] = BASS_SOUND[i];
    for (i = 0; i < BASS_LINES; i++)
        bass_snd_ov[i] = -1;
    bass_init(&bass);
    fx_start();
    stab_init(&stab);
    stab.p = STAB_SOUND[0];
    stab_pre = 0;
    for (i = 0; i < SFX_N; i++)
        sfx_snd[i] = SFX_SOUND[i];
    jfx_init(&sfx);
    sfx.p = sfx_snd[0];
    lfo_start();
    BP_R[24] = 1.0f;
    for (i = 1; i <= 24u; i++)
        BP_R[24 + i] = BP_R[23 + i] * 1.05946309f, BP_R[24 - i] = BP_R[25 - i] * 0.94387431f;
    brkb_scan();
    choose(0);
#if FM1B_CPU2
    plat_cpu2_set(1);
#endif
}

/* ---- the Mac's commands (shared/wire.c) */
static void knob_set(uint32_t k, int32_t v)
{
    if (k == 0u) xf_ms = clamp(v, 0, 20);
    else if (k == 1u) fit_slice = (uint8_t)(v != 0);
    else if (k == 2u) bars_i = (uint8_t)clamp(v, 0, 2);
    else if (k == 3u) nudge_ms = clamp(v, -20, 20);
}
static volatile int8_t remote_break = -1, remote_hit = -1, remote_brk2 = -1;
static uint32_t keys_seen;                        /* (the keys held, as the panel saw them last: the state's) */         /* (decoded in the main loop, not in the USB's context) */
static volatile int32_t int_bpm = 168;            /* the internal clock's tempo (SYNC off) */
static void tempo_set(int32_t b)
{
    int_bpm = clamp(b, 40, 250);
    if (mc_is_internal())
        mc_internal(1, (float)int_bpm);
}
static volatile uint8_t remote_fx[3];             /* 0x55's: what | 0x80 (waiting), a, v */

/* ---- the settings kept: every setting there is (the parts' keys, levels, sends and mutes; the sounds as edited; the
 * effects, the master, the LFO; the break's knobs; the tempo) as records, each [block, instance, field, length, bytes]:
 * a field this firmware does not know, or of another length, is passed over, so a later firmware still reads an
 * earlier one's (the fields' numbers: append only). The bass's and the SFX's sounds: only the fields changed from
 * their factory sounds. Kept in the flash (OBJ_STATE: saved a moment after the transport stops, when anything changed;
 * read at power-on, unless HOME is held); and to the Mac and back (tools/breakage_preset.py): 0x5A the unit's now, as 0x12
 * lines (each its offset and up to 40 bytes as nibbles), then 0x11; 0x5B a piece of one into the staging copy; 0x5C
 * that copy put in, all at once (if whole: its sum) */
#define PRE_MAGIC 0x31475242u                     /* "BRG1" */
static float fclamp(float v, float lo, float hi);
#define PRE_MAX PLAT_STORE_MAX
enum { PB_GLOBAL, PB_PART, PB_FX, PB_MASTER, PB_BASS, PB_LFO, PB_PAD, PB_SFX, PB_LFO2 };   /* (PB_LFO2: LFO 2's stages, #17;
                                                   * a block of its own, so an earlier firmware passes it over) */
enum { PG_BPM, PG_XF, PG_NUDGE, PG_FIT, PG_BARS, PG_SFXPITCH, PG_SFXDLY, PG_SFXVERB, PG_CTHR, PG_CRATIO, PG_CATT, PG_CREL,
       PG_DLYW, PG_LFOPRE, PG_LFOTO, PG_LFOOCT, PG_LFOBASE, PG_LFOQ, PG_PADPRE,
       PG_BASSOCT, PG_PADOCT, PG_SLOTQ, PG_BPTAIL, PG_BPMODE,
       PG_L2HPF, PG_L2TIGHT, PG_L2PITCH, PG_L2FIT, PG_L2NUDGE,
       PG_B1HPF, PG_B1TIGHT, PG_B1PITCH, PG_B1PAN, PG_L2PAN, PG_L2BARS, PG_L2XF, PG_DLYLO, PG_SDLYLO,
       PG_LFO2PRE, PG_LFO2TO, PG_LFO2OCT, PG_LFO2BASE, PG_LFO2Q };   /* (PB_GLOBAL's fields; LFO 2's appended, #17) */
enum { PP_PSET, PP_VSET, PP_PNOW, PP_VNOW, PP_DB, PP_SEND, PP_MUTE, PP_PITCH, PP_SOUND };    /* (PB_PART's) */
typedef struct { uint16_t off; uint8_t n; } fld_t;
#define FD(T, f) {(uint16_t)offsetof(T, f), (uint8_t)sizeof(((T *)0)->f)}
static const fld_t F_BASS[] = {FD(bass_sound_t, osc), FD(bass_sound_t, count), FD(bass_sound_t, spread), FD(bass_sound_t, harm),
    FD(bass_sound_t, index), FD(bass_sound_t, ienv), FD(bass_sound_t, idec), FD(bass_sound_t, pamt), FD(bass_sound_t, pdec),
    FD(bass_sound_t, glide), FD(bass_sound_t, sub), FD(bass_sound_t, hp), FD(bass_sound_t, ftype), FD(bass_sound_t, cut),
    FD(bass_sound_t, q), FD(bass_sound_t, eamt), FD(bass_sound_t, eatt), FD(bass_sound_t, edec), FD(bass_sound_t, esus),
    FD(bass_sound_t, lfo), FD(bass_sound_t, ldepth), FD(bass_sound_t, l), FD(bass_sound_t, h), FD(bass_sound_t, s),
    FD(bass_sound_t, drive), FD(bass_sound_t, att), FD(bass_sound_t, rel), FD(bass_sound_t, gap), FD(bass_sound_t, level)};
static const fld_t F_LFOC[] = {[19] = FD(lfo_cyc_t, lfo), [21] = FD(lfo_cyc_t, l), [22] = FD(lfo_cyc_t, h),
    [23] = FD(lfo_cyc_t, s)};                    /* (PB_LFO, PB_LFO2: F_BASS's lfo, l, h, s, the rest none) */
static const fld_t F_PAD[] = {FD(stab_sound_t, waves), FD(stab_sound_t, sync), FD(stab_sound_t, sub), FD(stab_sound_t, drift),
    FD(stab_sound_t, cut), FD(stab_sound_t, q), FD(stab_sound_t, env), FD(stab_sound_t, fdec), FD(stab_sound_t, att),
    FD(stab_sound_t, dec), FD(stab_sound_t, sus), FD(stab_sound_t, rel), FD(stab_sound_t, notch), FD(stab_sound_t, ndepth),
    FD(stab_sound_t, nrate), FD(stab_sound_t, veldev), FD(stab_sound_t, drive), FD(stab_sound_t, level),
    FD(stab_sound_t, ldepth), FD(stab_sound_t, lwave), FD(stab_sound_t, lrate), FD(stab_sound_t, lsync)};
static const fld_t F_SFX[] = {FD(jfx_sound_t, shape), FD(jfx_sound_t, tune), FD(jfx_sound_t, noise), FD(jfx_sound_t, crackle),
    FD(jfx_sound_t, wave), FD(jfx_sound_t, rate), FD(jfx_sound_t, depth), FD(jfx_sound_t, sweep), FD(jfx_sound_t, cut),
    FD(jfx_sound_t, q), FD(jfx_sound_t, drive), FD(jfx_sound_t, tilt), FD(jfx_sound_t, att), FD(jfx_sound_t, rel),
    FD(jfx_sound_t, fenv), FD(jfx_sound_t, fdec)};
#define NF(t) ((int)(sizeof t / sizeof t[0]))
static uint8_t pre_io[PRE_MAX] PLAT_POOL;         /* (the one going out, or coming in) */
static uint32_t pre_kept_n, pre_kept_sum, pre_kept_crc;   /* (64-bit fingerprint of flash state: replaces 3840-B pre_kept) */
static uint32_t pre_body_crc(const uint8_t *b, uint32_t n)
{
    return n > 12u ? ~brkb_crc_step(0xFFFFFFFFu, b + 12, n - 12u) : 0u;
}
static uint32_t pre_sum(const uint8_t *b, uint32_t n)   /* (from byte 12: after the magic, the length, the sum) */
{
    uint32_t i, h = 2166136261u;
    for (i = 12; i < n; i++)
        h = (h ^ b[i]) * 16777619u;
    return h;
}
static void wr32(uint8_t *b, uint32_t v) { b[0] = (uint8_t)v, b[1] = (uint8_t)(v >> 8), b[2] = (uint8_t)(v >> 16), b[3] = (uint8_t)(v >> 24); }
static uint32_t rd32(const uint8_t *b) { return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static uint32_t pre_n;                            /* (pre_take's: where it writes) */
static uint8_t pre_ovf;                           /* (pre_take's: set if any record exceeded PRE_MAX) */
static void rec(uint8_t *b, int blk, int inst, int f, const void *v, uint32_t n)
{
    if (pre_n + 4u + n > PRE_MAX) {
        pre_ovf = 1;
        return;
    }
    b[pre_n++] = (uint8_t)blk, b[pre_n++] = (uint8_t)inst, b[pre_n++] = (uint8_t)f, b[pre_n++] = (uint8_t)n;
    memcpy(b + pre_n, v, n);
    pre_n += n;
}
static void rec_struct(uint8_t *b, int blk, int inst, const void *p, const void *dflt, const fld_t *t, int nt)
{
    int f;
    for (f = 0; f < nt; f++)
        if (t[f].n && (!dflt || memcmp((const uint8_t *)p + t[f].off, (const uint8_t *)dflt + t[f].off, t[f].n)))
            rec(b, blk, inst, f, (const uint8_t *)p + t[f].off, t[f].n);
}
static uint32_t pre_take(uint8_t *b)              /* the unit's settings now -> b; its length (0: too many to keep) */
{
    int k;
    int16_t bpm = (int16_t)int_bpm;
    int8_t c8;
    float fv;
    pre_n = 12;
    pre_ovf = 0;
#define RG8(f, v) (c8 = (int8_t)(v), rec(b, PB_GLOBAL, 0, f, &c8, 1))
#define RGF(f, v) (fv = (v), rec(b, PB_GLOBAL, 0, f, &fv, 4))
    rec(b, PB_GLOBAL, 0, PG_BPM, &bpm, 2);
    RG8(PG_XF, xf_ms), RG8(PG_NUDGE, nudge_ms), RG8(PG_FIT, fit_slice), RG8(PG_BARS, bars_i);
    RG8(PG_SFXPITCH, sfx_pitch), RG8(PG_SFXDLY, sfx_dmix), RG8(PG_SFXVERB, part[P_HITS].send[FX_REV]);
    RGF(PG_CTHR, sfx_comp.thr), RGF(PG_CRATIO, sfx_comp.ratio), RGF(PG_CATT, sfx_comp.att), RGF(PG_CREL, sfx_comp.rel);
    RG8(PG_DLYW, dly_width), RG8(PG_LFOPRE, lfo[0].pre), RG8(PG_LFOTO, lfo[0].to);
    RG8(PG_DLYLO, dly_lo), RG8(PG_SDLYLO, sdly_lo);
    RGF(PG_LFOOCT, lfo[0].oct), RGF(PG_LFOBASE, lfo[0].base), RGF(PG_LFOQ, lfo[0].q), RG8(PG_PADPRE, stab_pre);
    RG8(PG_LFO2PRE, lfo[1].pre), RG8(PG_LFO2TO, lfo[1].to);
    RGF(PG_LFO2OCT, lfo[1].oct), RGF(PG_LFO2BASE, lfo[1].base), RGF(PG_LFO2Q, lfo[1].q);
    RG8(PG_BASSOCT, bass_oct), RG8(PG_PADOCT, pad_oct), RG8(PG_SLOTQ, slot_qi), RG8(PG_BPTAIL, bp_tail), RG8(PG_BPMODE, bp_mode);
    RGF(PG_L2HPF, l2_hpf), RG8(PG_L2TIGHT, l2_tight), RG8(PG_L2PITCH, l2_pitch), RG8(PG_L2FIT, l2_fit_slice), RG8(PG_L2NUDGE, l2_nudge_ms);
    RGF(PG_B1HPF, b1_hpf), RG8(PG_B1TIGHT, b1_tight), RG8(PG_B1PITCH, b1_pitch), RG8(PG_B1PAN, b1_pan);
    RG8(PG_L2PAN, l2_pan), RG8(PG_L2BARS, l2_bars_i), RG8(PG_L2XF, l2_xf_ms);
    for (k = 0; k < NPART; k++) {
        uint16_t ps = part[k].pat.set, vs = part[k].var.set;
        uint8_t sd[NFX];
        memcpy(sd, (const void *)part[k].send, NFX);
        rec(b, PB_PART, k, PP_PSET, &ps, 2), rec(b, PB_PART, k, PP_VSET, &vs, 2);
        c8 = part[k].pat.now, rec(b, PB_PART, k, PP_PNOW, &c8, 1);
        c8 = part[k].var.now, rec(b, PB_PART, k, PP_VNOW, &c8, 1);
        c8 = (int8_t)part[k].db, rec(b, PB_PART, k, PP_DB, &c8, 1);
        rec(b, PB_PART, k, PP_SEND, sd, NFX);
        c8 = (int8_t)part[k].mute, rec(b, PB_PART, k, PP_MUTE, &c8, 1);
    }
    if (bp_any) {                                 /* the break's pitch lane (only when not all 0): 32 steps, 2 bars */
        int8_t ln[34];
        memcpy(ln, (const void *)bp_st, 32), ln[32] = bp_bar[0], ln[33] = bp_bar[1];
        rec(b, PB_PART, P_BREAK, PP_PITCH, ln, 34);
    }
    for (k = 0; k < (int)BASS_LINES && bass_snd_ov[k] < 0; k++)
        ;
    if (k < (int)BASS_LINES)                      /* the bass lines' sounds PRESET picked (only when one is: a byte a
                                                   * line, -1 its factory sound) */
        rec(b, PB_PART, P_BASS, PP_SOUND, bass_snd_ov, BASS_LINES);
    for (k = 0; k < NFXS; k++)
        rec(b, PB_FX, k, 0, &fx_pick[k], 1), rec(b, PB_FX, k, 1, fx_kn[k], 4);
    for (k = 0; k < NMS; k++) {
        uint8_t mv = master_get(MST, k);
        rec(b, PB_MASTER, 0, k, &mv, 1);
    }
    for (k = 0; k < (int)BASS_SOUNDS; k++)
        rec_struct(b, PB_BASS, k, &snd[k], &BASS_SOUND[k], F_BASS, NF(F_BASS));
    rec_struct(b, PB_LFO, 0, &lfo[0].c, 0, F_LFOC, NF(F_LFOC));
    rec_struct(b, PB_LFO2, 0, &lfo[1].c, 0, F_LFOC, NF(F_LFOC));
    rec_struct(b, PB_PAD, 0, stab_pend ? (const void *)&stab_next : (const void *)&stab.p, 0, F_PAD, NF(F_PAD));
    for (k = 0; k < SFX_N; k++)
        rec_struct(b, PB_SFX, k, &sfx_snd[k], &SFX_SOUND[k], F_SFX, NF(F_SFX));
#undef RG8
#undef RGF
    if (pre_ovf || pre_n > PRE_MAX)               /* (full: some left out; not kept) */
        return 0;
    wr32(b, PRE_MAGIC), wr32(b + 4, pre_n), wr32(b + 8, pre_sum(b, pre_n));
    return pre_n;
}
enum { PUT_ALL, PUT_KEYS, PUT_LIVE };             /* pre_put's: all of it (stopped); the parts' keys alone (a beat
                                                   * before the bar line it loads at: the bar line takes them); the
                                                   * rest (at that bar line: what plays left to the bar line's choice) */
static int pre_put(const uint8_t *b, uint32_t max, int mode)   /* b -> the unit (0: not a whole one) */
{
    uint32_t n = rd32(b + 4), i;
    int k, bnow = -1, bnow2 = -1, leg_sfx_rev_seen = 0, part_sfx_rev_seen = 0, lfo2_seen = 0;
    uint8_t leg_sfx_rev = 70;
    if (max < 12u || rd32(b) != PRE_MAGIC || n < 12u || n > max || rd32(b + 8) != pre_sum(b, n))
        return 0;
    if (mode != PUT_KEYS) {
        stab_pend = 0;
        memset((void *)bp_st, 0, sizeof bp_st), bp_bar[0] = bp_bar[1] = 0;   /* (no lane kept: none) */
        bp_tail = 0, bp_mode = 0;                 /* (presets without them: TAIL CUT, MODE S950) */
        dly_lo = sdly_lo = DLY_LO_DEF;            /* (and the delays' low cut at ~150 Hz) */
        b1_hpf = 60.0f, b1_tight = 100, b1_pitch = 0, b1_pan = 0;
        l2_hpf = 320.0f, l2_tight = 80, l2_pitch = 0, l2_pan = 15, l2_fit_slice = 0, l2_bars_i = 1, l2_nudge_ms = 0, l2_xf_ms = 4;
        BRK2->pat.set = 0, BRK2->var.set = 0, BRK2->var.now = 0, BRK2->pat.rest = 1, BRK2->db = -4, BRK2->mute = 0;
        BRK2->send[FX_DLY] = 0, BRK2->send[FX_REV] = 20, BRK2->send[FX_MOD] = 0;
    }
    for (k = 0; k < (int)BASS_SOUNDS && mode != PUT_KEYS; k++)   /* (the sounds from their factory ones: then what
                                                                  *  was changed) */
        snd[k] = BASS_SOUND[k];
    if (mode != PUT_KEYS)
        for (k = 0; k < (int)BASS_LINES; k++)
            bass_snd_ov[k] = -1;
    for (k = 0; k < SFX_N && mode != PUT_KEYS; k++)
        sfx_snd[k] = SFX_SOUND[k];
    for (i = 12; i + 4u <= n;) {
        int blk = b[i], in = b[i + 1], f = b[i + 2];
        uint32_t ln = b[i + 3];
        const uint8_t *v = b + i + 4;
        int8_t c = (int8_t)v[0];
        float fv;
        if (i + 4u + ln > n)
            break;
        i += 4u + ln;
        if (mode == PUT_KEYS && !(blk == PB_PART && (f == PP_PSET || f == PP_VSET)))
            continue;
        if (mode == PUT_LIVE && blk == PB_PART && (f == PP_PNOW || f == PP_VNOW))
            continue;
        memcpy(&fv, v, ln == 4u ? 4u : 0u);
        if (blk == PB_LFO2 || (blk == PB_GLOBAL && f >= PG_LFO2PRE && f <= PG_LFO2Q))
            lfo2_seen = 1;
        if (blk == PB_GLOBAL && ln == 1u) {
            if (f == PG_XF) xf_ms = clamp(c, 0, 20);
            else if (f == PG_NUDGE) nudge_ms = clamp(c, -20, 20);
            else if (f == PG_FIT) fit_slice = (uint8_t)(c != 0);
            else if (f == PG_BARS) bars_i = (uint8_t)clamp(c, 0, 2);
            else if (f == PG_SFXPITCH) sfx_pitch = clamp(c, -24, 24);
            else if (f == PG_SFXDLY) sfx_dmix = (uint8_t)v[0] & 0x7Fu;
            else if (f == PG_SFXVERB) leg_sfx_rev = (uint8_t)v[0] & 0x7Fu, leg_sfx_rev_seen = 1;
            else if (f == PG_DLYW) dly_width = (uint8_t)v[0] & 0x7Fu;
            else if (f == PG_DLYLO) dly_lo = (uint8_t)v[0] & 0x7Fu;
            else if (f == PG_SDLYLO) sdly_lo = (uint8_t)v[0] & 0x7Fu;
            else if (f == PG_LFOPRE) lfo[0].pre = (int8_t)clamp(c, -1, 9);
            else if (f == PG_LFOTO) lfo[0].to = (uint8_t)clamp(c, 0, LTO_NONE);
            else if (f == PG_LFO2PRE) lfo[1].pre = (int8_t)clamp(c, -1, 9);
            else if (f == PG_LFO2TO) lfo[1].to = (uint8_t)clamp(c, 0, LTO_NONE);
            else if (f == PG_PADPRE) stab_pre = (int8_t)clamp(c, -1, STAB_SOUNDS - 1);
            else if (f == PG_BASSOCT) bass_oct = (int8_t)clamp(c, -1, 1);
            else if (f == PG_PADOCT) pad_oct = (int8_t)clamp(c, -2, 1);
            else if (f == PG_SLOTQ) slot_qi = (uint8_t)clamp(c, 0, 2);
            else if (f == PG_BPTAIL) bp_tail = (uint8_t)(c != 0);
            else if (f == PG_BPMODE) bp_mode = (uint8_t)(c != 0);
            else if (f == PG_L2TIGHT) l2_tight = clamp(c, 20, 100);
            else if (f == PG_L2PITCH) l2_pitch = clamp(c, -12, 12);
            else if (f == PG_L2FIT) l2_fit_slice = (uint8_t)(c != 0);
            else if (f == PG_L2NUDGE) l2_nudge_ms = clamp(c, -20, 20);
            else if (f == PG_B1TIGHT) b1_tight = clamp(c, 20, 100);
            else if (f == PG_B1PITCH) b1_pitch = clamp(c, -12, 12);
            else if (f == PG_B1PAN) b1_pan = clamp(c, -100, 100);
            else if (f == PG_L2PAN) l2_pan = clamp(c, -100, 100);
            else if (f == PG_L2BARS) l2_bars_i = (uint8_t)clamp(c, 0, 2);
            else if (f == PG_L2XF) l2_xf_ms = clamp(c, 0, 20);
        } else if (blk == PB_GLOBAL && ln == 2u && f == PG_BPM) {
            int16_t t;
            memcpy(&t, v, 2);
            int_bpm = clamp(t, 40, 250);
        } else if (blk == PB_GLOBAL && ln == 4u && fv == fv) {
            if (f == PG_CTHR) sfx_comp.thr = fclamp(fv, -40.0f, 0.0f);
            else if (f == PG_CRATIO) sfx_comp.ratio = fclamp(fv, 1.0f, 20.0f);
            else if (f == PG_CATT) sfx_comp.att = fclamp(fv, 0.1f, 200.0f);
            else if (f == PG_CREL) sfx_comp.rel = fclamp(fv, 5.0f, 2000.0f);
            else if (f == PG_LFOOCT) lfo[0].oct = fclamp(fv, 0.0f, 6.0f);
            else if (f == PG_LFOBASE) lfo[0].base = fclamp(fv, 20.0f, 12000.0f);
            else if (f == PG_LFOQ) lfo[0].q = fclamp(fv, 0.0f, 12.0f);
            else if (f == PG_LFO2OCT) lfo[1].oct = fclamp(fv, 0.0f, 6.0f);
            else if (f == PG_LFO2BASE) lfo[1].base = fclamp(fv, 20.0f, 12000.0f);
            else if (f == PG_LFO2Q) lfo[1].q = fclamp(fv, 0.0f, 12.0f);
            else if (f == PG_L2HPF) l2_hpf = fclamp(fv, 60.0f, 4000.0f);
            else if (f == PG_B1HPF) b1_hpf = fclamp(fv, 60.0f, 4000.0f);
        } else if (blk == PB_PART && in < NPART) {
            part_t *pt = &part[in];
            uint16_t u16 = (uint16_t)(v[0] | (ln > 1u ? v[1] << 8 : 0));
            if (f == PP_PSET && ln == 2u) pt->pat.set = u16;
            else if (f == PP_VSET && ln == 2u) pt->var.set = u16 & 0x7FFu;
            else if (f == PP_PNOW && ln == 1u) {
                if (in == P_BREAK) bnow = c;
                else if (in == P_BRK2) bnow2 = c;
                else pt->pat.now = (int8_t)clamp(c, 0, 15);
            }
            else if (f == PP_VNOW && ln == 1u) pt->var.now = (int8_t)clamp(c, 0, 11);
            else if (f == PP_DB && ln == 1u) pt->db = clamp(c, -31, 6);
            else if (f == PP_SEND && ln == NFX) {
                for (k = 0; k < NFX; k++) pt->send[k] = v[k] & 0x7Fu;
                if (in == P_HITS && pt->send[FX_REV] != 0) part_sfx_rev_seen = 1;
            }
            else if (f == PP_MUTE && ln == 1u) pt->mute = (uint8_t)(c != 0);
            else if (f == PP_PITCH && ln == 34u && in == P_BREAK)
                for (k = 0; k < 34; k++) {
                    int8_t sv = (int8_t)clamp((int8_t)v[k], -12, 12);
                    if (k < 32) bp_st[k >> 4][k & 15] = sv; else bp_bar[k - 32] = sv;
                }
            else if (f == PP_SOUND && ln == BASS_LINES && in == P_BASS)   /* (none: each line its factory sound) */
                for (k = 0; k < (int)BASS_LINES; k++)
                    bass_snd_ov[k] = (int8_t)v[k] >= 0 && (int8_t)v[k] < (int8_t)BASS_SOUNDS ? (int8_t)v[k] : -1;
        } else if (blk == PB_FX && in < NFXS) {
            if (f == 0 && ln == 1u && (v[0] < NFXPICK || in == FX_SDLY)) fx_pick[in] = v[0];
            else if (f == 1 && ln == 4u) memcpy(fx_kn[in], v, 4);
        } else if (blk == PB_MASTER && f < NMS && ln == 1u)
            master_set(MST, f, f == MS_PUMP_BY ? pump_norm_by(v[0] & 0x7Fu) : v[0] & 0x7Fu);
        else {
            uint8_t *dst = blk == PB_BASS && in < (int)BASS_SOUNDS ? (uint8_t *)&snd[in] : blk == PB_LFO ? (uint8_t *)&lfo[0].c
                         : blk == PB_LFO2 ? (uint8_t *)&lfo[1].c
                         : blk == PB_PAD ? (uint8_t *)&stab.p : blk == PB_SFX && in < SFX_N ? (uint8_t *)&sfx_snd[in] : 0;
            const fld_t *t = blk == PB_PAD ? F_PAD : blk == PB_SFX ? F_SFX : blk == PB_BASS ? F_BASS : F_LFOC;
            int nt = blk == PB_PAD ? NF(F_PAD) : blk == PB_SFX ? NF(F_SFX) : blk == PB_BASS ? NF(F_BASS) : NF(F_LFOC);
            if (dst && f < nt && ln && ln == t[f].n) {
                if (ln == 4u && t[f].n == 4u && fv != fv)
                    continue;                     /* (no NaN into a filter) */
                memcpy(dst + t[f].off, v, ln);
            }
        }
    }
    bp_sync();
    if (mode == PUT_KEYS)                         /* (the bar line: which plays, and resting) */
        return 1;
    if (!lfo2_seen)                               /* (a preset from before LFO 2: it off, as at power-on) */
        lfo_reset(&lfo[1]);
    if (leg_sfx_rev_seen && !part_sfx_rev_seen)
        part[P_HITS].send[FX_REV] = leg_sfx_rev;  /* migrate legacy PG_SFXVERB into unified part[P_HITS].send[FX_REV] */
    for (k = 0; k < NPART; k++)                   /* (no key set: resting) */
        if (k != P_BREAK && k != P_BRK2)
            part[k].pat.rest = (uint8_t)!part[k].pat.set;
    BRK->pat.rest = (uint8_t)!BRK->pat.set;       /* (the break: decoded, at once when stopped; else from the bar line) */
    if (!mc_running() && BRK->pat.set)
        choose((uint32_t)(bnow >= 0 && bnow < 16 && (BRK->pat.set >> bnow & 1u) ? bnow : set_next(BRK->pat.set, -1, 16)));
    BRK2->pat.rest = (uint8_t)!BRK2->pat.set;
    if (!mc_running() && BRK2->pat.set)
        choose2((uint32_t)(bnow2 >= 0 && bnow2 < 16 && (BRK2->pat.set >> bnow2 & 1u) ? bnow2 : set_next(BRK2->pat.set, -1, 16)));
    bass_for_line = -1, bass_for_snd = -1;        /* (the render: the sounds again) */
    sfx_snd_cur = -1, sfx_dirty = 1;
    if (!mc_running())
        sfx.p = *sfx_edited();
    for (k = 0; k < NFXS; k++)
        fx_set(fxslot_at(k), fx_pick[k], fx_kn[k]);
    fx_width(fxslot_at(FX_DLY), dly_width);
    fx_filter(fxslot_at(FX_DLY), dly_lo, 127), fx_filter(fxslot_at(FX_SDLY), sdly_lo, 127);
    tempo_set(int_bpm);
    return 1;
}
static void pre_send(void)                        /* 0x5A */
{
    uint32_t off, i, len = pre_take(pre_io);
    for (off = 0; off < len; off += 40u) {
        uint8_t m[8 + 80];
        uint32_t n = 0, c = len - off < 40u ? len - off : 40u;
        m[n++] = 0xF0, m[n++] = WIRE_HDR0, m[n++] = WIRE_HDR1, m[n++] = 0x12;
        m[n++] = (uint8_t)(off >> 7 & 0x7Fu), m[n++] = (uint8_t)(off & 0x7Fu);
        for (i = 0; i < c; i++)
            m[n++] = pre_io[off + i] >> 4, m[n++] = pre_io[off + i] & 15u;
        m[n++] = 0xF7;
        plat_sysex_send(m, n);
    }
    if (!len)
        wire_line("preset: too many changes to keep");
    wire_end();
}
static int pre_saved;                             /* (the times kept: the state's) */
static void pre_keep(void)                        /* the main loop: kept in the flash a moment after the transport stops */
{
    static uint32_t t_stop, last;
    uint32_t now = plat_ms(), n;
    if (mc_running()) {
        t_stop = now;
        return;
    }
    if (now - t_stop < 2000u || now - last < 1000u)
        return;
    last = now;
    n = pre_take(pre_io);
    if (n < 12u)
        return;
    {
        uint32_t sum = rd32(pre_io + 8), crc = pre_body_crc(pre_io, n);
        if (n == pre_kept_n && sum == pre_kept_sum && crc == pre_kept_crc)
            return;
        {   /* (and the same a second ago: not saved while a knob is still turning) */
            static uint32_t prev;
            uint32_t h = sum ^ crc ^ n;
            if (h != prev) {
                prev = h;
                return;
            }
        }
        if (!plat_store_save(OBJ_STATE, pre_io, n)) {
            pre_kept_n = n, pre_kept_sum = sum, pre_kept_crc = crc;
            pre_saved++;
        }
    }
}
/* a message in the large font, the screen its own for a moment (an octave, the clock, the factory settings) */
static char pop_t[2][24];
static uint32_t pop_until;
static void pop(const char *a, const char *b, uint32_t ms)
{
    pop_t[0][0] = pop_t[1][0] = 0;
    cat(pop_t[0], a), cat(pop_t[1], b);
    pop_until = plat_ms() + ms;
}
/* the factory settings: reset directly in code (GLO's FACTORY, then CONFIRM; zero .pool snapshot buffer) */
static uint8_t fact_arm;
static int slot_now = -1;                         /* (the preset slot loaded last: the scene playing) */
static int8_t wv_for = -1, wv2_for = -1;
static void defaults_reset(void)
{
    uint32_t i;
    memcpy(part, PART_DEF, sizeof part);
    xf_ms = 4, nudge_ms = 0, fit_slice = 0, bars_i = 1;
    b1_hpf = 60.0f, b1_tight = 100, b1_pitch = 0, b1_pan = 0;
    l2_hpf = 320.0f, l2_tight = 80, l2_pitch = 0, l2_pan = 15;
    l2_fit_slice = 0, l2_bars_i = 1, l2_nudge_ms = 0, l2_xf_ms = 4;
    memset((void *)bp_st, 0, sizeof bp_st);
    bp_bar[0] = bp_bar[1] = 0, bp_any = 0, bp_tail = 0, bp_mode = 0;
    sfx_pitch = 0, bass_oct = 0, pad_oct = 0, slot_qi = 1, sfx_dmix = 70;
    dly_width = 127, dly_lo = DLY_LO_DEF, sdly_lo = DLY_LO_DEF;
    fx_pick[0] = FXT_DELAY, fx_pick[1] = FXT_REVERB + RV_PLATE, fx_pick[2] = FXT_CHORUS, fx_pick[3] = FXT_DELAY;
    for (i = 0; i < BASS_SOUNDS; i++)
        snd[i] = BASS_SOUND[i];
    for (i = 0; i < BASS_LINES; i++)
        bass_snd_ov[i] = -1;
    bass_for_line = -1, bass_for_var = -1, bass_for_snd = -1;
    fx_start();
    fx_width(fxslot_at(FX_DLY), dly_width);
    stab_pend = 0;
    __asm__ volatile("" ::: "memory");
    stab_next = STAB_SOUND[0];
    stab.p = STAB_SOUND[0];
    __asm__ volatile("" ::: "memory");
    stab_pend = 1;
    stab_pre = 0, stab_for_pat = -1, stab_for_var = -1;
    for (i = 0; i < SFX_N; i++)
        sfx_snd[i] = SFX_SOUND[i];
    sfx_for_pat = -1, sfx_for_var = -1, sfx_snd_cur = -1, sfx_dirty = 1;
    sfx.p = sfx_snd[0];
    lfo_reset(&lfo[0]);
    lfo_reset(&lfo[1]);
    tempo_set(168);
    pend_ready = 0, pend2_ready = 0, stage_owner = -1, stage_turn = 0;
    choose(0);
    wv_for = -1, wv2_for = -1;
}
static void factory(void)
{
    if (mc_running() && mc_is_internal())
        mc_int_run(0);
    defaults_reset();
    fact_arm = 0, slot_now = -1;
    pop("FACTORY", "SETTINGS", 2000u);
}
static void pre_boot(void)                        /* power-on: the settings kept (HOME held: the factory's) */
{
    int n;
    if (plat_buttons() & (1u << B_HOME)) {
        pop("FACTORY", "SETTINGS", 2500u);
        return;
    }
    n = plat_store_load(OBJ_STATE, pre_io, PRE_MAX);
    if (n >= 12 && pre_put(pre_io, (uint32_t)n, PUT_ALL)) {
        pre_kept_n = (uint32_t)n;
        pre_kept_sum = rd32(pre_io + 8);
        pre_kept_crc = pre_body_crc(pre_io, (uint32_t)n);
    }
}
/* ---- the PRESET slots: 8 whole settings in the flash (OBJ_SLOT0..), as the kept one; the scenes. SAVE opens their page
 * (SAVE again, HOME or another section's button: back). There the white keys 1..8 are the slots: a key loads its slot,
 * stopped at once, playing at the next bar line of GLO's LOAD (1, 2 or 4 bars; the bass's, the pads' and the SFX's
 * lines are two bars), its keys a beat before so that bar line takes them and the next break is decoded in time.
 * SAVE held with a white key 1..8 stores the settings now in that slot; SAVE held alone a second, in the slot picked
 * (the one loaded last, or PRESET's). Playing, they are taken then and written when the transport stops (a flash
 * write stops the sound for a moment). PRESET turned picks a slot (and shows the page); it never loads. A tap of
 * SAVE never loads */
#define NSLOT 8
static uint8_t slot_io[PRE_MAX] PLAT_POOL;        /* (the one loading) */
static uint8_t slot_st[PRE_MAX] PLAT_POOL;        /* (the one waiting to be written) */
static int slot_cur, slot_load = -1, slot_store = -1, slot_keys;   /* picked; loading; waiting; its keys in */
static uint32_t slot_n, slot_stn, slot_full;      /* lengths; bit k: slot k holds one */
static int32_t slot_bar;                          /* (the bar line it loads at) */
static char slot_said[24];                        /* (what happened last, under the number) */
static uint8_t slot_back;                         /* (the page SAVE came from) */
static const uint8_t SLOT_Q[3] = {1, 2, 4};
static void slot_say(const char *a, int k)        /* "STORED 3" */
{
    char u[4];
    slot_said[0] = 0;
    cat(slot_said, a);
    if (k >= 0) { u_text((uint32_t)k + 1u, u); cat(slot_said, " "); cat(slot_said, u); }
}
static void slot_scan(void)                       /* power-on: which hold settings */
{
    int k;
    uint8_t h[12];
    for (k = 0, slot_full = 0; k < NSLOT; k++)
        if (plat_store_head(OBJ_SLOT0 + (uint32_t)k, h, 12) == 12 && rd32(h) == PRE_MAGIC)
            slot_full |= 1u << k;
}
static void slot_write(void)                      /* the one waiting, into the flash */
{
    if (!plat_store_save(OBJ_SLOT0 + (uint32_t)slot_store, slot_st, slot_stn))
        slot_full |= 1u << slot_store, slot_say("STORED", slot_store);
    else
        slot_say("NOT STORED", -1);
    slot_store = -1;
}
static void slot_save(int k)                      /* the settings now into slot k */
{
    slot_stn = pre_take(slot_st);
    slot_cur = k;
    if (!slot_stn) {
        slot_say("TOO MANY CHANGES", -1);
        return;
    }
    slot_store = k, slot_now = k;
    if (mc_running())
        slot_say("STORES AT STOP", -1);
    else
        slot_write();
}
static void slot_go(int k)                        /* a white key on the slots' page: slot k loads */
{
    int n = plat_store_load(OBJ_SLOT0 + (uint32_t)k, slot_io, PRE_MAX);
    int32_t q = SLOT_Q[slot_qi];
    slot_cur = k;
    if (n < 12 || rd32(slot_io) != PRE_MAGIC || rd32(slot_io + 4) > (uint32_t)n
        || rd32(slot_io + 8) != pre_sum(slot_io, rd32(slot_io + 4))) {
        slot_say("EMPTY", k);
        return;
    }
    slot_n = (uint32_t)n, slot_load = k, slot_keys = 0;
    slot_bar = shown_tick < 0 ? 0 : (shown_tick / 96 / q + 1) * q;
    slot_say("LOADS", k);
}
static void slot_poll(void)                       /* the main loop: a load at its bar line; a store at the stop */
{
    int32_t tk = shown_tick;
    if (slot_load >= 0) {
        if (!mc_running()) {
            pre_put(slot_io, slot_n, PUT_ALL);
            slot_now = slot_load, slot_say("LOADED", slot_load), slot_load = -1;
        } else if (tk >= 0) {
            if (!slot_keys && tk >= slot_bar * 96 - 24)
                pre_put(slot_io, slot_n, PUT_KEYS), slot_keys = 1;
            if (tk >= slot_bar * 96) {
                pre_put(slot_io, slot_n, slot_keys ? PUT_LIVE : PUT_ALL);
                slot_now = slot_load, slot_say("LOADED", slot_load), slot_load = -1;
            }
        }
    }
    if (slot_store >= 0 && !mc_running())
        slot_write();
}
static void pre_piece(const uint8_t *p, uint32_t n)   /* 0x5B: offset (2 x 7 bits), then nibbles */
{
    uint32_t off = (uint32_t)p[0] << 7 | p[1], i;
    for (i = 0; 2u + 2u * i + 1u < n && off + i < sizeof pre_io; i++)
        pre_io[off + i] = (uint8_t)((p[2u + 2u * i] & 15u) << 4 | (p[3u + 2u * i] & 15u));
}
static void say_state(void);
int app_sysex(const uint8_t *p, uint32_t n)
{
    if (!wire_ours(p, n))
        return 0;
    if (p[2] == 0x10)
        say_state();
    else if (p[2] == 0x50 && n > 3u)
        remote_break = (int8_t)(p[3] & 15u);
    else if (p[2] == 0x51 && n > 4u)
        knob_set(p[3] & 3u, (int32_t)p[4] - 64);
    else if (p[2] == 0x52 && n > 3u)
        mc_internal(!p[3], (float)int_bpm);
    else if (p[2] == 0x53 && n > 4u)
        tempo_set((int32_t)p[3] * 128 + p[4]);
    else if (p[2] == 0x54 && n > 3u)
        mc_int_run(p[3]);
    else if (p[2] == 0x56 && n > 3u)
        remote_hit = (int8_t)(p[3] & 15u);
    else if (p[2] == 0x57 && n > 3u)
        remote_brk2 = (int8_t)(p[3] & 15u);
    else if (p[2] == 0x5A)
        pre_send();
    else if (p[2] == 0x5B && n > 5u)
        pre_piece(p + 3, n - 3u);
    else if (p[2] == 0x5C) {
        wire_line(pre_put(pre_io, sizeof pre_io, PUT_ALL) ? "preset ok" : "preset refused: not whole");
        wire_end();
    }
    else if (p[2] == 0x55 && n > 5u)
        remote_fx[0] = p[3] | 0x80u, remote_fx[1] = p[4], remote_fx[2] = p[5];   /* (applied in the main loop) */
    else
        return 0;
    return 1;
}

/* ---- the panel: the main page, EDIT's (BREAK, BASS 1 / 2, MIX 1 / 2) and FX's (MASTER, TONE, DELAY, REVERB, MOD) */
/* each section opens on its view (the break's waveform, the bass line's steps, the mix's meters, the effects at work:
 * the knobs then work its first page, shown in the bottom bar); ALGO steps through its pages and back to the view */
enum { PG_MAIN, PG_BREAKV, PG_BREAK, PG_BRKP, PG_BASSV, PG_BASS1, PG_BASS2, PG_SFXV, PG_SFX1, PG_SFX2, PG_SFX3, PG_SFX4, PG_SFX5, PG_SFX6, PG_PADSV, PG_PAD1, PG_PAD2, PG_PAD3, PG_PAD4, PG_PAD5, PG_MIXV, PG_MIX1, PG_MIX2, PG_MIX3,
       PG_FXV, PG_MASTER, PG_DUCK, PG_TONE, PG_DELAY, PG_REVERB, PG_MOD, PG_LFOV, PG_LFO, PG_ST1, PG_ST2, PG_ST3, PG_SLOTS, PG_GLO1, PG_GLO2, PG_LAYERV, PG_LAYER1, PG_STEPS, NPG };
/* the sections: their pages (the first the view), the button that opens them (EDIT's go round: next), the bottom bar's
 * hint and what goes back; and each page's title and section */
enum { SC_MAIN, SC_BREAK, SC_BASS, SC_HITS, SC_PADS, SC_MIX, SC_FX, SC_LFO, SC_SLOTS, SC_GLO, SC_LAYER, SC_STEPS, NSEC };
typedef struct { uint8_t first, n, button, next; const char *hint, *back; } sec_t;
static const sec_t SEC[NSEC] = {
    [SC_MAIN] = {PG_MAIN, 1, NB, SC_MAIN, "", ""},
    [SC_BREAK] = {PG_BREAKV, 3, B_EDIT, SC_LAYER, "ALGO page  EDIT break 2", "HOME"},
    [SC_BASS] = {PG_BASSV, 3, B_EDIT, SC_HITS, "ALGO page  EDIT sfx", "HOME"},
    [SC_HITS] = {PG_SFXV, 7, B_EDIT, SC_PADS, "ALGO page  EDIT pads", "HOME"},
    [SC_PADS] = {PG_PADSV, 6, B_EDIT, SC_MIX, "ALGO page  EDIT mix", "SELECT sound"},
    [SC_MIX] = {PG_MIXV, 4, B_EDIT, SC_BREAK, "ALGO page  EDIT break", "HOME"},
    [SC_FX] = {PG_FXV, 7, B_FX, SC_MAIN, "ALGO page", "FX"},
    [SC_LFO] = {PG_LFOV, 5, B_LFO, SC_MAIN, "SEL lfo 1/2  ALGO", "LFO"},
    [SC_SLOTS] = {PG_SLOTS, 1, NB, SC_MAIN, "", ""},  /* (SAVE opens it: slot_input) */
    [SC_GLO] = {PG_GLO1, 2, B_GLO, SC_MAIN, "ALGO page", "GLO"},
    [SC_LAYER] = {PG_LAYERV, 2, B_EDIT, SC_BASS, "ALGO fx  EDIT bass", "HOME"},
    [SC_STEPS] = {PG_STEPS, 1, NB, SC_MAIN, "", ""},  /* (SEQ opens it on the part on screen, and closes it) */
};
static const struct { const char *title; uint8_t sec; } PAGE[NPG] = {
    [PG_MAIN] = {"", SC_MAIN}, [PG_BREAKV] = {"BREAK 1", SC_BREAK}, [PG_BREAK] = {"BREAK 1 TIME", SC_BREAK}, [PG_BRKP] = {"PITCH", SC_BREAK},
    [PG_BASSV] = {"BASS LINE", SC_BASS}, [PG_BASS1] = {"BASS FILTER", SC_BASS}, [PG_BASS2] = {"BASS MOTION", SC_BASS},
    [PG_SFXV] = {"SFX", SC_HITS}, [PG_SFX1] = {"SFX OSC", SC_HITS}, [PG_SFX2] = {"SFX MOTION", SC_HITS},
    [PG_SFX3] = {"SFX TONE", SC_HITS}, [PG_SFX4] = {"SFX ENV", SC_HITS}, [PG_SFX5] = {"SFX COMP", SC_HITS},
    [PG_SFX6] = {"SFX DELAY", SC_HITS}, [PG_PADSV] = {"PADS", SC_PADS},
    [PG_PAD1] = {"PAD OSC", SC_PADS}, [PG_PAD2] = {"PAD FILTER", SC_PADS}, [PG_PAD3] = {"PAD ENV", SC_PADS},
    [PG_PAD4] = {"PAD MOTION", SC_PADS}, [PG_PAD5] = {"PAD LFO", SC_PADS},
    [PG_MIXV] = {"MIX", SC_MIX}, [PG_MIX1] = {"MIX DELAY", SC_MIX}, [PG_MIX2] = {"MIX REVERB", SC_MIX},
    [PG_MIX3] = {"MIX MOD", SC_MIX},
    [PG_FXV] = {"FX", SC_FX}, [PG_MASTER] = {"MASTER", SC_FX}, [PG_DUCK] = {"DUCK", SC_FX}, [PG_TONE] = {"TONE", SC_FX}, [PG_DELAY] = {"DELAY", SC_FX},
    [PG_REVERB] = {"REVERB", SC_FX}, [PG_MOD] = {"MOD", SC_FX},
    [PG_LFOV] = {"", SC_LFO}, [PG_LFO] = {"OUT", SC_LFO}, [PG_ST1] = {"STAGE 1", SC_LFO},   /* (shown after "LFO 1 " or
                                                   * "LFO 2 ") */
    [PG_ST2] = {"STAGE 2", SC_LFO}, [PG_ST3] = {"STAGE 3", SC_LFO},
    [PG_SLOTS] = {"PRESET", SC_SLOTS}, [PG_GLO1] = {"GLOBAL", SC_GLO}, [PG_GLO2] = {"SYSTEM", SC_GLO},
    [PG_LAYERV] = {"BREAK 2", SC_LAYER}, [PG_LAYER1] = {"BREAK 2 TIME", SC_LAYER}, [PG_STEPS] = {"STEPS", SC_STEPS},
};
static uint8_t page;
/* the STEPS page (#47, SEQ): the pattern playing on the part it was opened on, its 16ths on the white keys: tap one to
 * pick it, hold several to change them together; K1 sets them. What it is changed to, it stays */
static uint8_t sq_part, sq_from, sq_cur;
static uint16_t sq_held;
static uint32_t sq_slice(uint32_t k)               /* the slice step k plays */
{
    const uint8_t *o = k_order(part[sq_part].pat.now, part[sq_part].var.now);
    return o ? o[k & 15u] : k & 15u;
}
static uint32_t sq_gl(uint32_t k)                  /* step k's gate and level cuts (gate << 4 | level; 0: as played) */
{
    const uint8_t *g = k_gl(part[sq_part].pat.now, part[sq_part].var.now);
    return g ? g[k & 15u] : 0u;
}
static uint32_t sq_step(void) { return sq_held ? (uint32_t)__builtin_ctz(sq_held) : sq_cur; }   /* the step shown */
static uint32_t sq_moved(void)                     /* the steps not playing their own slice (as the original) */
{
    uint32_t k, m = 0;
    for (k = 0; k < 16u; k++)
        m |= (uint32_t)(sq_slice(k) != k) << k;
    return m;
}
static int sec_of(int p) { return PAGE[p].sec; }
static int is_view(int p) { return p != PG_MAIN && p < PG_SLOTS && p == SEC[PAGE[p].sec].first; }   /* (the slots' and
                                                   * GLO's pages: no view) */
static int ctl(int p);                            /* the page the knobs work on (after KN) */
static const uint8_t MOD_PICK[3] = {FXT_CHORUS, FXT_PHASER, FXT_LOFI};
static const char *const LFO_S[BASS_NLFO] = {"OFF", "2 BAR", "1 BAR", "1/2", "1/4", "1/8", "1/8T", "1/16", "1/16T",
                                             "1/32", "3CYCLE", "3CYC 2B", "3CYC 4B", "3CYC 8B", "3CYC16B", "3CYC32B",
                                             "4 BAR", "8 BAR"};

static bass_sound_t *edited(void) { return &snd[bass_sound_idx(BAS->pat.now)]; }
static float fclamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- the knobs: a row each, per page (KN: its name, where its value lives, what a click does, how it reads, where its
 * box's bar sits), one kn_turn and one kn_box for them all. A few are more than a number: KN_CUSTOM (kn_custom_*), and
 * KN_ROUTE, the LFO's CUT and REZ, which are the filter's of what ROUTE names */
enum { KN_NONE, KN_I32, KN_U8, KN_F, KN_SNDF, KN_SNDU8, KN_SFXF, KN_SFXU8, KN_MST, KN_FX, KN_CUSTOM, KN_ROUTE, KN_MIX };
enum { KS_ADD, KS_EXP, KS_DIR, KS_TOGGLE };       /* a click adds step; multiplies by 2^(1 / step); +-1; flips */
enum { F_MS, F_SMS, F_LIST, F_HZ, F_HZS, F_F1, F_MSR, F_X100, F_DB, F_PCT, F_PUMP, F_PUMPMS, F_LVL, F_EQ, F_DLYT,
       F_DLYTONE, F_DLYLO, F_TAPE, F_OCT, F_16, F_ST, F_SYNC, F_CT, F_NOTCH, F_SHAPE, F_ST1, F_TILT, F_DBF, F_RATIO, F_MS1,
       F_SDLYT, F_BPM, F_N, F_PCTN, F_HPF, F_PAN, F_SCHPF, F_SPLIT, F_SOFT };
enum { KC_TEMPO, KC_DLYTIME, KC_TAPE, KC_SDLYTIME, KC_CLOCK, KC_FACTORY, KC_CONFIRM, KC_CPU, KC_XRUNS, KC_BPSTEP, KC_BPBAR,
       KC_SQSLICE, KC_SQPITCH, KC_SQGATE, KC_SQLEVEL };
enum { KA_NONE, KA_BASS, KA_DLYW, KA_LFOHAND, KA_PAD, KA_DLYLO, KA_SFX };   /* after a turn: the bass/SFX sound live, the delay's width, a preset left */
typedef struct {
    const char *name;                             /* (0: the effect's own, fx_knob_name) */
    uint8_t kind, step_kind, fmt, after, lbase;   /* lbase: F_LIST's first value */
    uint16_t arg;                                 /* KN_SND*: the offset in the sound; KN_MST: MS_*; KN_FX: slot * 4 +
                                                   * knob; KN_CUSTOM: KC_*; KN_ROUTE: 0 CUT, 1 REZ; KN_MIX: row*4+col */
    void *p;                                      /* KN_I32, KN_U8, KN_F: the variable (written by the main loop only:
                                                   * the render reads it as declared, volatile) */
    float lo, hi, step;
    float nscale;                                 /* the bar: value * nscale (KS_EXP: log2(value / lo) * nscale) */
    int16_t nlo, nhi;                             /* ... in nlo..nhi */
    const char *const *list;
} knob_t;
static const char *const FIT_S[2] = {"VARI", "SLICE"}, *const TAIL_S[2] = {"CUT", "RUN"}, *const MODE_S[2] = {"S950", "CLEAN"};
static const char *const ROUTE_S[6] = {"BASS", "BRK 1", "BRK 2", "DRUMS", "PADS", "NONE"};
static const char *const CLOCK_S[2] = {"INT", "SYNC"}, *const FACT_S[2] = {"NO", "ARMED"}, *const CONF_S[2] = {"-", "TURN"};
static const char *const SLOTQ_S[3] = {"1 BAR", "2 BARS", "4 BARS"}, *const DASH_S[1] = {"-"};
static const char *const SQGATE_S[8] = {"1/8", "1/4", "3/8", "1/2", "5/8", "3/4", "7/8", "ALL"};   /* (7 - its cut) */
static const char *const SQLEVEL_S[8] = {"-22dB", "-16dB", "-12dB", "-9dB", "-6dB", "-4dB", "-2dB", "0dB"};
static const char *const SHAPE_S[6] = {"SINE", "TRI", "SQUARE", "SAW UP", "SAW DN", "FLAT"}, *const SPAN_S[6] = {"AS SET", "2 BARS", "4 BARS", "8 BARS", "16 BARS",
                                                                                            "32 BARS"};
#define SNDOFF(f) ((uint16_t)offsetof(bass_sound_t, f))
#define SFXOFF(f) ((uint16_t)offsetof(jfx_sound_t, f))
#define VP(x) ((void *)(x))
#define K_PCT(nm, kd, a, ptr) {.name = nm, .kind = kd, .fmt = F_PCT, .arg = a, .p = VP(ptr), .hi = 127, .step = 2, .nscale = 1, .nhi = 127}
#define K_LEVEL(nm, pp) {.name = nm, .kind = KN_I32, .fmt = F_DB, .p = VP(&part[pp].db), .lo = -31, .hi = 6, .step = 1, \
                         .nscale = 1, .nlo = -31, .nhi = 6}
/* 5-strip MIX knob table (indexed by [row 0=LVL, 1=DLY, 2=REV, 3=MOD][part_idx]); SELECT shifts 4-knob window 1..4 / 2..5 */
static const knob_t KN_MIX_TBL[4][NPART] = {
    {K_LEVEL("BRK1", P_BREAK), K_LEVEL("BASS", P_BASS), K_LEVEL("SFX", P_HITS), K_LEVEL("PADS", P_PADS), K_LEVEL("BRK2", P_BRK2)},
    {K_PCT("BRK1", KN_U8, 0, &part[P_BREAK].send[FX_DLY]), K_PCT("BASS", KN_U8, 0, &part[P_BASS].send[FX_DLY]),
     K_PCT("SFX",  KN_U8, 0, &part[P_HITS].send[FX_DLY]),  K_PCT("PADS", KN_U8, 0, &part[P_PADS].send[FX_DLY]),
     K_PCT("BRK2", KN_U8, 0, &part[P_BRK2].send[FX_DLY])},
    {K_PCT("BRK1", KN_U8, 0, &part[P_BREAK].send[FX_REV]), K_PCT("BASS", KN_U8, 0, &part[P_BASS].send[FX_REV]),
     K_PCT("SFX",  KN_U8, 0, &part[P_HITS].send[FX_REV]),  K_PCT("PADS", KN_U8, 0, &part[P_PADS].send[FX_REV]),
     K_PCT("BRK2", KN_U8, 0, &part[P_BRK2].send[FX_REV])},
    {K_PCT("BRK1", KN_U8, 0, &part[P_BREAK].send[FX_MOD]), K_PCT("BASS", KN_U8, 0, &part[P_BASS].send[FX_MOD]),
     K_PCT("SFX",  KN_U8, 0, &part[P_HITS].send[FX_MOD]),  K_PCT("PADS", KN_U8, 0, &part[P_PADS].send[FX_MOD]),
     K_PCT("BRK2", KN_U8, 0, &part[P_BRK2].send[FX_MOD])},
};
#define K_MIX4(row) {.kind = KN_MIX, .arg = (row) * 4 + 0}, {.kind = KN_MIX, .arg = (row) * 4 + 1}, \
                    {.kind = KN_MIX, .arg = (row) * 4 + 2}, {.kind = KN_MIX, .arg = (row) * 4 + 3}
#define K_FX4(sl) K_PCT(0, KN_FX, sl * 4, 0), K_PCT(0, KN_FX, sl * 4 + 1, 0), K_PCT(0, KN_FX, sl * 4 + 2, 0), K_PCT(0, KN_FX, sl * 4 + 3, 0)
#define K_STAGE(k) \
    {.name = "RATE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .after = KA_LFOHAND, .p = VP(&lfo[0].c.l[k]), .lo = BASS_2M, \
     .hi = BASS_8M, .nscale = 1, .nlo = BASS_2M, .nhi = BASS_8M, .list = LFO_S}, \
    {.name = "SHAPE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .after = KA_LFOHAND, .p = VP(&lfo[0].c.h[k]), .hi = 5, \
     .nscale = 1, .nhi = 5, .list = SHAPE_S}, \
    {.name = "LENGTH", .kind = KN_U8, .fmt = F_16, .after = KA_LFOHAND, .p = VP(&lfo[0].c.s[k]), .lo = 1, .hi = 128, .step = 1, \
     .nscale = 1, .nlo = 1, .nhi = 128}, \
    {.name = "SPAN", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .after = KA_LFOHAND, .lbase = BASS_THREE, \
     .p = VP(&lfo[0].c.lfo), .lo = BASS_THREE, .hi = BASS_THREE_32BAR, .nscale = 1, .nlo = BASS_THREE, .nhi = BASS_THREE_32BAR, .list = SPAN_S}
static const knob_t KN[NPG][4] = {
    [PG_MAIN] = {{.name = "TEMPO", .kind = KN_CUSTOM, .arg = KC_TEMPO, .lo = 40, .hi = 250, .nscale = 1, .nlo = 40, .nhi = 250},
                 K_LEVEL("BASS", P_BASS),
                 K_LEVEL("BRK2", P_BRK2),
                 K_LEVEL("BRK1", P_BREAK)},
    [PG_BREAKV] = {{.name = "HPF", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_HPF, .p = VP(&b1_hpf),
                    .lo = 60, .hi = 4000, .step = 12, .nscale = 100, .nhi = 606},
                   {.name = "TIGHT", .kind = KN_I32, .fmt = F_PCTN, .p = VP(&b1_tight), .lo = 20, .hi = 100, .step = 5,
                    .nscale = 1, .nlo = 20, .nhi = 100},
                   {.name = "PITCH", .kind = KN_I32, .fmt = F_ST, .p = VP(&b1_pitch), .lo = -12, .hi = 12, .step = 1,
                    .nscale = 1, .nlo = -12, .nhi = 12},
                   {.name = "PAN", .kind = KN_I32, .fmt = F_PAN, .p = VP(&b1_pan), .lo = -100, .hi = 100, .step = 5,
                    .nscale = 1, .nlo = -100, .nhi = 100}},
    [PG_BREAK] = {{.name = "FIT", .kind = KN_U8, .step_kind = KS_TOGGLE, .fmt = F_LIST, .p = VP(&fit_slice), .hi = 1, .nscale = 1,
                   .nhi = 1, .list = FIT_S},
                  {.name = "BARS", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&bars_i), .hi = 2, .nscale = 1, .nhi = 2,
                   .list = BARS_S},
                  {.name = "NUDGE", .kind = KN_I32, .fmt = F_SMS, .p = VP(&nudge_ms), .lo = -20, .hi = 20, .step = 1, .nscale = 1,
                   .nlo = -20, .nhi = 20},
                  {.name = "XFADE", .kind = KN_I32, .fmt = F_MS, .p = VP(&xf_ms), .hi = 20, .step = 1, .nscale = 1, .nhi = 20}},
    [PG_STEPS] = {{.name = "SLICE", .kind = KN_CUSTOM, .arg = KC_SQSLICE, .fmt = F_N, .nscale = 1, .nlo = 1, .nhi = 16},
                  {.name = "PITCH", .kind = KN_CUSTOM, .arg = KC_SQPITCH, .fmt = F_ST, .nscale = 1, .nlo = -12, .nhi = 12},
                  {.name = "GATE", .kind = KN_CUSTOM, .arg = KC_SQGATE, .fmt = F_LIST, .list = SQGATE_S, .nscale = 1,
                   .nhi = 7},
                  {.name = "LEVEL", .kind = KN_CUSTOM, .arg = KC_SQLEVEL, .fmt = F_LIST, .list = SQLEVEL_S, .nscale = 1,
                   .nhi = 7}},
    [PG_BRKP] = {{.name = "STEP", .kind = KN_CUSTOM, .arg = KC_BPSTEP, .fmt = F_ST, .nscale = 1, .nlo = -12, .nhi = 12},
                 {.name = "BAR", .kind = KN_CUSTOM, .arg = KC_BPBAR, .fmt = F_ST, .nscale = 1, .nlo = -12, .nhi = 12},
                 {.name = "MODE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&bp_mode), .hi = 1,
                  .nscale = 1, .nhi = 1, .list = MODE_S},
                 {.name = "TAIL", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&bp_tail), .hi = 1,
                  .nscale = 1, .nhi = 1, .list = TAIL_S}},
    [PG_BASS1] = {{.name = "CUT", .kind = KN_SNDF, .step_kind = KS_EXP, .fmt = F_HZ, .after = KA_BASS, .arg = SNDOFF(cut),
                   .lo = 40, .hi = 9000, .step = 12, .nscale = 100, .nhi = 781},     /* a semitone a click */
                  {.name = "REZ", .kind = KN_SNDF, .fmt = F_F1, .after = KA_BASS, .arg = SNDOFF(q), .lo = 0.5f, .hi = 12,
                   .step = 0.1f, .nscale = 10, .nlo = 5, .nhi = 120},
                  {.name = "ENV", .kind = KN_SNDF, .fmt = F_HZS, .after = KA_BASS, .arg = SNDOFF(eamt), .lo = -2000, .hi = 4000,
                   .step = 50, .nscale = 1, .nlo = -2000, .nhi = 4000},
                  {.name = "DECAY", .kind = KN_SNDF, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_BASS, .arg = SNDOFF(edec),
                   .lo = 5, .hi = 1500, .step = 8, .nscale = 100, .nhi = 823}},
    [PG_BASS2] = {{.name = "GLIDE", .kind = KN_SNDF, .fmt = F_MSR, .after = KA_BASS, .arg = SNDOFF(glide), .hi = 500, .step = 5,
                   .nscale = 1, .nhi = 500},     /* (the sound's own LFO and DEPTH were here: gone, #17; LFO 1 / 2) */
                  {.name = "RELEASE", .kind = KN_SNDF, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_BASS, .arg = SNDOFF(rel),
                   .lo = 5, .hi = 2000, .step = 8, .nscale = 100, .nhi = 864},
                  {.name = "DRIVE", .kind = KN_SNDF, .fmt = F_F1, .after = KA_BASS, .arg = SNDOFF(drive), .lo = 1, .hi = 10,
                   .step = 0.1f, .nscale = 10, .nlo = 10, .nhi = 100},
                  {.name = "SUB", .kind = KN_SNDF, .fmt = F_X100, .after = KA_BASS, .arg = SNDOFF(sub), .hi = 1, .step = 0.02f,
                   .nscale = 100, .nhi = 100}},
    [PG_MIXV] = {K_MIX4(0)},
    [PG_MIX1] = {K_MIX4(1)},
    [PG_MIX2] = {K_MIX4(2)},
    [PG_MIX3] = {K_MIX4(3)},
    [PG_PADSV] = {{.name = "CUT", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_HZ, .after = KA_PAD, .p = VP(&stab.p.cut),
                   .lo = 60, .hi = 12000, .step = 12, .nscale = 100, .nhi = 764},
                  {.name = "DRIVE", .kind = KN_F, .fmt = F_F1, .after = KA_PAD, .p = VP(&stab.p.drive), .lo = 1, .hi = 10,
                   .step = 0.1f, .nscale = 10, .nlo = 10, .nhi = 100},
                  {.name = "RELEASE", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_PAD, .p = VP(&stab.p.rel),
                   .lo = 20, .hi = 4000, .step = 8, .nscale = 100, .nhi = 764},
                  {.name = "LFO", .kind = KN_F, .fmt = F_OCT, .p = VP(&stab.p.ldepth), .hi = 6, .step = 0.1f,
                   .nscale = 10, .nhi = 60}},
    [PG_PAD1] = {{.name = "WAVES", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .after = KA_PAD, .p = VP(&stab.p.waves),
                  .hi = STAB_NWAVES - 1, .nscale = 1, .nhi = STAB_NWAVES - 1, .list = STAB_WAVES_S},
                 {.name = "SYNC", .kind = KN_F, .fmt = F_SYNC, .after = KA_PAD, .p = VP(&stab.p.sync), .lo = 1, .hi = 8,
                  .step = 0.05f, .nscale = 10, .nlo = 10, .nhi = 80},
                 {.name = "SUB", .kind = KN_F, .fmt = F_X100, .after = KA_PAD, .p = VP(&stab.p.sub), .hi = 1, .step = 0.02f,
                  .nscale = 100, .nhi = 100},
                 {.name = "DRIFT", .kind = KN_F, .fmt = F_CT, .after = KA_PAD, .p = VP(&stab.p.drift), .hi = 40, .step = 0.5f,
                  .nscale = 1, .nhi = 40}},
    [PG_PAD2] = {{.name = "CUT", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_HZ, .after = KA_PAD, .p = VP(&stab.p.cut),
                  .lo = 60, .hi = 12000, .step = 12, .nscale = 100, .nhi = 764},
                 {.name = "REZ", .kind = KN_F, .fmt = F_F1, .after = KA_PAD, .p = VP(&stab.p.q), .lo = 0.5f, .hi = 12, .step = 0.1f,
                  .nscale = 10, .nlo = 5, .nhi = 120},
                 {.name = "ENV", .kind = KN_F, .fmt = F_OCT, .after = KA_PAD, .p = VP(&stab.p.env), .hi = 6, .step = 0.1f,
                  .nscale = 10, .nhi = 60},
                 {.name = "DECAY", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_PAD, .p = VP(&stab.p.fdec),
                  .lo = 10, .hi = 3000, .step = 8, .nscale = 100, .nhi = 823}},
    [PG_PAD3] = {{.name = "ATTACK", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_PAD, .p = VP(&stab.p.att),
                  .lo = 1, .hi = 2000, .step = 6, .nscale = 100, .nhi = 1097},
                 {.name = "DECAY", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_PAD, .p = VP(&stab.p.dec),
                  .lo = 20, .hi = 4000, .step = 8, .nscale = 100, .nhi = 764},
                 {.name = "SUSTAIN", .kind = KN_F, .fmt = F_X100, .after = KA_PAD, .p = VP(&stab.p.sus), .hi = 1, .step = 0.02f,
                  .nscale = 100, .nhi = 100},
                 {.name = "RELEASE", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_PAD, .p = VP(&stab.p.rel),
                  .lo = 20, .hi = 4000, .step = 8, .nscale = 100, .nhi = 764}},
    [PG_PAD4] = {{.name = "NOTCH", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_NOTCH, .after = KA_PAD, .p = VP(&stab.p.notch),
                  .lo = 80, .hi = 8000, .step = 12, .nscale = 100, .nhi = 664},
                 {.name = "NOISE", .kind = KN_F, .fmt = F_OCT, .after = KA_PAD, .p = VP(&stab.p.ndepth), .hi = 3, .step = 0.1f,
                  .nscale = 10, .nhi = 30},
                 {.name = "RATE", .kind = KN_F, .fmt = F_F1, .after = KA_PAD, .p = VP(&stab.p.nrate), .lo = 0.1f, .hi = 12,
                  .step = 0.1f, .nscale = 10, .nlo = 1, .nhi = 120},
                 {.name = "VEL", .kind = KN_F, .fmt = F_X100, .after = KA_PAD, .p = VP(&stab.p.veldev), .hi = 1, .step = 0.02f,
                  .nscale = 100, .nhi = 100}},
    [PG_PAD5] = {{.name = "WAVE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&stab.p.lwave),
                  .hi = STAB_NLWAVES - 1, .nscale = 1, .nhi = STAB_NLWAVES - 1, .list = STAB_LWAVE_S},
                 {.name = "RATE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&stab.p.lrate),
                  .hi = STAB_NLRATES - 1, .nscale = 1, .nhi = STAB_NLRATES - 1, .list = STAB_LRATE_S},
                 {.name = "DEPTH", .kind = KN_F, .fmt = F_OCT, .p = VP(&stab.p.ldepth), .hi = 6, .step = 0.1f,
                  .nscale = 10, .nhi = 60},
                 {.name = "RESTART", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&stab.p.lsync),
                  .hi = 1, .nscale = 1, .nhi = 1, .list = STAB_LSYNC_S}},
    [PG_SFXV] = {{.name = "CUT", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_HZ, .after = KA_SFX, .arg = SFXOFF(cut), .lo = 60, .hi = 9000,
                  .step = 12, .nscale = 100, .nhi = 723},
                 {.name = "PITCH", .kind = KN_I32, .fmt = F_ST, .p = VP(&sfx_pitch), .lo = -24, .hi = 24, .step = 1, .nscale = 1,
                  .nlo = -24, .nhi = 24},
                 K_PCT("DELAY", KN_U8, 0, &sfx_dmix),
                 {.name = "SWEEP", .kind = KN_SFXF, .fmt = F_ST, .after = KA_SFX, .arg = SFXOFF(sweep), .lo = -48, .hi = 48, .step = 1, .nscale = 1,
                  .nlo = -48, .nhi = 48}},
    [PG_SFX1] = {{.name = "SHAPE", .kind = KN_SFXF, .fmt = F_SHAPE, .after = KA_SFX, .arg = SFXOFF(shape), .hi = 2, .step = 0.05f, .nscale = 50,
                  .nhi = 100},
                 {.name = "TUNE", .kind = KN_SFXF, .fmt = F_ST, .after = KA_SFX, .arg = SFXOFF(tune), .lo = -24, .hi = 48, .step = 1, .nscale = 1,
                  .nlo = -24, .nhi = 48},
                 {.name = "NOISE", .kind = KN_SFXF, .fmt = F_X100, .after = KA_SFX, .arg = SFXOFF(noise), .hi = 1, .step = 0.02f, .nscale = 100,
                  .nhi = 100},
                 {.name = "CRACKLE", .kind = KN_SFXF, .fmt = F_X100, .after = KA_SFX, .arg = SFXOFF(crackle), .hi = 1, .step = 0.02f,
                  .nscale = 100, .nhi = 100}},
    [PG_SFX2] = {{.name = "WAVE", .kind = KN_SFXU8, .step_kind = KS_DIR, .fmt = F_LIST, .after = KA_SFX, .arg = SFXOFF(wave), .hi = JFX_NWAVE - 1,
                  .nscale = 1, .nhi = JFX_NWAVE - 1, .list = JFX_WAVE_S},
                 {.name = "RATE", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_F1, .after = KA_SFX, .arg = SFXOFF(rate), .lo = 0.1f, .hi = 30,
                  .step = 8, .nscale = 100, .nhi = 823},
                 {.name = "DEPTH", .kind = KN_SFXF, .fmt = F_ST1, .after = KA_SFX, .arg = SFXOFF(depth), .hi = 24, .step = 0.5f, .nscale = 2,
                  .nhi = 48},
                 {.name = "SWEEP", .kind = KN_SFXF, .fmt = F_ST, .after = KA_SFX, .arg = SFXOFF(sweep), .lo = -48, .hi = 48, .step = 1, .nscale = 1,
                  .nlo = -48, .nhi = 48}},
    [PG_SFX3] = {{.name = "CUT", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_HZ, .after = KA_SFX, .arg = SFXOFF(cut), .lo = 60, .hi = 9000,
                  .step = 12, .nscale = 100, .nhi = 723},
                 {.name = "REZ", .kind = KN_SFXF, .fmt = F_F1, .after = KA_SFX, .arg = SFXOFF(q), .lo = 0.5f, .hi = 10, .step = 0.1f, .nscale = 10,
                  .nlo = 5, .nhi = 100},
                 {.name = "DRIVE", .kind = KN_SFXF, .fmt = F_F1, .after = KA_SFX, .arg = SFXOFF(drive), .lo = 1, .hi = 10, .step = 0.1f,
                  .nscale = 10, .nlo = 10, .nhi = 100},
                 {.name = "TILT", .kind = KN_SFXF, .fmt = F_TILT, .after = KA_SFX, .arg = SFXOFF(tilt), .lo = -1, .hi = 1, .step = 0.05f,
                  .nscale = 100, .nlo = -100, .nhi = 100}},
    [PG_SFX4] = {{.name = "ATTACK", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_SFX, .arg = SFXOFF(att), .lo = 0.5f,
                  .hi = 2000, .step = 6, .nscale = 100, .nhi = 1197},
                 {.name = "RELEASE", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_SFX, .arg = SFXOFF(rel), .lo = 10, .hi = 4000,
                  .step = 8, .nscale = 100, .nhi = 864},
                 {.name = "F ENV", .kind = KN_SFXF, .fmt = F_OCT, .after = KA_SFX, .arg = SFXOFF(fenv), .hi = 6, .step = 0.1f, .nscale = 10,
                  .nhi = 60},
                 {.name = "F DECAY", .kind = KN_SFXF, .step_kind = KS_EXP, .fmt = F_MSR, .after = KA_SFX, .arg = SFXOFF(fdec), .lo = 10,
                  .hi = 3000, .step = 8, .nscale = 100, .nhi = 823}},
    [PG_SFX5] = {{.name = "THRESH", .kind = KN_F, .fmt = F_DBF, .p = VP(&sfx_comp.thr), .lo = -40, .hi = 0, .step = 1,
                  .nscale = 1, .nlo = -40, .nhi = 0},
                 {.name = "RATIO", .kind = KN_F, .fmt = F_RATIO, .p = VP(&sfx_comp.ratio), .lo = 1, .hi = 20, .step = 0.5f,
                  .nscale = 2, .nlo = 2, .nhi = 40},
                 {.name = "ATTACK", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MS1, .p = VP(&sfx_comp.att), .lo = 0.1f,
                  .hi = 100, .step = 6, .nscale = 100, .nhi = 997},
                 {.name = "RELEASE", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_MSR, .p = VP(&sfx_comp.rel), .lo = 10,
                  .hi = 1000, .step = 8, .nscale = 100, .nhi = 664}},
    [PG_SFX6] = {{.name = "TIME", .kind = KN_CUSTOM, .fmt = F_SDLYT, .arg = KC_SDLYTIME, .nscale = 1, .nhi = FX_DL_N - 1},
                 K_PCT("REPEATS", KN_FX, FX_SDLY * 4 + 2, 0),
                 {.name = "TONE", .kind = KN_FX, .fmt = F_DLYTONE, .arg = FX_SDLY * 4 + 3, .hi = 127, .step = 2, .nscale = 1,
                  .nhi = 127},
                 K_PCT("MIX", KN_U8, 0, &sfx_dmix)},
    [PG_MASTER] = {K_PCT("COMP", KN_MST, MS_COMP, 0),
                   {.name = "PUMP", .kind = KN_MST, .fmt = F_PUMP, .arg = MS_PUMP, .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
                   {.name = "RELEASE", .kind = KN_MST, .fmt = F_PUMPMS, .arg = MS_PUMP_REL, .hi = 127, .step = 2, .nscale = 1,
                    .nhi = 127},
                   {.name = "LEVEL", .kind = KN_MST, .fmt = F_LVL, .arg = MS_LEVEL, .hi = 127, .step = 2, .nscale = 1, .nhi = 127}},
    [PG_DUCK] = {{.name = "SC HPF", .kind = KN_MST, .fmt = F_SCHPF, .arg = MS_SC_HPF, .hi = 127, .step = 2, .nscale = 1,
                  .nhi = 127},
                 K_PCT("SNARE", KN_MST, MS_SNARE, 0),
                 {.name = "SPLIT", .kind = KN_MST, .fmt = F_SPLIT, .arg = MS_SPLIT, .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
                 {.name = "SOFTEN", .kind = KN_MST, .fmt = F_SOFT, .arg = MS_SOFT, .hi = 127, .step = 2, .nscale = 1, .nhi = 127}},
    [PG_TONE] = {{.name = "LOW", .kind = KN_MST, .fmt = F_EQ, .arg = MS_EQ_LO, .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
                 {.name = "MID", .kind = KN_MST, .fmt = F_EQ, .arg = MS_EQ_MID, .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
                 {.name = "HIGH", .kind = KN_MST, .fmt = F_EQ, .arg = MS_EQ_HI, .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
                 {.name = "TAPE", .kind = KN_CUSTOM, .fmt = F_TAPE, .arg = KC_TAPE, .nscale = 1, .nhi = 127}},
    [PG_DELAY] = {{.name = "TIME", .kind = KN_CUSTOM, .fmt = F_DLYT, .arg = KC_DLYTIME, .nscale = 1, .nhi = FX_DL_N - 1},
                  K_PCT("REPEATS", KN_FX, FX_DLY * 4 + 2, 0),
                  {.name = "TONE", .kind = KN_FX, .fmt = F_DLYTONE, .arg = FX_DLY * 4 + 3, .hi = 127, .step = 2, .nscale = 1,
                   .nhi = 127},
                  {.name = "WIDTH", .kind = KN_U8, .fmt = F_PCT, .after = KA_DLYW, .p = VP(&dly_width), .hi = 127, .step = 2,
                   .nscale = 1, .nhi = 127}},
    [PG_REVERB] = {K_FX4(FX_REV)},
    [PG_MOD] = {K_FX4(FX_MOD)},
    [PG_LFO] = {{.name = "ROUTE", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&lfo[0].to), .hi = LTO_NONE, .nscale = 1, .nhi = LTO_NONE,
                 .list = ROUTE_S},                /* BASS, BRK 1, BRK 2, DRUMS, PADS, NONE */
                {.name = "DEPTH", .kind = KN_F, .fmt = F_OCT, .p = VP(&lfo[0].oct), .hi = 6, .step = 0.1f, .nscale = 10, .nhi = 60},
                {.name = "CUT", .kind = KN_ROUTE, .step_kind = KS_EXP, .arg = 0, .lo = 40, .nscale = 100, .nhi = 781},
                {.name = "REZ", .kind = KN_ROUTE, .arg = 1, .nscale = 10, .nhi = 120}},
    [PG_ST1] = {K_STAGE(0)},
    [PG_ST2] = {K_STAGE(1)},
    [PG_ST3] = {K_STAGE(2)},
    [PG_GLO1] = {{.name = "CLOCK", .kind = KN_CUSTOM, .arg = KC_CLOCK, .fmt = F_LIST, .list = CLOCK_S, .nscale = 1, .nhi = 1},
                 {.name = "TEMPO", .kind = KN_CUSTOM, .arg = KC_TEMPO, .fmt = F_BPM, .nscale = 1, .nlo = 40, .nhi = 250},
                 {.name = "LOAD", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&slot_qi), .hi = 2, .nscale = 1,
                  .nhi = 2, .list = SLOTQ_S},    /* (LOAD: the bar line a preset slot loads at) */
                 {.name = "-", .fmt = F_LIST, .list = DASH_S}},
    [PG_GLO2] = {{.name = "FACTORY", .kind = KN_CUSTOM, .arg = KC_FACTORY, .fmt = F_LIST, .list = FACT_S, .nscale = 1, .nhi = 1},
                 {.name = "CPU", .kind = KN_CUSTOM, .arg = KC_CPU, .fmt = F_PCTN, .nscale = 1, .nhi = 100},
                 {.name = "XRUNS", .kind = KN_CUSTOM, .arg = KC_XRUNS, .fmt = F_N, .nscale = 1, .nhi = 100},
                 {.name = "CONFIRM", .kind = KN_CUSTOM, .arg = KC_CONFIRM, .fmt = F_LIST, .list = CONF_S, .nscale = 1, .nhi = 1}},
    [PG_LAYERV] = {{.name = "HPF", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_HPF, .p = VP(&l2_hpf),
                    .lo = 60, .hi = 4000, .step = 12, .nscale = 100, .nhi = 606},
                   {.name = "TIGHT", .kind = KN_I32, .fmt = F_PCTN, .p = VP(&l2_tight), .lo = 20, .hi = 100, .step = 5,
                    .nscale = 1, .nlo = 20, .nhi = 100},
                   {.name = "PITCH", .kind = KN_I32, .fmt = F_ST, .p = VP(&l2_pitch), .lo = -12, .hi = 12, .step = 1,
                    .nscale = 1, .nlo = -12, .nhi = 12},
                   {.name = "PAN", .kind = KN_I32, .fmt = F_PAN, .p = VP(&l2_pan), .lo = -100, .hi = 100, .step = 5,
                    .nscale = 1, .nlo = -100, .nhi = 100}},
    [PG_LAYER1] = {{.name = "FIT", .kind = KN_U8, .step_kind = KS_TOGGLE, .fmt = F_LIST, .p = VP(&l2_fit_slice), .hi = 1,
                    .nscale = 1, .nhi = 1, .list = FIT_S},
                   {.name = "BARS", .kind = KN_U8, .step_kind = KS_DIR, .fmt = F_LIST, .p = VP(&l2_bars_i), .hi = 2,
                    .nscale = 1, .nhi = 2, .list = BARS_S},
                   {.name = "NUDGE", .kind = KN_I32, .fmt = F_SMS, .p = VP(&l2_nudge_ms), .lo = -20, .hi = 20, .step = 1,
                    .nscale = 1, .nlo = -20, .nhi = 20},
                   {.name = "XFADE", .kind = KN_I32, .fmt = F_MS, .p = VP(&l2_xf_ms), .hi = 20, .step = 1,
                    .nscale = 1, .nhi = 20}},
};
static const knob_t KN_DLYLO[2] = {              /* SHIFT + TONE (K3) on DELAY / the SFX's delay: the low cut */
    {.name = "LOW CUT", .kind = KN_U8, .fmt = F_DLYLO, .after = KA_DLYLO, .p = VP(&dly_lo), .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
    {.name = "LOW CUT", .kind = KN_U8, .fmt = F_DLYLO, .after = KA_DLYLO, .p = VP(&sdly_lo), .hi = 127, .step = 2, .nscale = 1, .nhi = 127},
};
static int ctl(int p)                             /* a view works its first page's knobs, unless it has its own */
{
    return is_view(p) && SEC[PAGE[p].sec].n > 1 && KN[p][0].kind == KN_NONE ? p + 1 : p;
}
static uint8_t shift_held;                        /* (OCT- held: below) */
static const knob_t *page_knob(int i)             /* knob K(i + 1) of the page showing (SHIFT + TONE: the low cut) */
{
    int p = ctl(page);
    if (shift_held && i == 2 && (p == PG_DELAY || p == PG_SFX6))
        return &KN_DLYLO[p == PG_SFX6];
    return &KN[p][i];
}
static const knob_t KN_LFO_BREAK[2] = {           /* the drum filter's (KN_ROUTE on BRK1 / BRK2 / DRUMS) */
    {.name = "CUT", .kind = KN_F, .step_kind = KS_EXP, .fmt = F_HZ, .p = VP(&lfo[0].base), .lo = 40, .hi = 9000, .step = 12,
     .nscale = 100, .nhi = 781},
    {.name = "REZ", .kind = KN_F, .fmt = F_F1, .p = VP(&lfo[0].q), .hi = 12, .step = 0.2f, .nscale = 10, .nhi = 120},
};
static const knob_t KN_LFO_NONE[2] = {            /* ROUTE = NONE: no filter routed, K3/K4 disabled */
    {.name = "CUT", .fmt = F_LIST, .list = DASH_S},
    {.name = "REZ", .fmt = F_LIST, .list = DASH_S},
};
static const knob_t *kn_target(const knob_t *k)  /* where a knob's value is: itself, KN_MIX strip, or KN_ROUTE filter;
                                                   * the LFO pages' (LFO 1's in the tables) on the LFO edited */
{
    static knob_t lk;
    if (k->kind == KN_MIX)
        return &KN_MIX_TBL[k->arg >> 2][MIX_ORD[mix_win + (k->arg & 3u)]];
    if (k->kind == KN_ROUTE)
        k = LE->to >= LTO_NONE ? &KN_LFO_NONE[k->arg]
          : LE->to == LTO_BASS ? &KN[PG_BASS1][k->arg]
          : LE->to == LTO_PADS ? &KN[PG_PAD2][k->arg]
                               : &KN_LFO_BREAK[k->arg];
    if (lfo_cur && k->p && (const uint8_t *)k->p >= (const uint8_t *)&lfo[0] && (const uint8_t *)k->p < (const uint8_t *)&lfo[1]) {
        lk = *k;
        lk.p = (uint8_t *)k->p + ((const uint8_t *)LE - (const uint8_t *)&lfo[0]);
        return &lk;
    }
    return k;
}
static float kn_get(const knob_t *k)
{
    switch (k->kind) {
    case KN_I32: return (float)*(int32_t *)k->p;
    case KN_U8: return (float)*(uint8_t *)k->p;
    case KN_F: return *(float *)k->p;
    case KN_SNDF: return *(float *)((uint8_t *)edited() + k->arg);
    case KN_SNDU8: return (float)*((uint8_t *)edited() + k->arg);
    case KN_SFXF: return *(float *)((uint8_t *)sfx_edited() + k->arg);
    case KN_SFXU8: return (float)*((uint8_t *)sfx_edited() + k->arg);
    case KN_MST: return (float)master_get(MST, k->arg);
    case KN_FX: return (float)fx_kn[k->arg >> 2][k->arg & 3u];
    case KN_CUSTOM:
        if (k->arg == KC_DLYTIME) return (float)fx_delay_div(fx_kn[FX_DLY][0]);
        if (k->arg == KC_SDLYTIME) return (float)fx_delay_div(fx_kn[FX_SDLY][0]);
        if (k->arg == KC_TAPE) return master_get(MST, MS_CTYPE) != MC_OFF ? (float)master_get(MST, MS_CAMT) : 0.0f;
        if (k->arg == KC_TEMPO) return mc_is_internal() ? (float)int_bpm : mc_bpm();
        if (k->arg == KC_CLOCK) return mc_is_internal() ? 0.0f : 1.0f;
        if (k->arg == KC_FACTORY || k->arg == KC_CONFIRM) return (float)fact_arm;
        if (k->arg == KC_CPU) return (float)plat_cpu_pct();
        if (k->arg == KC_XRUNS) return (float)plat_xruns();
        if (k->arg == KC_BPSTEP) return (float)bp_st[bp_eb][bp_cur];
        if (k->arg == KC_BPBAR) return (float)bp_bar[bp_eb];
        if (k->arg == KC_SQSLICE) return (float)(sq_slice(sq_step()) + 1u);
        if (k->arg == KC_SQPITCH) return sq_part == P_BREAK ? (float)bp_st[bp_eb][sq_step()] : 0.0f;
        if (k->arg == KC_SQGATE) return (float)(7u - sq_gl(sq_step()) / 16u);
        if (k->arg == KC_SQLEVEL) return (float)(7u - sq_gl(sq_step()) % 16u);
        return 0.0f;
    default: return 0.0f;
    }
}
static uint8_t sel_fine, sel_used;                /* SEL held: fine knob steps (suppresses tap action on release) */
static void kn_custom_turn(int c, int32_t d)
{
    if (c == KC_TEMPO) {
        if (mc_is_internal()) tempo_set(int_bpm + d);
        else pop("SYNC", "TEMPO FROM DAW", 1300u);
    } else if (c == KC_CLOCK) {                   /* GLO's CLOCK: the internal clock or SYNC (a DAW's) */
        if ((d > 0) == mc_is_internal()) {
            mc_internal(d < 0, (float)int_bpm);
            pop(d < 0 ? "INTERNAL" : "SYNC", d < 0 ? "CLOCK" : "TO DAW", 1300u);
        }
    } else if (c == KC_FACTORY) {                 /* GLO's FACTORY: right arms, then CONFIRM turned resets */
        fact_arm = (uint8_t)(d > 0);
    } else if (c == KC_CONFIRM) {
        if (fact_arm)
            factory();
    } else if (c == KC_BPSTEP || c == KC_BPBAR) { /* the break's pitch: the steps held (or the one picked), the bar's */
        uint32_t k, m = bp_held ? bp_held : 1u << bp_cur;
        if (c == KC_BPBAR)
            bp_bar[bp_eb] = (int8_t)clamp(bp_bar[bp_eb] + d, -12, 12);
        else
            for (k = 0; k < 16u; k++)
                if (m >> k & 1u)
                    bp_st[bp_eb][k] = (int8_t)clamp(bp_st[bp_eb][k] + d, -12, 12);
        bp_sync();
    } else if (c == KC_SQSLICE) {                 /* STEPS: the slice the steps held (or the one picked) play */
        uint8_t *o = ped_kedit(part[sq_part].pat.now, part[sq_part].var.now);
        uint32_t k, m = sq_held ? sq_held : 1u << sq_cur;
        if (!o) {
            pop("EDITS FULL", "64 PATTERNS", 1600u);
            return;
        }
        for (k = 0; k < 16u; k++)
            if (m >> k & 1u)
                o[k] = (uint8_t)clamp((int32_t)o[k] + d, 0, 15);
        ped_changed();
    } else if (c == KC_SQPITCH) {                 /* STEPS: Break 1's pitch lane at the steps, in both its bars */
        uint32_t k, m = sq_held ? sq_held : 1u << sq_cur;
        if (sq_part != P_BREAK) {
            pop("PITCH", "BREAK 1 ONLY", 1300u);
            return;
        }
        for (k = 0; k < 16u; k++)
            if (m >> k & 1u)
                bp_st[0][k] = bp_st[1][k] = (int8_t)clamp(bp_st[bp_eb][k] + d, -12, 12);
        bp_sync();
    } else if (c == KC_SQGATE || c == KC_SQLEVEL) {   /* STEPS: the steps' gate (high nibble) or level (low): a cut */
        uint8_t *o = ped_gledit(part[sq_part].pat.now, part[sq_part].var.now);
        uint32_t k, m = sq_held ? sq_held : 1u << sq_cur, sh = c == KC_SQGATE ? 4u : 0u;
        if (!o) {
            pop("EDITS FULL", "64 PATTERNS", 1600u);
            return;
        }
        for (k = 0; k < 16u; k++)
            if (m >> k & 1u) {
                int32_t cut = clamp((int32_t)(o[k] >> sh & 7u) - d, 0, 7);
                o[k] = (uint8_t)((o[k] & ~(7u << sh)) | (uint32_t)cut << sh);
            }
        ped_changed();
    } else if (c == KC_DLYTIME || c == KC_SDLYTIME) {   /* a delay's time: a division a click */
        int sl = c == KC_DLYTIME ? FX_DLY : FX_SDLY;
        int32_t dv = clamp(fx_delay_div(fx_kn[sl][0]) + (d > 0 ? 1 : -1), 0, FX_DL_N - 1);
        fx_kn[sl][0] = (uint8_t)((dv * 128 + 64) / FX_DL_N);
        fx_set(fxslot_at(sl), fx_pick[sl], fx_kn[sl]);
    } else if (c == KC_TAPE) {                    /* TONE's K4: color amount (preserves TAPE or SAMPLER; 0 turns off) */
        int32_t ct = master_get(MST, MS_CTYPE);
        int32_t a = clamp((ct != MC_OFF ? master_get(MST, MS_CAMT) : 0) + 2 * d, 0, 127);
        if (a > 0) {
            master_set(MST, MS_CAMT, a);
            if (ct == MC_OFF)
                master_set(MST, MS_CTYPE, MC_TAPE);
        } else {
            master_set(MST, MS_CTYPE, MC_OFF);
        }
    }
}
static void kn_turn(const knob_t *k, int32_t d)
{
    k = kn_target(k);
    if (k->kind == KN_NONE)
        return;
    if (sel_fine)
        sel_used = 1;
    if (k->kind == KN_CUSTOM) {
        kn_custom_turn(k->arg, d);
        return;
    }
    if (k->kind == KN_F || k->kind == KN_SNDF || k->kind == KN_SFXF) {   /* (SEL held: fine, a tenth of a step; a quarter of a ratio's) */
        float *f = k->kind == KN_F ? (float *)k->p
                 : k->kind == KN_SNDF ? (float *)((uint8_t *)edited() + k->arg)
                                      : (float *)((uint8_t *)sfx_edited() + k->arg);
        *f = fclamp(k->step_kind == KS_EXP ? *f * fm_exp2f((float)d / (k->step * (sel_fine ? 4.0f : 1.0f)))
                                           : *f + k->step * (sel_fine ? 0.1f : 1.0f) * (float)d, k->lo, k->hi);
    } else {
        int32_t v = (int32_t)kn_get(k), st = sel_fine ? 1 : (int32_t)k->step;
        v = k->step_kind == KS_TOGGLE ? v ^ 1 : clamp(v + (k->step_kind == KS_DIR ? (d > 0 ? 1 : -1) : st * d),
                                                      (int32_t)k->lo, (int32_t)k->hi);
        switch (k->kind) {
        case KN_I32: *(int32_t *)k->p = v; break;
        case KN_U8: *(uint8_t *)k->p = (uint8_t)v; break;
        case KN_SNDU8: *((uint8_t *)edited() + k->arg) = (uint8_t)v; break;
        case KN_SFXU8: *((uint8_t *)sfx_edited() + k->arg) = (uint8_t)v; break;
        case KN_MST: master_set(MST, k->arg, v); break;
        case KN_FX:
            fx_kn[k->arg >> 2][k->arg & 3u] = (uint8_t)v;
            fx_set(fxslot_at(k->arg >> 2), fx_pick[k->arg >> 2], fx_kn[k->arg >> 2]);
            break;
        }
    }
    if (k->after == KA_BASS) bass_live(&bass, edited());
    else if (k->after == KA_SFX) sfx_dirty = 1;
    else if (k->after == KA_DLYW) fx_width(fxslot_at(FX_DLY), dly_width);
    else if (k->after == KA_DLYLO) fx_filter(fxslot_at(FX_DLY), dly_lo, 127), fx_filter(fxslot_at(FX_SDLY), sdly_lo, 127);
    else if (k->after == KA_LFOHAND) {
        int s;
        glfo_t *f = LE;
        f->pre = -1;
        for (s = 0; s < 3; s++)                   /* (a stage's RATE steps 1/32 <-> 4 BAR over the span values) */
            if (BASS_IS_THREE(f->c.l[s]))
                f->c.l[s] = f->c.l[s] == BASS_THREE ? BASS_4M : BASS_32N;
    }
    else if (k->after == KA_PAD) stab_pre = -1;
}
static int8_t act_k = -1;                         /* active callout: 0..3 = K1..K4, 4 = PRE, 5 = SEL tap, -1 = idle */
static uint32_t act_until;
static uint8_t ui_dirty = 1;
static void turn(int i, int32_t d)                /* knob K(i + 1), d clicks, on the page showing */
{
    const knob_t *k = page_knob(i);
    if (kn_target(k)->kind == KN_NONE)
        return;
    kn_turn(k, d);
    act_k = (int8_t)i;
    act_until = plat_ms() + 1200u;
    ui_dirty = 1;
}
/* Unified Left-Hand Triad:
 *   SELECT encoder    -> bidirectional 10-section navigator (never dead)
 *   ALGORITHM encoder -> subpages within the active section
 *   PRESETS encoder   -> immediately opens Scene Slots from any page; SEL+PRESET cycles in-place sound/mode/preset
 *   SEL button        -> hold = fine K1..K4 / SEL+PRESET sound; tap = flip 2-state focus (MIX 1-4/2-5, PITCH Bar 1/2,
 *                        LFO 1/2) or load SLOTS */
static const uint8_t SEL_RING[10] = {
    SC_MAIN, SC_BREAK, SC_LAYER, SC_BASS, SC_HITS, SC_PADS, SC_MIX, SC_FX, SC_LFO, SC_GLO
};
static void select_nav(int32_t d)
{
    int sc = page == PG_SLOTS ? sec_of(slot_back) : sec_of(page);
    int i, cur = 0;
    for (i = 0; i < 10; i++)
        if (SEL_RING[i] == (uint8_t)sc) { cur = i; break; }
    page = SEC[SEL_RING[(cur + (d > 0 ? 1 : 9)) % 10]].first;
}
static int preset_turn(int32_t d)                 /* returns 1 if handled in-place; 0 to pass to slot_input (HOME/SLOTS) */
{
    int sc = sec_of(page);
    if (page == PG_MAIN || page == PG_SLOTS)
        return 0;
    if (sc == SC_BASS && BAS->pat.now >= 0) {
        int32_t l = clamp(BAS->pat.now, 0, (int32_t)BASS_LINES - 1);
        int cur = bass_sound_idx(l);
        bass_snd_ov[l] = (int8_t)((cur + (d > 0 ? 1 : (int)BASS_SOUNDS - 1)) % (int)BASS_SOUNDS);
        bass_for_snd = -1;
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (sc == SC_PADS) {
        stab_sound((stab_pre < 0 ? 0 : stab_pre + (d > 0 ? 1 : STAB_SOUNDS - 1)) % STAB_SOUNDS);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (sc == SC_LFO) {
        lfo_preset(LE, (LE->pre < 0 ? 0 : LE->pre + (d > 0 ? 1 : 9)) % 10);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (page == PG_REVERB || page == PG_FXV) {
        int32_t m = (fx_pick[FX_REV] - FXT_REVERB + (d > 0 ? 1 : NRV - 1)) % NRV;
        fx_load(FX_REV, FXT_REVERB + m);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (page == PG_MOD) {
        int32_t k = 0;
        while (k < 2 && MOD_PICK[k] != fx_pick[FX_MOD]) k++;
        fx_load(FX_MOD, MOD_PICK[(k + (d > 0 ? 1 : 2)) % 3]);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (page == PG_MASTER || page == PG_DUCK) {
        int nxt = pump_next_by(master_get(MST, MS_PUMP_BY), d > 0 ? 1 : -1);
        master_set(MST, MS_PUMP_BY, nxt);
        pop("DUCK MODE", pump_mode_name(nxt), 1100u);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    if (page == PG_TONE) {
        int32_t ct = (master_get(MST, MS_CTYPE) + (d > 0 ? 1 : NMC - 1)) % NMC;
        if (ct != MC_OFF && master_get(MST, MS_CAMT) == 0)
            master_set(MST, MS_CAMT, 48);
        master_set(MST, MS_CTYPE, ct);
        act_k = 4; act_until = plat_ms() + 1200u; ui_dirty = 1;
        return 1;
    }
    return 0;
}
static void remote_apply(void)                    /* 0x55 (app_sysex), in the main loop */
{
    uint32_t w = remote_fx[0], a = remote_fx[1], v = remote_fx[2];
    if (!(w & 0x80u))
        return;
    remote_fx[0] = 0;
    w &= 0x7Fu;
    if (w == 0u && a < NPART * NFX) part[a / NFX].send[a % NFX] = (uint8_t)v;
    else if (w == 1u && a < NFX && v < NFXPICK) fx_load((int)a, (int)v);
    else if (w == 2u && a < 4u * NFX) {
        fx_kn[a / 4u][a % 4u] = (uint8_t)v;
        fx_set(fxslot_at((int)(a / 4u)), fx_pick[a / 4u], fx_kn[a / 4u]);
    } else if (w == 3u && a < NMS) master_set(MST, (int)a, a == MS_PUMP_BY ? pump_norm_by((int)v) : (int)v);
    else if (w == 4u && a < 3u * NLFO) {          /* the LFOs: a 0 route (0..4), 1 depth (tenths of an octave), 2 preset:
                                                   * LFO 1's; 3, 4, 5 the same of LFO 2's */
        glfo_t *f = &lfo[a / 3u];
        if (a % 3u == 0u) f->to = (uint8_t)clamp((int32_t)v, 0, LTO_NONE);
        if (a % 3u == 1u) f->oct = fclamp((float)v * 0.1f, 0.0f, 6.0f);
        if (a % 3u == 2u && v < 10u) lfo_preset(f, (int)v);
    }
}

static int key_part(void)                         /* whose the keys are on this page */
{
    int s = sec_of(page);
    return s == SC_STEPS ? sq_part : s == SC_BASS ? P_BASS : s == SC_HITS ? P_HITS : s == SC_PADS ? P_PADS : s == SC_LAYER ? P_BRK2 : P_BREAK;
}
static int sq_target(void)                        /* whose patterns SEQ would open here (-1: none) */
{
    int s = sec_of(page);
    return s == SC_MAIN || s == SC_BREAK ? P_BREAK : s == SC_LAYER ? P_BRK2 : s == SC_BASS || s == SC_HITS || s == SC_PADS
        || s == SC_STEPS ? key_part() : -1;
}
static int oct_part(void)                         /* whose octave OCT- / OCT+ move on this page (-1: none) */
{
    int s = sec_of(page);
    if (page == PG_BRKP)
        return -1;                                /* PG_BRKP handles OCT-/+ via bp_oct */
    return s == SC_BREAK ? P_BREAK : s == SC_BASS ? P_BASS : s == SC_PADS ? P_PADS : s == SC_HITS ? P_HITS : s == SC_LAYER ? P_BRK2 : -1;
}
static int oct_sign(int p) { int v = p == P_BREAK ? b1_pitch : p == P_BASS ? bass_oct : p == P_PADS ? pad_oct : p == P_HITS ? sfx_pitch : p == P_BRK2 ? l2_pitch : 0; return (v > 0) - (v < 0); }
static void oct_move(int p, int d)                /* d -1, +1; 0 back to none (both pressed) */
{
    char u[8], t[16];
    int32_t v;
    t[0] = 0;
    if (p == P_BREAK) {                           /* Break 1: whole-break PITCH by 12, clamped -12..+12 */
        v = b1_pitch = clamp(d ? b1_pitch + 12 * d : 0, -12, 12);
        s_text(v, u), cat(t, u), cat(t, " ST");
        pop("BREAK 1 PITCH", t, 1200u);
        return;
    }
    if (p == P_HITS) {                            /* (the SFX: PITCH by 12) */
        v = sfx_pitch = clamp(d ? sfx_pitch + 12 * d : 0, -24, 24);
        s_text(v, u), cat(t, u), cat(t, " ST");
        pop("SFX PITCH", t, 1200u);
        return;
    }
    if (p == P_BRK2) {                            /* Break 2: whole-break PITCH by 12, clamped -12..+12 */
        v = l2_pitch = clamp(d ? l2_pitch + 12 * d : 0, -12, 12);
        s_text(v, u), cat(t, u), cat(t, " ST");
        pop("BREAK 2 PITCH", t, 1200u);
        return;
    }
    if (p == P_BASS)
        v = bass_oct = (int8_t)clamp(d ? bass_oct + d : 0, -1, 1);
    else
        v = pad_oct = (int8_t)clamp(d ? pad_oct + d : 0, -2, 1);
    cat(t, "OCTAVE "), s_text(v, u), cat(t, u);
    pop(p == P_BASS ? "BASS" : "PADS", t, 1200u);
}
static void bp_oct(uint32_t down, uint32_t bt)    /* the PITCH page's OCT: -12 / +12 on the steps; both: 0; both
                                                   * held a second, no step held: the bar shown cleared */
{
    static uint32_t t_both;
    static uint8_t cleared;
    uint32_t k, m = bp_held ? bp_held : 1u << bp_cur, ob = 1u << B_OCTDN | 1u << B_OCTUP;
    char t[16], u[8];
    if ((bt & ob) != ob)
        t_both = 0, cleared = 0;
    if (down & ob) {
        int both = (bt & ob) == ob, d = both ? 0 : (down & (1u << B_OCTUP)) ? 12 : -12;
        if (both)
            t_both = plat_ms() | 1u;
        for (k = 0; k < 16u; k++)
            if (m >> k & 1u)
                bp_st[bp_eb][k] = (int8_t)(both ? 0 : clamp(bp_st[bp_eb][k] + d, -12, 12));
        bp_sync();
        t[0] = 0;
        if (bp_held && (bp_held & (bp_held - 1u)))
            cat(t, "STEPS");
        else
            cat(t, "STEP "), u_text(bp_cur + 1u, u), cat(t, u);
        u[0] = 0;
        s_text(bp_st[bp_eb][bp_held ? __builtin_ctz(bp_held) : bp_cur], u), cat(u, " ST");
        pop(t, u, 900u);
    }
    if (t_both && !cleared && !bp_held && plat_ms() - t_both >= 1000u) {
        cleared = 1;
        memset((void *)bp_st[bp_eb], 0, 16), bp_bar[bp_eb] = 0;
        bp_sync();
        pop(bp_eb ? "BAR 2" : "BAR 1", "CLEARED", 1300u);
    }
}
static int env_page(void)                         /* ENV: the envelope page of the part on screen (-1: none) */
{
    int s = sec_of(page);
    return s == SC_BREAK ? PG_BREAK : s == SC_BASS ? PG_BASS1 : s == SC_HITS ? PG_SFX4 : s == SC_PADS ? PG_PAD3 : s == SC_LAYER ? PG_LAYER1 : -1;
}
static uint8_t save_used;                         /* (SAVE held: a key stored, so its letting go does nothing more) */
static void slots_open(void)
{
    if (page != PG_SLOTS)
        slot_back = page, page = PG_SLOTS;
}
static void slot_input(uint32_t down, uint32_t bt, int32_t turn)   /* PRESET turned; SAVE */
{
    static uint32_t t0;
    static int held, opened, was;
    int now = (int)(bt >> B_SAVE & 1u);
    if (turn) {                                   /* PRESET: picks a slot (the page shows it), loads nothing */
        slot_cur = (slot_cur + (turn > 0 ? 1 : NSLOT - 1)) % NSLOT;
        slot_said[0] = 0;
        slots_open();
    }
    if (down & (1u << B_SAVE)) {                  /* SAVE: the slots' page (again: back) */
        held = 0, save_used = 0, t0 = plat_ms(), opened = page != PG_SLOTS;
        if (opened)
            slot_said[0] = 0;
        slots_open();
    }
    if (now && !held && !save_used && plat_ms() - t0 >= 1000u)   /* held a second, no key: the slot picked */
        held = 1, slot_save(slot_cur);
    if (was && !now && !held && !save_used && !opened)
        page = slot_back != PG_SLOTS ? slot_back : PG_MAIN;
    was = now;
}
static uint8_t home_from, map_up;                 /* HOME held: the controls of the page it came from, while held */
static uint32_t led_lit, led_dim;                 /* (the buttons lit and glowing: the tests') */
typedef struct { int8_t sole_k, part; uint8_t chorded; } key_row_t;
static key_row_t row_w = {-1, -1, 0}, row_b = {-1, -1, 0};
static uint8_t shift_held;
static void apply_row_set(int kp, int is_var, uint16_t m, int32_t focus_k)
{
    if (is_var) {
        sel_set_mask(&part[kp].var, m, 11, 1, focus_k);
    } else if (kp == P_BREAK) {
        brk_set_mask(m, focus_k);
    } else if (kp == P_BRK2) {
        brk2_set_mask(m, focus_k);
    } else {
        sel_set_mask(&part[kp].pat, m, 16, 0, focus_k);
        if (!part[kp].pat.set)                    /* (the last unset: silent at once, not at the bar line; SFX delay too) */
            part[kp].pat.rest = 1, sfx_cut |= kp == P_HITS;
    }
}
static void row_process(key_row_t *r, const uint8_t *km, int n, uint32_t keys, uint32_t prev, int shift, int kp, int is_var)
{
    uint32_t prev_m = 0, cur_m = 0, down_m, up_m, held;
    uint16_t cur_set = is_var ? part[kp].var.set : part[kp].pat.set;
    int k;
    for (k = 0; k < n; k++) {
        if ((prev >> km[k]) & 1u) prev_m |= 1u << k;
        if ((keys >> km[k]) & 1u) cur_m |= 1u << k;
    }
    if (r->sole_k >= 0 && r->part != kp)
        r->sole_k = -1, r->chorded = 0;
    down_m = cur_m & ~prev_m;
    up_m = prev_m & ~cur_m;
    held = prev_m;
    for (k = 0; k < n; k++) {
        uint16_t bit;
        if (!((down_m >> k) & 1u)) continue;
        bit = (uint16_t)(1u << k);
        if (shift) {                              /* OCT- held: add/remove toggle without resetting */
            cur_set ^= bit;
            r->sole_k = -1;
            r->chorded = 1;
        } else if (held) {                        /* chord / multi-hold: another key in this row is already held */
            cur_set |= bit;
            r->sole_k = -1;
            r->chorded = 1;
        } else if (cur_set == bit) {              /* tapped the sole active key: defer unset until clean release */
            r->sole_k = (int8_t)k;
            r->part = (int8_t)kp;
            r->chorded = 0;
            held |= bit;
            continue;
        } else {                                  /* single tap: replace any 0..N selection with singleton {k} */
            cur_set = bit;
            r->sole_k = -1;
            r->chorded = 0;
        }
        apply_row_set(kp, is_var, cur_set, k);
        ui_dirty = 1;
        held |= bit;
    }
    if (r->sole_k >= 0 && ((up_m >> r->sole_k) & 1u)) {
        if (!r->chorded && r->part == kp) {
            cur_set = is_var ? part[kp].var.set : part[kp].pat.set;
            if (cur_set == (uint16_t)(1u << r->sole_k)) {
                apply_row_set(kp, is_var, 0u, r->sole_k);
                ui_dirty = 1;
            }
        }
        r->sole_k = -1;
    }
    if (!cur_m)
        r->sole_k = -1, r->chorded = 0;
}
static void input(void)
{
    static const uint8_t WK[16] = PLAT_WHITE_KEYS, BK[11] = PLAT_BLACK_KEYS;
    static uint32_t prev, bprev;
    static uint8_t octdn_used;                    /* (OCT- held and a key tapped (SHIFT), or OCT+ too (both): no octave
                                                   *  down when it is let go) */
    uint32_t keys, k, lit = 0, btn = 0, live, dimk = 0, bt, down, up, ob = 1u << B_OCTDN | 1u << B_OCTUP;
    int32_t d;
    int sh, save_held;
    touch_poll();
    keys = touch_keys();
    bt = plat_buttons();
    down = bt & ~bprev;
    up = bprev & ~bt;
    bprev = bt;
    save_held = (int)(bt >> B_SAVE & 1u);
    sh = (int)((bt >> B_OCTDN) & 1u) && page != PG_BRKP;   /* OCT- held: SHIFT for the keys (the PITCH page: OCT its own) */
    if (sh != (int)shift_held)
        shift_held = (uint8_t)sh, ui_dirty = 1;
    if (down & (1u << B_OCTDN))
        octdn_used = 0;
    if (sh && (keys & ~prev))
        octdn_used = 1;
    bp_held = 0, sq_held = 0;
    if (page == PG_BRKP || page == PG_STEPS)
        for (k = 0; k < 16u; k++)
            (page == PG_BRKP ? &bp_held : &sq_held)[0] |= (uint16_t)((keys >> WK[k] & 1u) << k);
    if (save_held || page == PG_SLOTS || page == PG_BRKP || page == PG_STEPS) {   /* the white keys as the slots (SAVE held: store; the
                                                   * slots' page: load) or as the PITCH page's steps */
        row_w.sole_k = -1; row_w.chorded = 0;
        if (page != PG_STEPS || save_held)
            row_b.sole_k = -1, row_b.chorded = 0;
        for (k = 0; k < 16u; k++)
            if ((keys >> WK[k] & 1u) && !(prev >> WK[k] & 1u)) {
                if (save_held) {
                    if (k < (uint32_t)NSLOT)
                        save_used = 1, slots_open(), slot_save((int)k);
                } else if (page == PG_SLOTS) {
                    if (k < (uint32_t)NSLOT)
                        slot_go((int)k);
                } else if (page == PG_STEPS)
                    sq_cur = (uint8_t)k;
                else
                    bp_cur = (uint8_t)k;
                ui_dirty = 1;
            }
        if (page == PG_STEPS && !save_held)       /* (STEPS: the black keys still pick the variation to change) */
            row_process(&row_b, BK, 11, keys, prev, sh, sq_part, 1);
    } else if (sec_of(page) == SC_MIX) {                 /* MIX: white keys 1..5 mute strips 1..5 (MIX_ORD 1:1) */
        row_w.sole_k = -1; row_w.chorded = 0;
        row_b.sole_k = -1; row_b.chorded = 0;
        for (k = 0; k < (uint32_t)NPART; k++)
            if ((keys >> WK[k] & 1u) && !(prev >> WK[k] & 1u))
                part[MIX_ORD[k]].mute ^= 1u, ui_dirty = 1;
    } else {
        int kp = key_part();
        row_process(&row_w, WK, 16, keys, prev, sh, kp, 0);
        row_process(&row_b, BK, 11, keys, prev, sh, kp, 1);
    }
    keys_seen = keys;
    prev = keys;
    if (remote_break >= 0) {
        BRK->pat.set = (uint16_t)(1u << remote_break);   /* (the Mac's: this break alone set) */
        if (!mc_running())
            BRK->pat.rest = 0, choose((uint32_t)remote_break);
        remote_break = -1;
    }
    if (remote_brk2 >= 0) {
        BRK2->pat.set = (uint16_t)(1u << remote_brk2);   /* (SysEx 0x57: Break 2 slot select) */
        if (!mc_running())
            BRK2->pat.rest = 0, choose2((uint32_t)remote_brk2);
        remote_brk2 = -1;
    }
    brk_ahead();
    remote_apply();
    if (remote_hit >= 0) {                        /* (the Mac's: this SFX pattern alone set) */
        part[P_HITS].pat.set = (uint16_t)(1u << remote_hit);
        if (!mc_running())
            part[P_HITS].pat.now = remote_hit, part[P_HITS].pat.rest = 0;
        remote_hit = -1;
    }
    {   /* EDIT: the parts' sections round, each at its view; FX, LFO, GLO: their own (again: the main page); ALGO: the
         * pages within; HOME: back (held: the controls); SAVE: the slots; ENV: the part's envelope page; OCT: its octave */
        static uint32_t home_t0;
        uint8_t was = page;
        int32_t a = plat_enc(EN_ALGO), s = plat_enc(EN_SELECT), pr = plat_enc(EN_PRESET);
        int32_t slot_pr = pr;
        if (down & (1u << B_SEL))
            sel_used = 0;
        sel_fine = (uint8_t)(bt >> B_SEL & 1u);
        if (pr && sel_fine && preset_turn(pr))
            sel_used = 1, slot_pr = 0;
        slot_input(down, bt, slot_pr);
        if ((up & (1u << B_SEL)) && !sel_used) {  /* SEL tap: flip 2-state focus (MIX 1-4/2-5, PITCH bar, LFO 1/2) or load slot */
            if (sec_of(page) == SC_MIX) {
                mix_win ^= 1u;
                act_k = 5; act_until = plat_ms() + 900u; ui_dirty = 1;
            } else if (page == PG_BRKP) {
                bp_eb ^= 1u;
                act_k = 5; act_until = plat_ms() + 900u; ui_dirty = 1;
            } else if (page == PG_MASTER || page == PG_DUCK) {
                int nxt = pump_next_by(master_get(MST, MS_PUMP_BY), 1);
                master_set(MST, MS_PUMP_BY, nxt);
                pop("DUCK MODE", pump_mode_name(nxt), 1100u);
                act_k = 5; act_until = plat_ms() + 900u; ui_dirty = 1;
            } else if (sec_of(page) == SC_LFO) {  /* the LFO pages: LFO 1 / LFO 2 */
                lfo_cur ^= 1u;
                act_k = 5; act_until = plat_ms() + 900u; ui_dirty = 1;
            } else if (page == PG_SLOTS) {
                slot_go(slot_cur);
                ui_dirty = 1;
            }
        }
        if (down & (1u << B_EDIT)) {
            const sec_t *sc = &SEC[sec_of(page)];
            page = SEC[(sc->button == B_EDIT || sec_of(page) == SC_LAYER) ? sc->next : SC_BREAK].first;
        }
        {   /* the other sections' own buttons (FX, LFO, GLO): open it, or again back to the main page */
            int ss;
            for (ss = 1; ss < NSEC; ss++)
                if (SEC[ss].button != B_EDIT && SEC[ss].button != NB && (down & (1u << SEC[ss].button)))
                    page = sec_of(page) == ss ? PG_MAIN : SEC[ss].first;
        }
        if (down & (1u << B_ARP))                 /* ARP: direct 1-tap shortcut to BREAK 2 (again: HOME) */
            page = sec_of(page) == SC_LAYER ? PG_MAIN : PG_LAYERV;
        if (down & (1u << B_HOME))
            home_from = page, home_t0 = plat_ms(), page = PG_MAIN;
        map_up = (uint8_t)((bt >> B_HOME & 1u) && plat_ms() - home_t0 >= 450u);
        if ((down & (1u << B_ENV)) && env_page() >= 0)   /* ENV: the envelope page (again: the section's view) */
            page = (uint8_t)(page == env_page() ? SEC[sec_of(page)].first : env_page());
        if (oct_part() >= 0) {                    /* OCT+: up at once; OCT-: down when let go, unless it was held as
                                                   * SHIFT (a key tapped); both: back to none */
            if ((down & ob) && (bt & ob) == ob)
                oct_move(oct_part(), 0), octdn_used = 1;
            else if (down & (1u << B_OCTUP))
                oct_move(oct_part(), 1);
            else if ((up & (1u << B_OCTDN)) && !octdn_used)
                oct_move(oct_part(), -1);
        }
        if (page == PG_BRKP)
            bp_oct(down, bt);
        if (down & (1u << B_SEQ)) {               /* SEQ: the STEPS page on the part on screen (again: back) */
            int kp = sq_target();
            if (page == PG_STEPS)
                page = sq_from;
            else if (kp < 0)
                ;
            else if (kp != P_BREAK && kp != P_BRK2)
                pop("STEPS", "BREAKS FOR NOW", 1300u);
            else if (part[kp].pat.now < 0 || part[kp].pat.rest)
                pop("STEPS", "PICK A BREAK", 1300u);
            else
                sq_part = (uint8_t)kp, sq_from = page, page = PG_STEPS;
        }
        if (a && page == was && page != PG_MAIN) {   /* ALGO: the section's pages, round to its view */
            const sec_t *sc = &SEC[sec_of(page)];
            page = (uint8_t)(sc->first + (page - sc->first + (a > 0 ? 1 : sc->n - 1)) % sc->n);
        }
        if (s && page == was)                     /* SELECT: bidirectional 10-section ring */
            select_nav(s);
        if (page != PG_GLO2)                      /* (FACTORY armed: only while its page shows) */
            fact_arm = 0;
        if (down & (1u << B_PLAY)) {
            if (mc_is_internal())
                mc_int_run(!mc_running());
            else
                pop("SYNC", "THE DAW STARTS", 1300u);
        }
        if (page != was) {
            act_k = -1;
            row_w.sole_k = -1; row_w.chorded = 0;
            row_b.sole_k = -1; row_b.chorded = 0;
            ui_dirty = 1;
            lcd_fill(0, 0, 240, 240, C_BLACK);   /* (a page's gaps: nothing of the other left) */
        } else if (down) {
            ui_dirty = 1;
        }
    }
    if (bass.shift != (int8_t)(12 * bass_oct))    /* (BASS' OCT: taken at the next note; the pads' in the render) */
        bass.shift = (int8_t)(12 * bass_oct);
    if ((d = plat_enc(EN_K1)) != 0) turn(0, d);
    if ((d = plat_enc(EN_K2)) != 0) turn(1, d);
    if ((d = plat_enc(EN_K3)) != 0) turn(2, d);
    if ((d = plat_enc(EN_K4)) != 0) turn(3, d);
    if (page == PG_SLOTS) {                       /* the slots: lit holds settings; the one playing blinks, loading fast */
        int blink = (plat_ms() / 200u) & 1u, fast = (plat_ms() / 100u) & 1u;
        for (k = 0; k < (uint32_t)NSLOT; k++)
            if ((int)k == slot_load ? fast : (int)k == slot_now ? !blink : (slot_full >> k & 1u))
                lit |= 1u << WK[k];
    } else if (page == PG_BRKP) {                 /* PITCH: lit a step pitched; the one picked blinks; the one
                                                   * playing (in the bar shown) glows */
        int blink = (plat_ms() / 200u) & 1u;
        for (k = 0; k < 16u; k++)
            if (k == bp_cur ? !blink : bp_st[bp_eb][k] != 0)
                lit |= 1u << WK[k];
        if (shown_tick >= 0 && shown_phase >= 0.0f && ((shown_tick / 96) & 1) == bp_eb) {
            k = (uint32_t)(shown_phase * 16.0f) & 15u;
            dimk = 1u << WK[k] & ~lit;
        }
    } else if (page == PG_STEPS) {                /* STEPS: lit a step moved off its own slice; the one picked
                                                   * blinks; the one playing glows; the black keys as anywhere */
        int blink = (plat_ms() / 200u) & 1u;
        uint32_t mv = sq_moved();
        const part_t *kp = &part[sq_part];
        for (k = 0; k < 16u; k++)
            if (k == sq_cur ? !blink : (mv >> k & 1u))
                lit |= 1u << WK[k];
        for (k = 0; k < 11u; k++)
            if (kp->var.set >> k & 1u)
                lit |= 1u << BK[k];
        {
            float ph = sq_part == P_BRK2 ? shown_phase2 : shown_phase;
            if (shown_tick >= 0 && ph >= 0.0f) {
                k = (uint32_t)(ph * 16.0f) & 15u;
                dimk = 1u << WK[k] & ~lit;
            }
        }
    } else if (sec_of(page) == SC_MIX) {          /* MIX: white keys 1..5 lit while their strip is heard (dark: muted) */
        for (k = 0; k < (uint32_t)NPART; k++)
            if (!part[MIX_ORD[k]].mute)
                lit |= 1u << WK[k];
    } else {   /* the keys show what is set on this page, the one playing blinking: white the patterns, black the variations */
        const part_t *kp = &part[key_part()];
        {
            int blink = (plat_ms() / 200u) & 1u;
            for (k = 0; k < 16u; k++)
                if ((kp->pat.set >> k & 1u) && !(blink && !kp->pat.rest && kp->pat.now == (int32_t)k))
                    lit |= 1u << WK[k];
            for (k = 0; k < 11u; k++)
                if ((kp->var.set >> k & 1u) && !(blink && kp->var.now == (int32_t)k + 1))
                    lit |= 1u << BK[k];
        }
    }
    /* the buttons: only those that do something here glow; lit: the section's own, SAVE on the slots, PLAY (green)
     * while running, OCT- or OCT+ by the octave's sign. ARP: direct shortcut to LAYER. SEQ where it opens STEPS (lit
     * there). REC: dark */
    live = 1u << B_FX | 1u << B_LFO | 1u << B_EDIT | 1u << B_HOME | 1u << B_SAVE | 1u << B_GLO | 1u << B_ARP | 1u << B_PLAY;
    if (page != PG_MAIN && (page != PG_SLOTS || (slot_full >> slot_cur & 1u)))
        live |= 1u << B_SEL;
    if (sel_fine || (sec_of(page) == SC_MIX && mix_win) || (page == PG_BRKP && bp_eb) || (sec_of(page) == SC_LFO && lfo_cur))
        btn |= 1u << B_SEL;
    if (env_page() >= 0)
        live |= 1u << B_ENV;
    if (page == PG_BRKP)
        live |= 1u << B_OCTDN | 1u << B_OCTUP;
    if (page == PG_STEPS)
        btn |= 1u << B_SEQ;
    else if (sq_target() == P_BREAK || sq_target() == P_BRK2)
        live |= 1u << B_SEQ;
    if (oct_part() >= 0) {
        int sg = oct_sign(oct_part());
        live |= 1u << B_OCTDN | 1u << B_OCTUP;
        btn |= sg < 0 ? 1u << B_OCTDN : sg > 0 ? 1u << B_OCTUP : 0u;
    }
    if (page != PG_MAIN && SEC[sec_of(page)].button != NB)
        btn |= 1u << SEC[sec_of(page)].button;
    if (page == PG_SLOTS)
        btn |= 1u << B_SAVE;
    if (mc_running())
        btn |= 1u << B_PLAY;
    if (shift_held)
        btn |= 1u << B_OCTDN;
    led_lit = btn, led_dim = live & ~btn;
    {
        uint32_t play = 1u << B_PLAY, b = (btn & ~play) | (btn & play ? LED_PLAY_GREEN : 0u),
                 dm = (led_dim & ~play) | (led_dim & play ? LED_PLAY_GREEN : 0u);
        plat_lights(b, lit, dm, dimk, 2);
    }
}
void app_input_only(void) { input(); }


static void dly_text(int v, char *b);
static void say_state(void)                       /* the answer to 0x10 */
{
    char t[200], u[16];
#define SCAT(s) cat_n(t, sizeof t, (s))
    t[0] = 0; SCAT("break "); u_text((uint32_t)(BRK->pat.now + 1), u); SCAT(u); SCAT(" "); SCAT(BRK->pat.now >= 0 ? brk_name((uint32_t)BRK->pat.now) : "-");
    SCAT("  next "); u_text((uint32_t)(BRK->pat.next + 1), u); SCAT(u);
    SCAT("  var "); u_text((uint32_t)BRK->var.now, u); SCAT(u); SCAT(" "); SCAT(BRK->var.now > 0 ? pt_kvar_name(BRK->pat.now < 0 ? 0 : BRK->pat.now, BRK->var.now - 1) : "original");
    SCAT("  cpu "); u_text(brk_pct, u); SCAT(u); SCAT("% max "); u_text(brk_pct_max, u); SCAT(u); SCAT("%");
    wire_line(t);
    t[0] = 0; SCAT("xf "); u_text((uint32_t)xf_ms, u); SCAT(u); SCAT(fit_slice ? "  fit slice" : "  fit vari");
    SCAT("  bars "); SCAT(BARS_S[bars_i]); SCAT("  nudge "); s_text(nudge_ms, u); SCAT(u);
    wire_line(t);
    t[0] = 0; SCAT("layer ");
    if (BRK2->pat.rest || BRK2->pat.now < 0) SCAT("rest");
    else { u_text((uint32_t)(BRK2->pat.now + 1), u); SCAT(u); SCAT(" "); SCAT(brk_name((uint32_t)BRK2->pat.now)); }
    SCAT("  db "); s_text(BRK2->db, u); SCAT(u); SCAT("  hpf ");
    if (l2_hpf > 62.0f) { u_text((uint32_t)(l2_hpf + 0.5f), u); SCAT(u); } else SCAT("off");
    SCAT("  tight "); u_text((uint32_t)l2_tight, u); SCAT(u); SCAT("%  st "); s_text(l2_pitch, u); SCAT(u);
    wire_line(t);
    t[0] = 0; SCAT("bass "); SCAT(pt_bass_name(BAS->pat.now)); SCAT(" / ");
    SCAT(BASS_SOUND_NAME[bass_sound_idx(BAS->pat.now)]); SCAT("  var "); u_text((uint32_t)BAS->var.now, u); SCAT(u);
    SCAT("  db "); s_text(BAS->db, u); SCAT(u); SCAT("  cpu "); u_text(bass_pct, u); SCAT(u); SCAT("% max ");
    u_text(bass_pct_max, u); SCAT(u); SCAT("%  all "); u_text(plat_cpu_pct(), u); SCAT(u); SCAT("%");
    wire_line(t);
    t[0] = 0; SCAT("pads "); SCAT(part[P_PADS].pat.rest ? "rest" : pt_stab_name(part[P_PADS].pat.now));
    SCAT("  var "); u_text((uint32_t)part[P_PADS].var.now, u); SCAT(u);
    SCAT("  sound "); SCAT(stab_pre >= 0 ? STAB_SOUND_NAME[stab_pre] : "custom");
    SCAT("  cpu "); u_text(pads_pct, u); SCAT(u); SCAT("% max "); u_text(pads_pct_max, u); SCAT(u); SCAT("%");
    wire_line(t);
    t[0] = 0; SCAT("sfx "); SCAT(part[P_HITS].pat.rest ? "rest" : SFX_NAME[part[P_HITS].pat.now]);
    SCAT("  var "); u_text((uint32_t)part[P_HITS].var.now, u); SCAT(u);
    SCAT("  comp "); u_text((uint32_t)(sfx_comp.gr + 0.5f), u); SCAT(u); SCAT("dB");
    SCAT("  cpu "); u_text(sfx_pct, u); SCAT(u); SCAT("% max "); u_text(sfx_pct_max, u); SCAT(u); SCAT("%");
    wire_line(t);
    t[0] = 0; SCAT("fx dly "); dly_text(fx_kn[FX_DLY][0], u); SCAT(u); SCAT(" rev "); SCAT(fx_pick_name(fx_pick[FX_REV]));
    SCAT(" mod "); SCAT(fx_pick_name(fx_pick[FX_MOD])); SCAT("  sends");
    { int a, b; for (a = 0; a < NPART; a++) for (b = 0; b < NFX; b++) { SCAT(" "); u_text(part[a].send[b], u); SCAT(u); } }
    SCAT("  cpu "); u_text(fx_pct, u); SCAT(u); SCAT("% max "); u_text(fx_pct_max, u); SCAT(u); SCAT("%");
    wire_line(t);
    {   /* the keys held (white 1..16, black 1..11, as the panel sees them), the page, the cycles' held keys */
        static const uint8_t WK_[16] = PLAT_WHITE_KEYS, BK_[11] = PLAT_BLACK_KEYS;
        int k;
        t[0] = 0; SCAT("keys w");
        for (k = 0; k < 16; k++) if (keys_seen >> WK_[k] & 1u) { SCAT(" "); u_text((uint32_t)k + 1u, u); SCAT(u); }
        SCAT(" b");
        for (k = 0; k < 11; k++) if (keys_seen >> BK_[k] & 1u) { SCAT(" "); u_text((uint32_t)k + 1u, u); SCAT(u); }
        SCAT("  page "); u_text(page, u); SCAT(u);
        SCAT("  set "); u_text(BRK->pat.set, u); SCAT(u); SCAT("/"); u_text(BRK->var.set, u); SCAT(u);
        SCAT(" "); u_text(BAS->pat.set, u); SCAT(u); SCAT("/"); u_text(BAS->var.set, u); SCAT(u);
        SCAT("  mute "); u_text((uint32_t)(BRK->mute | BAS->mute << 1 | part[P_HITS].mute << 2 | part[P_PADS].mute << 3 | BRK2->mute << 4), u); SCAT(u);
        SCAT("  kept "); u_text((uint32_t)pre_saved, u); SCAT(u);
        SCAT("  xruns "); u_text(plat_xruns(), u); SCAT(u);
#if FM1B_CPU2
        SCAT(plat_cpu2_on() ? "  cpu2 on" : "  cpu2 off");
        SCAT(" gu "); u_text((uint32_t)plat_cpu2_gave_up(), u); SCAT(u);
        SCAT(" bad "); u_text(plat_cpu2_bad(), u); SCAT(u);
        SCAT(" stk "); u_text(plat_cpu2_stack(), u); SCAT(u);
#endif
        wire_line(t);
    }
    for (int li = 0; li < NLFO; li++) {
        const glfo_t *f = &lfo[li];
        t[0] = 0; SCAT(li ? "lfo2 " : "lfo "); SCAT(f->pre >= 0 ? LFO_PRE[f->pre].name : "custom"); SCAT(" to ");
        SCAT(ROUTE_S[f->to < NLTO ? f->to : 0u]); SCAT(" oct "); u_text((uint32_t)(f->oct * 10.0f + 0.5f), u); SCAT(u); SCAT("/10");
        wire_line(t);
    }
    t[0] = 0; SCAT(mc_is_internal() ? "int " : "sync "); SCAT(mc_running() ? "run" : "stop"); SCAT("  bpm "); u_text((uint32_t)(mc_bpm() * 10.0f + 0.5f), u);
    SCAT(u); SCAT("/10  tick "); s_text(shown_tick, u); SCAT(u); SCAT("  clocks "); u_text(mc_count(0), u); SCAT(u);
    SCAT("  fw "); SCAT(FW_VERSION);
    wire_line(t);
    wire_end();
#undef SCAT
}



static void dly_text(int v, char *b)              /* the delay's time: 1/8, 1/8D, 1/16T */
{
    int dv = fx_delay_div(v);
    char u[4];
    b[0] = 0; cat(b, "1/"); u_text(FX_DL_NOTE[dv], u); cat(b, u);
    if (FX_DL_MARK[dv]) { u[0] = FX_DL_MARK[dv]; u[1] = 0; cat(b, u); }
}
static float lvl_db(int v)                        /* the master's level: 0..100..127 -> dB (loom's level_lin) */
{
    float x = (float)v;
    return 20.0f * fm_log2f(x <= 100.0f ? x * x * 0.0001f + 1e-9f : 1.0f + (x - 100.0f) / 27.0f) * 0.30103f;
}

/* box i of the page showing: its name, its value, where it sits (num in lo..hi) */
static void kn_text(const knob_t *k, float v, char *val)   /* how a value reads */
{
    char u[16];
    val[0] = 0;
    switch (k->fmt) {
    case F_MS: u_text((uint32_t)v, val); cat(val, "ms"); break;
    case F_SMS: s_text((int32_t)v, val); cat(val, "ms"); break;
    case F_LIST: cat(val, k->list[(int32_t)v - k->lbase]); break;
    case F_HZ: hz_text(v, val); break;
    case F_HZS: if (v < 0.0f) { hz_text(-v, u); cat(val, "-"); cat(val, u); } else hz_text(v, val); break;
    case F_F1: f1_text(v, val); break;
    case F_MSR: u_text((uint32_t)(v + 0.5f), val); cat(val, "ms"); break;
    case F_X100: u_text((uint32_t)(v * 100.0f + 0.5f), val); break;
    case F_DB: db_text((int32_t)v, val); break;
    case F_PCT: pct_text((int32_t)v, val); break;
    case F_PUMP: if (v > 0.0f) { f1_text(24.0f * v / 127.0f, val); cat(val, "dB"); } else cat(val, "OFF"); break;
    case F_PUMPMS: u_text((uint32_t)(master_pump_ms((int)v) + 0.5f), val); cat(val, "ms"); break;
    case F_SCHPF: if (v > 0.0f) hz_text(master_sc_hz((int)v), val); else cat(val, "OFF"); break;
    case F_SPLIT: hz_text(master_split_hz((int)v), val); break;
    case F_SOFT: if (v > 0.0f) { f1_text(6.0f * v / 127.0f, val); cat(val, "dB"); } else cat(val, "OFF"); break;
    case F_LVL: if (v > 0.0f) { f1_text(lvl_db((int)v), val); cat(val, "dB"); } else cat(val, "OFF"); break;
    case F_EQ: f1_text((float)((int)v - 64) * (12.0f / 64.0f), u); if (v > 64.0f) cat(val, "+"); cat(val, u); cat(val, "dB"); break;
    case F_DLYT: dly_text(fx_kn[FX_DLY][0], val); break;
    case F_DLYTONE: hz_text(800.0f * fm_exp2f(v / 127.0f * 4.6f), val); break;
    case F_DLYLO: if (v < 1.0f) cat(val, "OFF"); else hz_text(dly_lo_hz((int)v), val); break;
    case F_TAPE: if (v > 0.0f) pct_text((int32_t)v, val); else cat(val, "OFF"); break;
    case F_OCT: if (v > 0.0f) { f1_text(v, val); cat(val, " OCT"); } else cat(val, "OFF"); break;
    case F_16: u_text((uint32_t)v, val); cat(val, "/16"); break;
    case F_ST: s_text((int32_t)v, val); cat(val, " ST"); break;
    case F_SYNC: if (v > 1.01f) { f1_text(v, val); cat(val, "X"); } else cat(val, "OFF"); break;
    case F_CT: u_text((uint32_t)(v + 0.5f), val); cat(val, " CT"); break;
    case F_NOTCH: if (v >= 100.0f) hz_text(v, val); else cat(val, "OFF"); break;
    case F_SHAPE:                                 /* TRI .. SAW .. PULSE, and between: "SAW 40" (40 % of the way on) */
        cat(val, v < 0.98f ? (v < 0.02f ? "TRI" : "TRI-SAW") : v <= 1.02f ? "SAW" : v < 1.98f ? "SAW-PLS" : "PULSE"); break;
    case F_ST1: f1_text(v, val); cat(val, " ST"); break;
    case F_TILT: s_text((int32_t)(v * 100.0f + (v < 0.0f ? -0.5f : 0.5f)), val); break;
    case F_DBF: s_text((int32_t)(v + (v < 0.0f ? -0.5f : 0.5f)), val); cat(val, "dB"); break;
    case F_RATIO: f1_text(v, val); cat(val, ":1"); break;
    case F_MS1: f1_text(v, val); cat(val, "ms"); break;
    case F_SDLYT: dly_text(fx_kn[FX_SDLY][0], val); break;
    case F_BPM: u_text((uint32_t)(v + 0.5f), val); break;
    case F_N: u_text((uint32_t)v, val); break;
    case F_PCTN: u_text((uint32_t)v, val); cat(val, "%"); break;
    case F_HPF: if (v > 62.0f) hz_text(v, val); else cat(val, "OFF"); break;
    case F_PAN:
        if ((int32_t)v == 0) cat(val, "C");
        else if ((int32_t)v < 0) { cat(val, "L"); u_text((uint32_t)(-(int32_t)v), u); cat(val, u); }
        else { cat(val, "R"); u_text((uint32_t)((int32_t)v), u); cat(val, u); }
        break;
    }
}
/* box i of the page showing: its name ("K1 CUT"), its value, where it sits (num in lo..hi) */
static void box(int i, char *name, char *val, int32_t *num, int32_t *lo, int32_t *hi)
{
    const knob_t *k = page_knob(i), *t = kn_target(k);
    float v = kn_get(t);
    char u[16];
    if (k->kind == KN_MIX || k->kind == KN_ROUTE)
        k = t;
    name[0] = 'K'; name[1] = (char)('1' + i); name[2] = ' '; name[3] = 0;
    if (k->name) cat(name, k->name);
    else { upper(fx_knob_name(fx_pick[k->arg >> 2], k->arg & 3), u); cat(name, u); }
    if (k->kind == KN_CUSTOM && k->arg == KC_TEMPO) {
        val[0] = 0;
        if (mc_is_internal()) u_text((uint32_t)int_bpm, val);
        else cat(val, "SYNC");
    } else {
        kn_text(t, v, val);
    }
    *lo = k->nlo, *hi = k->nhi;
    *num = (int32_t)(k->step_kind == KS_EXP ? fm_log2f(v / k->lo) * k->nscale : v * k->nscale);
}

/* ---- unified 4-zone high-contrast UI system (Z1 Header 0..25, Z2 Context/Ribbon 26..51/61, Z3 Stage 52..195, Z4 Dock 196..239) */
#define COL_BG       0x0000u
#define COL_SURF1    RGB(18, 22, 28)
#define COL_SURF2    RGB(32, 38, 48)
#define COL_GRID     RGB(36, 42, 52)
#define COL_BORDER   RGB(60, 68, 82)
#define COL_GRID_BAR RGB(100, 110, 126)
#define COL_TEXT_DIM RGB(132, 140, 152)
#define COL_TEXT_MID RGB(184, 192, 204)
#define COL_TEXT_HI  0xFFFFu
#define COL_BREAK    RGB(255, 184, 48)
#define COL_LAYER    RGB(196, 236, 64)
#define COL_BASS     RGB(56, 212, 255)
#define COL_SFX      RGB(255, 100, 80)
#define COL_PADS     RGB(192, 132, 255)
#define COL_FX       RGB(64, 236, 144)
#define COL_LFO      RGB(56, 224, 200)
#define COL_MASTER   RGB(220, 232, 248)
#define COL_ARM      RGB(255, 224, 48)
#define COL_CLIP     RGB(255, 64, 64)

static const uint16_t PART_COL[NPART] = {COL_BREAK, COL_BASS, COL_SFX, COL_PADS, COL_LAYER};
static const uint16_t LFO_ST_COL[3] = {COL_LFO, COL_SFX, COL_BREAK};

static uint16_t sec_color(int sc)
{
    switch (sc) {
    case SC_BREAK: return COL_BREAK;
    case SC_LAYER: return COL_LAYER;
    case SC_STEPS: return sq_part == P_BRK2 ? COL_LAYER : COL_BREAK;
    case SC_BASS:  return COL_BASS;
    case SC_HITS:  return COL_SFX;
    case SC_PADS:  return COL_PADS;
    case SC_FX:    return COL_FX;
    case SC_LFO:   return LE->to >= LTO_NONE ? COL_TEXT_MID : LE->to == LTO_BREAK ? COL_BREAK : LE->to == LTO_BRK2 ? COL_LAYER : LE->to == LTO_DRUMS ? COL_ARM : LE->to == LTO_PADS ? COL_PADS : COL_LFO;
    default:       return COL_MASTER;
    }
}

static int ui_streq(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static const char *short_lbl(const char *s)
{
    if (ui_streq(s, "RELEASE"))  return "REL";
    if (ui_streq(s, "REPEATS"))  return "REP";
    if (ui_streq(s, "SUSTAIN"))  return "SUS";
    if (ui_streq(s, "FEEDBACK")) return "FDBK";
    if (ui_streq(s, "RESTART"))  return "SYNC";
    if (ui_streq(s, "CRACKLE"))  return "CRKL";
    if (ui_streq(s, "F DECAY"))  return "FDEC";
    if (ui_streq(s, "ATTACK"))   return "ATK";
    if (ui_streq(s, "LENGTH"))   return "LEN";
    if (ui_streq(s, "THRESH"))   return "THR";
    if (ui_streq(s, "SMOOTH"))   return "SMTH";
    if (ui_streq(s, "MOTION"))   return "MOTN";
    return s;
}

static int knob_is_bipolar(int pg, int i, int32_t lo, int32_t hi)
{
    if (lo < 0 && hi > 0) return 1;
    if (pg == PG_TONE && i < 3) return 1;
    return 0;
}

static void draw_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t num, int32_t lo, int32_t hi,
                     int bipolar, uint16_t fill, uint16_t track)
{
    int32_t span = hi > lo ? hi - lo : 1;
    int32_t v = clamp(num, lo, hi);
    cv_rect(x, y, w, h, track);
    if (bipolar) {
        int32_t zero = (lo < 0 && hi > 0) ? 0 : (lo + hi) / 2;
        int32_t zx = x + (zero - lo) * w / span;
        int32_t vx = x + (v - lo) * w / span;
        int32_t bx0 = vx < zx ? vx : zx, bw = vx < zx ? zx - vx : vx - zx;
        if (bw < 2) bw = 2;
        cv_rect(bx0, y, bw, h, fill);
        cv_rect(zx, y > 0 ? y - 1 : 0, 2, h + 2, COL_TEXT_HI);
    } else {
        int32_t bw = (v - lo) * w / span;
        if (bw < 2 && v > lo) bw = 2;
        if (bw > 0) cv_rect(x, y, bw, h, fill);
    }
}

static void draw_playhead(int32_t x, int32_t y, int32_t h)
{
    cv_rect(x - 2, y, 5, h, COL_BG);
    cv_rect(x - 1, y, 3, h, COL_TEXT_HI);
}

static void vline(int32_t x, int32_t y0, int32_t y1, uint16_t c)
{
    if (y1 < y0) { int32_t t = y0; y0 = y1; y1 = t; }
    cv_rect(x - 1, y0 - 1, 3, y1 - y0 + 3, c);
}
static void trace(int32_t x, int32_t y, int32_t *py, uint16_t c)
{
    vline(x, x ? *py : y, y, c);
    *py = y;
}

static float lp_db(float f, float fc, float q)
{
    float r = f / fm_maxf(fc, 20.0f), a = 1.0f - r * r, b = r / fm_maxf(q, 0.5f);
    return -3.0103f * fm_log2f(a * a + b * b + 1e-9f);
}
static float bp_db(float f, float fc, float q)
{
    float r = f / fm_maxf(fc, 20.0f), a = 1.0f - r * r, b = r / fm_maxf(q, 0.5f);
    return 3.0103f * fm_log2f((b * b) / (a * a + b * b + 1e-9f) + 1e-9f);
}
static void draw_freq_grid(int32_t x0, int32_t w, int32_t h, int32_t y0db)
{
    static const float FQ[3] = {100.0f, 1000.0f, 10000.0f};
    static const char *const FL[3] = {"100", "1K", "10K"};
    int k;
    for (k = 0; k < 3; k++) {
        int32_t lx = x0 + (int32_t)(fm_log2f(FQ[k] * (1.0f / 30.0f)) * (1.0f / 9.228819f) * (float)w);
        cv_rect(lx, 0, 1, h, COL_GRID);
        cv_text(lx + 2, h - 13, &FONT_T, FL[k], COL_TEXT_DIM);
    }
    if (y0db >= 0 && y0db < h)
        cv_rect(x0, y0db, w, 1, COL_GRID_BAR);
}

/* the waveform: each column's lowest and highest sample, from the break playing (worked out when it changes) */
static int8_t wv_lo[240] PLAT_POOL, wv_hi[240] PLAT_POOL;
static uint8_t wv_buf;
static void wave_peaks(void)
{
    uint32_t x, i, N;
    const brkbuf_t *bb = &BBUF[play_b];
    if (BRK->pat.now < 0)
        return;
    N = brk_len((uint32_t)BRK->pat.now);
    for (x = 0; x < 240u; x++) {
        int32_t lo = 0, hi = 0;
        for (i = x * N / 240u; i < (x + 1u) * N / 240u; i++) {
            int32_t v = ulaw[bget(bb, i)];
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
        wv_lo[x] = (int8_t)(lo >> 8);
        wv_hi[x] = (int8_t)(hi >> 8);
    }
    wv_for = BRK->pat.now;
    wv_buf = play_b;
}
static int8_t wv2_lo[240] PLAT_POOL, wv2_hi[240] PLAT_POOL;
static uint8_t wv2_buf;
static void wave_peaks2(void)
{
    uint32_t x, i, N;
    const brkbuf_t *bb = &BBUF[play_b2];
    if (BRK2->pat.now < 0)
        return;
    N = brk_len((uint32_t)BRK2->pat.now);
    for (x = 0; x < 240u; x++) {
        int32_t lo = 0, hi = 0;
        for (i = x * N / 240u; i < (x + 1u) * N / 240u; i++) {
            int32_t v = ulaw[bget(bb, i)];
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
        }
        wv2_lo[x] = (int8_t)(lo >> 8);
        wv2_hi[x] = (int8_t)(hi >> 8);
    }
    wv2_for = BRK2->pat.now;
    wv2_buf = play_b2;
}

static const char *const NOTE_S[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static void note_text(int m, char *b) { char u[4]; b[0] = 0; cat(b, NOTE_S[m % 12]); u_text((uint32_t)(m / 12 - 1), u); cat(b, u); }

static float mt_shown[NMT + 2];
static float pk_hold[NPART];
static float fall(int k, float pk) { float v = pk > mt_shown[k] * 0.8f ? pk : mt_shown[k] * 0.8f; mt_shown[k] = v; return v; }
static float db_frac(float pk) { return (float)db48(pk) * (1.0f / 48.0f); }

/* ---- unified Z1 Header (0..25) + Z2 Context / Active-Turn Ribbon (26..61, always 62px so zero overlap with Z3 at y=62..195) */
static void draw_top_band(const char *title, int pg_idx, int pg_n, const char *hdr_r,
                          const char *ctx_l, const char *ctx_r, uint16_t accent, int show_mix_lr, int allow_act)
{
    int active = allow_act && act_k >= 0 && plat_ms() < act_until;
    int32_t i, px0;
    cv_begin(240, 62, COL_BG);
    /* Z1 Header: y = 0..25 */
    cv_rect(0, 0, 240, 24, COL_SURF1);
    cv_rect(0, 24, 240, 2, accent);
    px0 = cv_text(8, 4, &FONT_B, title, COL_TEXT_HI) + 6;
    for (i = 0; i < pg_n; i++) {
        int32_t pw = i == 0 ? 7 : 5;
        cv_rect(px0, 9, pw, 6, i == pg_idx ? accent : COL_BORDER);
        px0 += pw + 3;
    }
    if (show_mix_lr) {
        float ml = db_frac(fall(MT_L, mt_pk[MT_L])), mr = db_frac(fall(MT_R, mt_pk[MT_R]));
        int32_t wl = (int32_t)(ml * 76.0f), wr = (int32_t)(mr * 76.0f);
        cv_rect(156, 5, 76, 5, COL_SURF2);
        if (wl > 0) cv_rect(156, 5, wl, 5, ml > 0.94f ? COL_CLIP : COL_FX);
        cv_rect(156, 13, 76, 5, COL_SURF2);
        if (wr > 0) cv_rect(156, 13, wr, 5, mr > 0.94f ? COL_CLIP : COL_FX);
    } else if (hdr_r && hdr_r[0]) {
        int32_t rw = text_w(&FONT_B, hdr_r);
        if (232 - rw >= px0 + 4)
            cv_text(232 - rw, 4, &FONT_B, hdr_r, accent);
        else {
            rw = text_w(&FONT_XS, hdr_r);
            if (232 - rw >= px0 + 2)
                cv_text(232 - rw, 5, &FONT_XS, hdr_r, accent);
        }
    }
    /* Z2 Context or 32px Active-Turn Ribbon: y = 26..61 */
    if (active) {
        char nm[24], vl[24];
        int32_t num = 0, lo = 0, hi = 1;
        int bip = 0;
        const felucca_font_t *vf;
        cv_rect(0, 26, 240, 35, COL_SURF1);
        cv_rect(0, 61, 240, 1, accent);
        if (act_k < 4) {
            box(act_k, nm, vl, &num, &lo, &hi);
            bip = knob_is_bipolar(ctl(page), act_k, lo, hi);
        } else if (act_k == 4) {
            nm[0] = 0; cat(nm, "PRE");
            vl[0] = 0;
            if (sec_of(page) == SC_BASS) upper(BASS_SOUND_NAME[bass_sound_idx(BAS->pat.now)], vl);
            else if (sec_of(page) == SC_PADS) upper(stab_pre >= 0 ? STAB_SOUND_NAME[stab_pre] : "custom", vl);
            else if (sec_of(page) == SC_LFO) upper(LE->pre >= 0 ? LFO_PRE[LE->pre].name : "custom", vl);
            else if (page == PG_REVERB || page == PG_FXV) upper(fx_pick_name(fx_pick[FX_REV]), vl);
            else if (page == PG_MOD) upper(fx_pick_name(fx_pick[FX_MOD]), vl);
            else if (page == PG_TONE) upper(MC_NAME[master_get(MST, MS_CTYPE) % NMC], vl);
            num = 1; lo = 0; hi = 1;
        } else {
            nm[0] = 0; cat(nm, "SEL");
            vl[0] = 0;
            if (sec_of(page) == SC_MIX) cat(vl, mix_win ? "STRIP 2-5" : "STRIP 1-4");
            else if (page == PG_BRKP) cat(vl, bp_eb ? "BAR 2" : "BAR 1");
            else if (sec_of(page) == SC_LFO) cat(vl, lfo_cur ? "LFO 2" : "LFO 1");
            num = 1; lo = 0; hi = 1;
        }
        cv_text(8, 33, &FONT_B, nm, COL_TEXT_MID);
        vf = text_w(&FONT_L, vl) <= 136 ? &FONT_L : text_w(&FONT_M, vl) <= 146 ? &FONT_M : &FONT_B;
        cv_text(232 - text_w(vf, vl), vf == &FONT_L ? 25 : vf == &FONT_M ? 29 : 33, vf, vl, accent);
        if (act_k < 4)
            draw_bar(8, 55, 224, 4, num, lo, hi, bip, accent, COL_SURF2);
    } else {
        cv_rect(0, 61, 240, 1, COL_GRID);
        if (ctx_l && ctx_l[0]) {
            const felucca_font_t *lf = text_w(&FONT_B, ctx_l) <= 148 ? &FONT_B : &FONT_XS;
            cv_text(8, lf == &FONT_B ? 35 : 36, lf, ctx_l, COL_TEXT_HI);
        }
        if (shift_held) {
            int32_t sw = text_w(&FONT_B, "SHIFT +/-");
            cv_rect(226 - sw, 32, sw + 10, 22, COL_ARM);
            cv_text(231 - sw, 35, &FONT_B, "SHIFT +/-", COL_BG);
        } else if (ctx_r && ctx_r[0]) {
            const felucca_font_t *rf = text_w(&FONT_B, ctx_r) <= 104 ? &FONT_B : &FONT_XS;
            cv_text(232 - text_w(rf, ctx_r), rf == &FONT_B ? 35 : 36, rf, ctx_r, accent);
        }
    }
    cv_blit(0, 0);
}

/* ---- unified Z4 4-Knob Dock (y = 196..239, h = 44) */
static void draw_dock(uint16_t accent)
{
    int32_t k;
    int active = act_k >= 0 && act_k < 4 && plat_ms() < act_until;
    if (plat_ms() < msg_until) {
        const felucca_font_t *f = text_w(&FONT_B, msg[0]) + text_w(&FONT_B, msg[1]) <= 216 ? &FONT_B : &FONT_XS;
        cv_begin(240, 44, COL_SURF2);
        cv_rect(0, 0, 240, 2, accent);
        cv_text(10, (44 - (int32_t)f->h) / 2, f, msg[0], COL_TEXT_HI);
        cv_text(230 - text_w(f, msg[1]), (44 - (int32_t)f->h) / 2, f, msg[1], accent);
        cv_blit(0, 196);
        return;
    }
    cv_begin(240, 44, COL_SURF1);
    cv_rect(0, 0, 240, 1, COL_BORDER);
    for (k = 0; k < 4; k++) {
        char nm[24], vl[24];
        int32_t num, lo, hi, x = k * 60;
        int is_act = active && act_k == k;
        const char *sl;
        const felucca_font_t *vf;
        box(k, nm, vl, &num, &lo, &hi);
        sl = short_lbl(nm[0] == 'K' && nm[2] == ' ' ? nm + 3 : nm);
        if (is_act) {
            cv_rect(x, 1, 60, 43, COL_SURF2);
            cv_rect(x, 0, 60, 2, accent);
        }
        if (k)
            cv_rect(x, 4, 1, 36, COL_BG);
        cv_text(x + (60 - text_w(&FONT_XS, sl)) / 2, 2, &FONT_XS, sl, is_act ? COL_TEXT_HI : COL_TEXT_MID);
        vf = text_w(&FONT_B, vl) <= 56 ? &FONT_B : &FONT_XS;
        cv_text(x + (60 - text_w(vf, vl)) / 2, vf == &FONT_B ? 17 : 18, vf, vl, is_act ? accent : COL_TEXT_HI);
        draw_bar(x + 4, 35, 52, 6, num, lo, hi, knob_is_bipolar(ctl(page), k, lo, hi),
                 is_act ? accent : COL_TEXT_MID, COL_BG);
    }
    cv_blit(0, 196);
}

/* ---- shared visualizer helpers (Z3 Stage = 240x144 at y = 52..195) */
static void chord_text(const stab_ev_t *e, char *t)
{
    static const char *const R[12] = {"F", "F#", "G", "AB", "A", "BB", "B", "C", "DB", "D", "EB", "E"};
    t[0] = 0; cat(t, R[((e->root % 12) + 12) % 12]); cat(t, " "); cat(t, stab_chord_at(e->chord)->name);
}

static void draw_comp_curve(int32_t x0, int32_t w, int32_t h, float thr, float slope, float knee,
                            float mk, float gr_db, uint16_t curve_col)
{
    int32_t x, py = 0, gw = w - 16;
    cv_rect(x0, 4, gw, h - 8, COL_SURF1);
    for (x = 0; x < gw; x += 4)
        cv_rect(x0 + x, h - 6 - x * (h - 12) / gw, 2, 2, COL_BORDER);
    for (x = 0; x < gw; x++) {
        float in = -48.0f + (float)x * 48.0f / (float)(gw - 1);
        float over = in - thr, hh = 0.5f * knee, red = 0.0f, o;
        int32_t y;
        if (knee > 0.0f && over > -hh && over < hh)
            red = slope * (over + hh) * (over + hh) / (2.0f * knee);
        else if (over > 0.0f)
            red = over * slope;
        o = in + mk - red;
        y = h - 6 - (int32_t)(fclamp((o + 48.0f) * (float)(h - 12) * (1.0f / 48.0f), 0.0f, (float)(h - 12)));
        if (x == 0) py = y;
        vline(x0 + x, py, y, curve_col);
        py = y;
    }
    x = x0 + (int32_t)((thr + 48.0f) * (float)(gw - 1) * (1.0f / 48.0f));
    if (x > x0 && x < x0 + gw)
        cv_rect(x, 4, 1, h - 8, COL_GRID_BAR);
    {
        int32_t gy = (int32_t)fclamp(gr_db * (float)(h - 8) * (1.0f / 20.0f), 0.0f, (float)(h - 8));
        cv_rect(x0 + gw + 4, 4, 10, h - 8, COL_SURF2);
        if (gy > 0)
            cv_rect(x0 + gw + 4, 4, 10, gy, COL_SFX);
    }
}

static void draw_delay_taps(int slot, float mix1, int width127, int stereo, uint16_t accent)
{
    float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
    float fb = (float)fx_kn[slot][2] * (0.94f / 127.0f), a = 1.0f;
    float tone = (float)fx_kn[slot][3] * (1.0f / 127.0f);
    float wf = (float)width127 * (1.0f / 127.0f);
    int dv = fx_delay_div(fx_kn[slot][0]);
    float beat_s = 60.0f / bpm;
    float sec = 240.0f / bpm / (float)FX_DL_NOTE[dv]
              * (FX_DL_MARK[dv] == 'T' ? (2.0f / 3.0f) : FX_DL_MARK[dv] == 'D' ? 1.5f : 1.0f);
    int32_t k, b, w = stereo ? 226 : 236, mid = stereo ? 67 : 128;
    float px_s = 112.0f;                          /* ~2.0 seconds across */
    for (b = 0; (float)b * beat_s * px_s < (float)w; b++)
        cv_rect((int32_t)((float)b * beat_s * px_s), 4, 1, 126, COL_GRID);
    if (stereo) {
        cv_rect(0, mid, w, 1, COL_GRID_BAR);
        cv_text(9, 4, &FONT_T, "L", COL_TEXT_MID);
        cv_text(9, 118, &FONT_T, "R", COL_TEXT_MID);
        cv_rect(1, 10, 5, 114, COL_TEXT_HI);
    } else {
        cv_rect(1, 8, 6, 120, COL_TEXT_HI);
    }
    for (k = 1; k < 32; k++) {
        int32_t px = (int32_t)((float)k * sec * px_s);
        float dark;
        uint16_t col;
        a *= (k == 1 && !stereo) ? mix1 : fb;
        if (px >= w - 4 || a < 0.03f)
            break;
        dark = (1.0f - tone) * (float)k * 0.16f;
        col = dark < 0.35f ? accent : dark < 0.75f ? COL_BREAK : COL_GRID_BAR;
        if (stereo) {
            int odd = k & 1;
            float aL = a * (odd ? 1.0f : 1.0f - wf * 0.85f);
            float aR = a * (odd ? 1.0f - wf * 0.85f : 1.0f);
            int32_t hL = (int32_t)(aL * 56.0f), hR = (int32_t)(aR * 56.0f);
            if (hL > 1) cv_rect(px, mid - hL, 5, hL, col);
            if (hR > 1) cv_rect(px, mid + 1, 5, hR, col);
        } else {
            int32_t hh = (int32_t)(a * 116.0f);
            if (hh > 1) cv_rect(px, mid - hh, 5, hh, col);
        }
    }
    if (stereo) {
        int32_t rh = (int32_t)(db_frac(fall(MT_DLY, mt_pk[MT_DLY])) * 122.0f);
        cv_rect(231, 6, 6, 122, COL_SURF2);
        if (rh > 0) cv_rect(231, 128 - rh, 6, rh, accent);
    }
}

static void draw_lfo_curve(const lfo_cyc_t *lp, float pos, float w_val, int active_k,
                           int32_t x0, int32_t w, int32_t y0, int32_t h, int focus_st)
{
    int L[3], tot, k, x, y0p = -1;
    lens(lp, L);
    tot = L[0] + L[1] + L[2];
    if (focus_st >= 0 && focus_st < 3) {
        int sx0 = (focus_st == 0 ? 0 : focus_st == 1 ? L[0] : L[0] + L[1]) * w / tot;
        int sx1 = (focus_st == 0 ? L[0] : focus_st == 1 ? L[0] + L[1] : tot) * w / tot;
        cv_rect(x0 + sx0, y0, sx1 - sx0, h, COL_SURF1);
        cv_rect(x0 + sx0, y0, sx1 - sx0, 3, LFO_ST_COL[focus_st]);
    } else if (pos >= 0.0f) {
        int ak = active_k >= 0 && active_k < 3 ? active_k : 0;
        int sx0 = (ak == 0 ? 0 : ak == 1 ? L[0] : L[0] + L[1]) * w / tot;
        int sx1 = (ak == 0 ? L[0] : ak == 1 ? L[0] + L[1] : tot) * w / tot;
        cv_rect(x0 + sx0, y0, sx1 - sx0, 3, LFO_ST_COL[ak]);
    }
    if (tot > 16) {                               /* bar lines: every bar up to 4, every 4 to 32, every 8 beyond */
        int bt = tot <= 64 ? 16 : tot <= 512 ? 64 : 128, b;
        for (b = bt; b < tot; b += bt)
            cv_rect(x0 + b * w / tot, y0, 1, h, COL_GRID);
    }
    for (k = 0, x = 0; k < 2; k++) {
        x += L[k];
        cv_rect(x0 + x * w / tot, y0, 1, h, COL_BORDER);
    }
    for (x = 0; x < w; x++) {
        float q = (float)x * (float)tot / (float)w;
        int st = q < (float)L[0] ? 0 : q < (float)(L[0] + L[1]) ? 1 : 2;
        uint8_t rt = BASS_IS_RATE(lp->l[st]) ? lp->l[st] : BASS_4N;
        float lv = lfo_shape(lp->h[st], q * B_INV_PERIOD[rt], 1.0f);
        int32_t y = y0 + 6 + (int32_t)((1.0f - lv) * (float)(h - 12));
        uint16_t c = (focus_st < 0 || focus_st == st) ? LFO_ST_COL[st] : COL_GRID_BAR;
        if (y0p >= 0) {
            int32_t a = y0p < y ? y0p : y, b = y0p < y ? y : y0p;
            cv_rect(x0 + x, a, (focus_st < 0 || focus_st == st) ? 2 : 1, b - a + 2, c);
        }
        y0p = y;
    }
    if (pos >= 0.0f) {
        float q = pos - (float)tot * fm_floorf(pos / (float)tot);
        int32_t px = x0 + (int32_t)(q * (float)w / (float)tot);
        int32_t py = y0 + 6 + (int32_t)((1.0f - fclamp(w_val, 0.0f, 1.0f)) * (float)(h - 12));
        draw_playhead(px, y0 + 3, h - 3);
        cv_rect(px - 4, py - 4, 9, 9, COL_TEXT_HI);
    }
}

static void draw_break_stage(int timing_page)
{
    int32_t x, k, act_sl = shown_phase >= 0.0f ? (int32_t)(shown_phase * 16.0f) : -1;
    int32_t wy0 = 20, wh = timing_page ? 88 : 96, mid = wy0 + wh / 2;
    int muted = BRK->mute || BRK->pat.rest || BRK->db < -30;
    int32_t nudge_px = (!timing_page || fit_slice) ? 0 : nudge_ms * 2;
    float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
    float fill_r = 1.0f;
    if (wv_for != BRK->pat.now || wv_buf != play_b)
        wave_peaks();
    if (fit_slice && BRK->pat.now >= 0 && bpm > 1.0f) {
        float loop_s = (float)BARS_T[bars_i] * (60.0f / 24.0f) / bpm;
        fill_r = ((float)brk_len((uint32_t)BRK->pat.now) / BK_RATE) / loop_s;
    }
    cv_begin(240, 134, COL_BG);
    for (k = 0; k < 16; k++) {
        uint32_t ks = kslice((uint32_t)k);
        uint16_t sc = (k == act_sl && !muted) ? COL_TEXT_HI : (ks != (uint32_t)k ? COL_BREAK : COL_BORDER);
        cv_rect(k * 15 + 1, 4, 13, 10, muted ? COL_SURF2 : sc);
        if (!kjoins_prev((uint32_t)k))
            cv_rect(k * 15, 3, 2, 12, COL_SFX);
    }
    for (x = 0; x < 16; x++)
        cv_rect(x * 15, wy0, 1, wh, x % 4 ? COL_GRID : COL_BORDER);
    {
        int32_t tg_px = b1_tight * 15 / 100;
        for (x = 0; x < 240; x++) {
            int32_t sx = (x - nudge_px + 240) % 240;
            int32_t sl = sx / 15, in_sl = sx % 15;
            int32_t c = (int32_t)kslice((uint32_t)sl) * 15 + in_sl;
            int32_t lo, hi;
            int gated = !timing_page && b1_tight < 100 && in_sl >= tg_px;
            uint16_t wc;
            if (timing_page && fit_slice && fill_r < 0.98f && (float)in_sl > fill_r * 15.0f)
                continue;
            lo = wv_lo[c] * (wh / 2 - 2) / 128;
            hi = wv_hi[c] * (wh / 2 - 2) / 128;
            wc = (muted || gated) ? COL_BORDER : (sl == act_sl ? COL_TEXT_HI : COL_BREAK);
            cv_rect(x, mid - hi, 1, hi - lo + 1, wc);
        }
    }
    if (timing_page && xf_ms > 0) {
        int32_t xfw = xf_ms * 2;
        if (xfw > 40) xfw = 40;
        cv_rect(240 - xfw, wy0 + wh - 6, xfw, 6, COL_ARM);
    }
    if (!timing_page && lfo_shown_hz[0] > 0.0f) {   /* the LFOs' low-pass on Break 1, where it is now */
        float hz = lfo_shown_hz[0];
        int32_t ly = wy0 + wh - 4 - (int32_t)(fm_log2f(fclamp(hz, 40.0f, 16000.0f) * (1.0f / 40.0f)) * (1.0f / 8.643856f) * (float)(wh - 8));
        cv_rect(0, ly, 240, 2, COL_ARM);
    }
    if (shown_phase >= 0.0f && !muted)
        draw_playhead((int32_t)(shown_phase * 240.0f), wy0, wh);
    if (timing_page) {                            /* NUDGE ruler */
        int32_t nx = 120 + nudge_ms * 4;
        cv_rect(20, 120, 200, 2, COL_BORDER);
        cv_rect(120, 114, 2, 14, COL_TEXT_MID);
        cv_rect(nx - 4, 115, 9, 12, COL_BREAK);
    } else {                                      /* Bottom: stereo PAN indicator + live peak bar */
        int32_t lw = (int32_t)(db_frac(fall(MT_BRK, mt_pk[MT_BRK])) * 130.0f);
        int32_t px = 190 + b1_pan * 36 / 100;
        cv_rect(8, 122, 130, 6, COL_SURF2);
        if (lw > 0 && !muted) cv_rect(8, 122, lw, 6, COL_BREAK);
        cv_text(146, 119, &FONT_T, "L", COL_TEXT_DIM);
        cv_rect(154, 124, 72, 2, COL_BORDER);
        cv_rect(190, 120, 2, 10, COL_TEXT_MID);
        cv_rect(px - 3, 121, 7, 8, COL_BREAK);
        cv_text(228, 119, &FONT_T, "R", COL_TEXT_DIM);
        if (muted) {
            const char *st = BRK->mute ? "MUTED" : BRK->db < -30 ? "OFF" : "RESTING";
            cv_rect(76, mid - 12, 88, 24, COL_SURF2);
            cv_text(120 - text_w(&FONT_B, st) / 2, mid - 8, &FONT_B, st, COL_SFX);
        }
    }
    cv_blit(0, 62);
}

static void draw_layer_stage(int timing_page)
{
    int32_t x, k, act_sl = shown_phase2 >= 0.0f ? (int32_t)(shown_phase2 * 16.0f) : -1;
    int32_t wy0 = 20, wh = timing_page ? 88 : 96, mid = wy0 + wh / 2;
    int muted = BRK2->mute || BRK2->pat.rest || BRK2->db < -30 || BRK2->pat.now < 0;
    int32_t nudge_px = (!timing_page || l2_fit_slice) ? 0 : l2_nudge_ms * 2;
    float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
    float fill_r = 1.0f;
    if (BRK2->pat.now >= 0 && (wv2_for != BRK2->pat.now || wv2_buf != play_b2))
        wave_peaks2();
    if (l2_fit_slice && BRK2->pat.now >= 0 && bpm > 1.0f) {
        float loop_s = (float)BARS_T[l2_bars_i] * (60.0f / 24.0f) / bpm;
        fill_r = ((float)brk_len((uint32_t)BRK2->pat.now) / BK_RATE) / loop_s;
    }
    cv_begin(240, 134, COL_BG);
    for (k = 0; k < 16; k++) {
        uint32_t ks = kslice2((uint32_t)k);
        uint16_t sc = (k == act_sl && !muted) ? COL_TEXT_HI : (ks != (uint32_t)k ? COL_LAYER : COL_BORDER);
        cv_rect(k * 15 + 1, 4, 13, 10, muted ? COL_SURF2 : sc);
        if (!kjoins2_prev((uint32_t)k))
            cv_rect(k * 15, 3, 2, 12, COL_SFX);
    }
    for (x = 0; x < 16; x++)
        cv_rect(x * 15, wy0, 1, wh, x % 4 ? COL_GRID : COL_BORDER);
    if (BRK2->pat.now >= 0) {
        int32_t tg_px = l2_tight * 15 / 100;
        for (x = 0; x < 240; x++) {
            int32_t sx = (x - nudge_px + 240) % 240;
            int32_t sl = sx / 15, in_sl = sx % 15;
            int32_t c = (int32_t)kslice2((uint32_t)sl) * 15 + in_sl;
            int32_t lo, hi;
            int gated = !timing_page && l2_tight < 100 && in_sl >= tg_px;
            uint16_t wc;
            if (timing_page && l2_fit_slice && fill_r < 0.98f && (float)in_sl > fill_r * 15.0f)
                continue;
            lo = wv2_lo[c] * (wh / 2 - 2) / 128;
            hi = wv2_hi[c] * (wh / 2 - 2) / 128;
            wc = (muted || gated) ? COL_BORDER : (sl == act_sl ? COL_TEXT_HI : COL_LAYER);
            cv_rect(x, mid - hi, 1, hi - lo + 1, wc);
        }
    }
    if (timing_page && l2_xf_ms > 0) {
        int32_t xfw = l2_xf_ms * 2;
        if (xfw > 40) xfw = 40;
        cv_rect(240 - xfw, wy0 + wh - 6, xfw, 6, COL_ARM);
    }
    if (!timing_page && lfo_shown_hz[1] > 0.0f) {   /* ... and on Break 2 */
        float hz = lfo_shown_hz[1];
        int32_t ly = wy0 + wh - 4 - (int32_t)(fm_log2f(fclamp(hz, 40.0f, 16000.0f) * (1.0f / 40.0f)) * (1.0f / 8.643856f) * (float)(wh - 8));
        cv_rect(0, ly, 240, 2, COL_ARM);
    }
    if (shown_phase2 >= 0.0f && !muted)
        draw_playhead((int32_t)(shown_phase2 * 240.0f), wy0, wh);
    if (timing_page) {                            /* NUDGE ruler */
        int32_t nx = 120 + l2_nudge_ms * 4;
        cv_rect(20, 120, 200, 2, COL_BORDER);
        cv_rect(120, 114, 2, 14, COL_TEXT_MID);
        cv_rect(nx - 4, 115, 9, 12, COL_LAYER);
    } else {                                      /* Bottom: stereo PAN indicator + live peak bar */
        int32_t lw = (int32_t)(db_frac(fall(MT_BRK2, mt_pk[MT_BRK2])) * 130.0f);
        int32_t px = 190 + l2_pan * 36 / 100;
        cv_rect(8, 122, 130, 6, COL_SURF2);
        if (lw > 0 && !muted) cv_rect(8, 122, lw, 6, COL_LAYER);
        cv_text(146, 119, &FONT_T, "L", COL_TEXT_DIM);
        cv_rect(154, 124, 72, 2, COL_BORDER);
        cv_rect(190, 120, 2, 10, COL_TEXT_MID);
        cv_rect(px - 3, 121, 7, 8, COL_LAYER);
        cv_text(228, 119, &FONT_T, "R", COL_TEXT_DIM);
        if (muted) {
            const char *st = BRK2->mute ? "MUTED" : BRK2->pat.rest ? "TAP KEY 1-16" : "OFF";
            int32_t bw = text_w(&FONT_B, st) + 20;
            cv_rect(120 - bw / 2, mid - 12, bw, 24, COL_SURF2);
            cv_text(120 - text_w(&FONT_B, st) / 2, mid - 8, &FONT_B, st, BRK2->mute ? COL_SFX : COL_LAYER);
        }
    }
    cv_blit(0, 62);
}

static void draw_bass_view(void)
{
    const bass_note_t *ns = pt_bass(BAS->pat.now, BAS->var.now);
    uint32_t n = pt_bass_n(BAS->pat.now, BAS->var.now), i;
    int32_t lo = 127, hi = 0, x, s16 = shown_tick >= 0 ? (shown_tick / 6) & 31 : -1, nh = 12;
    int muted = BAS->mute || BAS->pat.rest || BAS->db < -30;
    char u[8];
    cv_begin(240, 134, COL_BG);
    /* live modulated filter strip (y = 3..12) */
    {
        float cut = fclamp(edited()->cut, 40.0f, 9000.0f);
        float live = fclamp(bass.shown_cut > 10.0f ? bass.shown_cut : cut, 40.0f, 16000.0f);
        int32_t bx = 8 + (int32_t)(fm_log2f(cut * (1.0f / 40.0f)) * (1.0f / 8.643856f) * 224.0f);
        int32_t lx = (int32_t)(fm_log2f(live * (1.0f / 40.0f)) * (1.0f / 8.643856f) * 224.0f);
        cv_rect(8, 3, 224, 9, COL_SURF1);
        if (lx > 0 && !muted) cv_rect(8, 3, lx, 9, COL_BASS);
        cv_rect(bx, 1, 2, 13, COL_TEXT_HI);
    }
    /* piano roll (x = 28..239, y = 17..131) */
    for (x = 0; x < 32; x += 4)
        cv_rect(28 + x * 212 / 32, 17, x % 16 ? 1 : 2, 114, x % 16 ? COL_GRID : COL_GRID_BAR);
    for (i = 0; i < n; i++) {
        lo = ns[i].note < lo ? ns[i].note : lo;
        hi = ns[i].note > hi ? ns[i].note : hi;
    }
    if (hi - lo < 12) { lo -= (12 - (hi - lo)) / 2; hi = lo + 12; }
    for (i = 0; i < n; i++) {
        int32_t x0 = 28 + ns[i].step * 212 / 32 + 1, w = ns[i].len * 212 / 32 - 2;
        int32_t yy = 21 + (hi - ns[i].note) * (106 - nh) / (hi - lo);
        int on = !muted && s16 >= ns[i].step && s16 < ns[i].step + ns[i].len;
        cv_rect(x0, yy, w < 3 ? 3 : w, nh, muted ? COL_BORDER : on ? COL_TEXT_HI : COL_BASS);
        if (on) cv_rect(x0, yy, w < 3 ? 3 : w, 2, COL_ARM);
    }
    note_text(hi, u); cv_text(2, 19, &FONT_T, u, COL_TEXT_MID);
    note_text((hi + lo) / 2, u); cv_text(2, 68, &FONT_T, u, COL_TEXT_DIM);
    note_text(lo, u); cv_text(2, 118, &FONT_T, u, COL_TEXT_MID);
    if (s16 >= 0)
        draw_playhead(28 + s16 * 212 / 32, 17, 114);
    if (muted) {
        const char *st = BAS->mute ? "MUTED" : BAS->db < -30 ? "OFF" : "RESTING";
        cv_rect(84, 62, 88, 24, COL_SURF2);
        cv_text(128 - text_w(&FONT_B, st) / 2, 66, &FONT_B, st, COL_SFX);
    }
    cv_blit(0, 62);
}

static void draw_bass_edit(void)
{
    const bass_sound_t *p = edited();
    int32_t x, y, py = 0;
    cv_begin(240, 134, COL_BG);
    if (page == PG_BASS1) {
        float top = fclamp(p->cut + p->eamt, 30.0f, 18000.0f);
        float live = fclamp(bass.shown_cut > 10.0f ? bass.shown_cut : p->cut, 30.0f, 18000.0f);
        float qv = p->ftype == BASS_BP ? fclamp(p->q, 0.5f, 12.0f) : fm_exp2f(p->q * (1.0f / 6.0206f));
        int k;
        draw_freq_grid(0, 240, 134, 44);
        /* bottom-left env decay inset (underneath the LP passband, clear of resonant peaks & 100 Hz label) */
        cv_rect(4, 78, 72, 36, COL_SURF1);
        cv_rect(4, 78, 72, 1, COL_BORDER);
        {
            float tau = p->edec * (46.0f / 1500.0f) + 6.0f;
            int neg = p->eamt < 0.0f;
            for (x = 0; x < 62; x += 2) {
                float v = fm_expf(-(float)x / tau);
                y = neg ? 83 + (int32_t)(v * 25.0f) : 110 - (int32_t)(v * 25.0f);
                if (x == 0) py = y;
                vline(7 + x, py, y, COL_BASS);
                py = y;
            }
            y = (int32_t)(fclamp(bass.fenv.v, 0.0f, 1.0f) * 26.0f);
            cv_rect(70, 110 - y, 4, y + 2, COL_TEXT_HI);
        }
        for (k = 0; k < 3; k++) {                 /* 0: env peak (gray), 1: base cut (white), 2: live (cyan on top) */
            float fc = k == 0 ? top : k == 1 ? p->cut : live;
            uint16_t c = k == 0 ? COL_GRID_BAR : k == 1 ? COL_TEXT_HI : COL_BASS;
            if (k == 2 && bass.amp.v < 0.01f)
                continue;
            for (x = 0; x < 240; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 239.0f));
                float db = fclamp(p->ftype == BASS_BP ? bp_db(f, fc, qv) : lp_db(f, fc, qv), -48.0f, 24.0f);
                y = clamp(44 - (int32_t)(db * 1.85f), 4, 130);
                if (x == 0) py = y;
                vline(x, py, y, c);
                py = y;
            }
        }
        {   /* base cutoff handle */
            int32_t cx = (int32_t)(fm_log2f(fclamp(p->cut, 30.0f, 18000.0f) * (1.0f / 30.0f)) * (239.0f / 9.228819f));
            float cdb = fclamp(p->ftype == BASS_BP ? bp_db(p->cut, p->cut, qv) : lp_db(p->cut, p->cut, qv), -48.0f, 24.0f);
            int32_t cy = clamp(44 - (int32_t)(cdb * 1.85f), 6, 126);
            cv_rect(cx - 4, cy - 4, 9, 9, COL_BASS);
        }
    } else {                                      /* PG_BASS2: Left glide (a note's pitch, from the one before) over the
                                                   * release (the amp's fall after the note), Right Drive + Sub waveshaper */
        float tg = p->glide * (124.0f / 500.0f) * 0.5f, tr = p->rel * (124.0f / 2000.0f);
        cv_rect(2, 6, 144, 58, COL_SURF1);
        cv_rect(2, 70, 144, 58, COL_SURF1);
        cv_text(8, 10, &FONT_B, "GLIDE", COL_TEXT_DIM);
        cv_text(8, 74, &FONT_B, "RELEASE", COL_TEXT_DIM);
        for (x = 0; x < 136; x += 2) {            /* the glide: up from a note below; 0 ms a step */
            float v = x < 12 ? 0.0f : tg < 0.5f ? 1.0f : 1.0f - fm_expf(-(float)(x - 12) / tg);
            y = 58 - (int32_t)(v * 26.0f);
            if (x == 0) py = y;
            vline(6 + x, py, y, COL_BASS);
            py = y;
        }
        for (x = 0; x < 136; x += 2) {            /* the release: the level falling after the note */
            float v = x < 12 ? 1.0f : fm_expf(-(float)(x - 12) * 3.0f / fm_maxf(tr, 0.5f));
            y = 122 - (int32_t)(v * 26.0f);
            if (x == 0) py = y;
            vline(6 + x, py, y, COL_BASS);
            py = y;
        }
        cv_rect(149, 6, 1, 122, COL_BORDER);
        /* Right: Drive waveshaper + Sub sine */
        cv_rect(154, 67, 76, 1, COL_GRID_BAR);
        {
            float dk = fm_maxf(p->drive, 1.0f), inv = 1.0f / fm_tanhf(dk);
            for (x = 0; x < 76; x += 2) {
                float s = fm_sin_turns((float)x * (1.0f / 76.0f));
                float d = fm_tanhf(s * dk) * inv;
                y = 67 - (int32_t)(d * 48.0f);
                if (x == 0) py = y;
                vline(154 + x, py, y, COL_TEXT_HI);
                py = y;
            }
            if (p->sub > 0.01f) {
                for (x = 0; x < 76; x += 2) {
                    float s = fm_sin_turns((float)x * (1.0f / 76.0f)) * p->sub;
                    y = 67 - (int32_t)(s * 48.0f);
                    if (x == 0) py = y;
                    vline(154 + x, py, y, COL_BASS);
                    py = y;
                }
            }
        }
        {
            int32_t bh = (int32_t)(db_frac(fall(MT_BASS, mt_pk[MT_BASS])) * 122.0f);
            cv_rect(233, 6, 5, 122, COL_SURF2);
            if (bh > 0) cv_rect(233, 128 - bh, 5, bh, COL_BASS);
        }
    }
    cv_blit(0, 62);
}

static void draw_pads_view(void)
{
    const sel_t *ps = &part[P_PADS].pat;
    int32_t s16 = shown_tick >= 0 ? (shown_tick / 6) & 31 : -1, x, i, n = stab.nline, cur = -1;
    int muted = part[P_PADS].mute || ps->rest;
    char t[32];
    int8_t notes[STAB_MAXN];
    int nnotes = 0;
    cv_begin(240, 134, COL_BG);
    for (i = 0; i < n; i++)
        if (s16 >= stab_ev[i].step && s16 < stab_ev[i].step + (int32_t)stab_ev[i].len)
            cur = i;
    t[0] = 0;
    if (part[P_PADS].mute) cat(t, "MUTED");
    else if (ps->rest) cat(t, "RESTING");
    else if (n) {
        int32_t ei = cur >= 0 ? cur : stab.last_ev >= 0 && stab.last_ev < n ? stab.last_ev : 0;
        chord_text(&stab_ev[ei], t);
        stab_notes(&stab, &stab_ev[ei], notes);
        nnotes = stab_chord_at(stab_ev[ei].chord)->n;
    }
    {
        const felucca_font_t *cf = text_w(&FONT_L, t) <= 162 ? &FONT_L : &FONT_M;
        cv_text(8, cf == &FONT_L ? 2 : 7, cf, t, muted ? COL_TEXT_DIM : cur >= 0 ? COL_PADS : COL_TEXT_HI);
    }
    /* 3-voice polyphony stack (x = 174..232, y = 4..34) */
    for (i = 0; i < STAB_SLOTS; i++) {
        int32_t vw = muted ? 0 : (int32_t)(fclamp(stab.v[i].amp.v, 0.0f, 1.0f) * 58.0f);
        cv_rect(174, 4 + i * 10, 58, 7, COL_SURF2);
        if (vw > 0) cv_rect(174, 4 + i * 10, vw, 7, stab.v[i].gate ? COL_TEXT_HI : COL_PADS);
    }
    /* mini 2-octave chord voicing strip (y = 38..49) */
    for (i = 0; i < 24; i++) {
        int lit = 0, is_root = 0, j;
        if (!muted) {
            for (j = 0; j < nnotes; j++) {
                int rel = notes[j] - stab.key;
                while (rel < 0) rel += 12;
                if (rel % 24 == i) { lit = 1; if (j == 0) is_root = 1; }
            }
        }
        cv_rect(12 + i * 9, 38, 7, 10, lit ? (is_root ? COL_TEXT_HI : COL_PADS) : COL_SURF2);
    }
    /* 2-bar chord timeline (y = 52..132) */
    for (x = 0; x < 32; x += 4)
        cv_rect(x * 15 / 2, 52, x % 16 ? 1 : 2, 80, x % 16 ? COL_GRID : COL_GRID_BAR);
    for (i = 0; i < n && !ps->rest; i++) {
        const stab_ev_t *e = &stab_ev[i];
        int32_t x0 = e->step * 15 / 2 + 1, w = e->len * 15 / 2 - 2, hh = 20 + e->vel * 38 / 127;
        static const char *const R[12] = {"F", "F#", "G", "AB", "A", "BB", "B", "C", "DB", "D", "EB", "E"};
        cv_rect(x0, 132 - hh, w < 4 ? 4 : w, hh, part[P_PADS].mute ? COL_BORDER : i == cur ? COL_TEXT_HI : COL_PADS);
        if (i == cur && !part[P_PADS].mute) cv_rect(x0, 132 - hh, w < 4 ? 4 : w, 3, COL_ARM);
        if (w >= 14 || i == cur)
            cv_text(x0 + 1, 132 - hh - 13, &FONT_T, R[((e->root % 12) + 12) % 12], i == cur ? COL_TEXT_HI : COL_TEXT_MID);
    }
    if (s16 >= 0)
        draw_playhead(s16 * 15 / 2, 52, 80);
    cv_blit(0, 62);
}

static float osc_view(int w, float p)
{
    p -= fm_floorf(p);
    return w == 0 ? fm_sin_turns(p) : w == 1 ? 2.0f * p - 1.0f : (p < 0.5f ? 1.0f : -1.0f);
}
static uint16_t notch_hist[120] PLAT_POOL;
static uint32_t notch_w;
static void draw_pad_viz(void)
{
    const stab_sound_t *p = &stab.p;
    int32_t x, y, py = 0;
    cv_begin(240, 134, COL_BG);
    if (page == PG_PAD1) {
        int w1 = STAB_W[p->waves % STAB_NWAVES][0], w2 = STAB_W[p->waves % STAB_NWAVES][1];
        cv_rect(0, 67, 240, 1, COL_GRID_BAR);
        if (p->drift > 1.0f) {                    /* ghost detuned wave showing DRIFT */
            float sh = p->drift * 0.004f;
            for (x = 0; x < 240; x += 2) {
                float ph = (float)x * (1.0f / 120.0f) + sh, pm = ph * 2.0f;
                float ps = (pm - fm_floorf(pm)) * (p->sync > 1.01f ? p->sync : 1.0f);
                float v = (osc_view(w1, ph) + 0.7f * osc_view(w2, ps)) * 0.5f;
                y = 67 - (int32_t)(fclamp(v, -1.1f, 1.1f) * 54.0f);
                if (x == 0) py = y;
                vline(x, py, y, COL_BORDER);
                py = y;
            }
        }
        for (x = 0; x < 240; x++) {
            float ph = (float)x * (1.0f / 120.0f), pm = ph * 2.0f;
            float ps = (pm - fm_floorf(pm)) * (p->sync > 1.01f ? p->sync : 1.0f);
            float v = (osc_view(w1, ph) + 0.7f * osc_view(w2, ps) + p->sub * (ph * 0.5f - fm_floorf(ph * 0.5f) < 0.5f ? 1.0f : -1.0f)) * 0.5f;
            y = 67 - (int32_t)(fclamp(v, -1.1f, 1.1f) * 54.0f);
            trace(x, y, &py, COL_TEXT_HI);
        }
    } else if (page == PG_PAD2) {
        float top = p->cut * fm_exp2f(p->env), now = stab.shown_cut;
        int k;
        draw_freq_grid(0, 240, 134, 40);
        for (k = 0; k < 3; k++) {                 /* fixed Z-order: 0 peak (gray) -> 1 set (white) -> 2 live (orchid on top) */
            float fc = k == 0 ? fm_minf(top, 18000.0f) : k == 1 ? p->cut : now;
            uint16_t c = k == 0 ? COL_GRID_BAR : k == 1 ? COL_TEXT_HI : COL_PADS;
            if (k == 2 && (now <= 0.0f || stab.shown_amp < 0.01f))
                continue;
            for (x = 0; x < 240; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 239.0f));
                float db = fclamp(lp_db(f, fc, fclamp(p->q, 0.5f, 12.0f)), -48.0f, 24.0f);
                y = clamp(40 - (int32_t)(db * 1.85f), 4, 130);
                if (x == 0) py = y;
                vline(x, py, y, c);
                py = y;
            }
        }
    } else if (page == PG_PAD3) {
        float hold = 300.0f, tot = p->att + p->dec + hold + p->rel, sc = 224.0f / tot;
        int k;
        for (k = 0; k < 2; k++)
            for (x = 0; x < 226; x++) {           /* stops at x=226 so amp meter never overlaps release tail */
                float ms = (float)x / sc, v;
                if (k == 0)
                    v = ms < 2.0f ? ms * 0.5f : fm_expf(-(ms - 2.0f) / fm_maxf(p->fdec * 0.3f, 1.0f));
                else if (ms < p->att)
                    v = ms / fm_maxf(p->att, 1.0f);
                else if (ms < p->att + p->dec + hold)
                    v = p->sus + (1.0f - p->sus) * fm_expf(-(ms - p->att) / fm_maxf(p->dec * 0.3f, 1.0f));
                else {
                    float at = p->sus + (1.0f - p->sus) * fm_expf(-(p->dec + hold) / fm_maxf(p->dec * 0.3f, 1.0f));
                    v = at * fm_expf(-(ms - p->att - p->dec - hold) / fm_maxf(p->rel * 0.3f, 1.0f));
                }
                y = 128 - (int32_t)(v * 118.0f);
                trace(x, y, &py, k ? COL_TEXT_HI : COL_GRID_BAR);
            }
        cv_rect(231, 6, 7, 122, COL_SURF2);
        y = (int32_t)(fclamp(stab.shown_amp, 0.0f, 1.0f) * 120.0f);
        if (y > 0) cv_rect(231, 128 - y, 7, y, COL_PADS);
    } else if (page == PG_PAD5) {
        float cut = fclamp(p->cut, 30.0f, 9000.0f);
        int32_t k;
        for (x = 0; x < 240; x += 60)
            cv_rect(x, 0, 1, 134, COL_GRID);
#define LFO_Y(hz) clamp(128 - (int32_t)(fm_log2f(fclamp((hz), 40.0f, 16000.0f) * (1.0f / 40.0f)) * (122.0f / 8.643856f)), 6, 128)
        cv_rect(0, LFO_Y(cut), 240, 1, COL_GRID_BAR);
        for (x = 0; x < 240; x++) {
            float hz = cut * fm_exp2f(p->ldepth * 0.5f * stab_lfo_at(p->lwave, (float)x * (1.0f / 240.0f)));
            trace(x, LFO_Y(hz), &py, COL_TEXT_HI);
        }
        k = clamp((int32_t)(stab.shown_lph * 233.0f), 3, 233);
        y = LFO_Y(cut * fm_exp2f(p->ldepth * 0.5f * stab.shown_lfo));
#undef LFO_Y
        cv_rect(k - 4, y - 4, 8, 8, COL_PADS);
    } else {
        static uint32_t at;
        uint32_t i;
        if (plat_ms() - at >= 25u) {
            at = plat_ms();
            notch_hist[notch_w] = p->notch >= 100.0f ? (uint16_t)(stab.shown_notch + 0.5f) : 0u;
            notch_w = (notch_w + 1u) % 120u;
        }
        for (x = 0; x < 240; x += 30)
            cv_rect(x, 0, 1, 134, COL_GRID);
        for (i = 0; i < 120u; i++) {
            float hz = (float)notch_hist[(notch_w + i) % 120u];
            if (hz <= 0.0f) continue;
            y = clamp(128 - (int32_t)(fm_log2f(fclamp(hz, 40.0f, 16000.0f) * (1.0f / 40.0f)) * (122.0f / 8.643856f)), 6, 128);
            cv_rect((int32_t)i * 2, y - 2, 3, 5, i == 119u ? COL_PADS : COL_TEXT_HI);
        }
    }
    cv_blit(0, 62);
}

static float sfx_ev_ms(void)
{
    int32_t i = sfx.last_ev >= 0 && sfx.last_ev < sfx.nline ? sfx.last_ev : 0;
    float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
    return (sfx.nline ? (float)sfx_ev[i].len : 4.0f) * 15000.0f / bpm;
}

static void draw_sfx_view(void)
{
    const sel_t *ps = &part[P_HITS].pat;
    int32_t s16 = shown_tick >= 0 ? (shown_tick / 6) & 31 : -1, x, i, n = sfx.nline, cur = -1;
    int muted = part[P_HITS].mute || ps->rest;
    char u[24];
    cv_begin(240, 134, COL_BG);
    for (i = 0; i < n; i++)
        if (s16 >= sfx_ev[i].step && s16 < sfx_ev[i].step + (int32_t)sfx_ev[i].len)
            cur = i;
    if (part[P_HITS].mute) {
        cv_text(8, 8, &FONT_M, "MUTED", COL_TEXT_DIM);
    } else if (ps->rest) {
        cv_text(8, 4, &FONT_M, "RESTING", COL_TEXT_DIM);
        cv_text(8, 30, &FONT_T, "TAP WHITE KEY TO ARM", COL_TEXT_MID);
    } else {
        const felucca_font_t *sf;
        upper(SFX_NAME[ps->now], u);
        sf = text_w(&FONT_L, u) <= 170 ? &FONT_L : text_w(&FONT_M, u) <= 170 ? &FONT_M : &FONT_B;
        cv_text(8, sf == &FONT_L ? 2 : 8, sf, u, sfx.on ? COL_SFX : COL_TEXT_HI);
    }
    /* Right 3-bar mini cluster: Amp, Bipolar Pitch Sweep, Comp GR */
    {
        int32_t ah = muted ? 0 : (int32_t)(fclamp(sfx.shown_amp, 0.0f, 1.0f) * 40.0f);
        int32_t ph = muted ? 0 : (int32_t)(fclamp(sfx.shown_pitch * (1.0f / 24.0f), -1.0f, 1.0f) * 20.0f);
        int32_t gh = muted ? 0 : (int32_t)(fclamp(sfx_comp.gr * (1.0f / 20.0f), 0.0f, 1.0f) * 40.0f);
        cv_rect(182, 4, 12, 40, COL_SURF2);
        if (ah > 0) cv_rect(182, 44 - ah, 12, ah, COL_SFX);
        cv_rect(199, 4, 12, 40, COL_SURF2);
        cv_rect(199, 24, 12, 1, COL_GRID_BAR);
        if (ph > 0) cv_rect(199, 24 - ph, 12, ph, COL_TEXT_HI);
        else if (ph < 0) cv_rect(199, 25, 12, -ph, COL_TEXT_HI);
        cv_rect(216, 4, 12, 40, COL_SURF2);
        if (gh > 0) cv_rect(216, 4, 12, gh, COL_BREAK);
    }
    for (x = 0; x < 32; x += 4)
        cv_rect(x * 15 / 2, 52, x % 16 ? 1 : 2, 80, x % 16 ? COL_GRID : COL_GRID_BAR);
    for (i = 0; i < n && !ps->rest; i++) {
        const jfx_ev_t *e = &sfx_ev[i];
        int32_t x0 = e->step * 15 / 2 + 1, w = e->len * 15 / 2 - 2, hh = 20 + e->vel * 38 / 127;
        cv_rect(x0, 132 - hh, w < 4 ? 4 : w, hh, part[P_HITS].mute ? COL_BORDER : i == cur ? COL_TEXT_HI : COL_SFX);
        if (e->note && (w >= 14 || i == cur)) {
            s_text(e->note, u);
            cv_text(x0 + 1, 132 - hh - 13, &FONT_T, u, i == cur ? COL_TEXT_HI : COL_TEXT_MID);
        }
    }
    if (s16 >= 0)
        draw_playhead(s16 * 15 / 2, 52, 80);
    cv_blit(0, 62);
}

static void draw_sfx_viz(void)
{
    const jfx_sound_t *p = sfx_edited();
    int32_t x, y, py = 0;
    cv_begin(240, 134, COL_BG);
    if (page == PG_SFX1) {
        float sh = p->shape, wt = sh < 1.0f ? 1.0f - sh : 0.0f, ws = sh < 1.0f ? sh : 2.0f - sh, wp = sh > 1.0f ? sh - 1.0f : 0.0f;
        uint32_t r = 12345u;
        cv_rect(0, 67, 240, 1, COL_GRID_BAR);
        for (x = 0; x < 240; x++) {
            float ph = (float)x * (1.0f / 120.0f), q, v, nz;
            ph -= fm_floorf(ph);
            q = ph + 0.5f; if (q >= 1.0f) q -= 1.0f;
            v = wt * (4.0f * (q < 0.5f ? q : 1.0f - q) - 1.0f) + ws * (2.0f * ph - 1.0f) + wp * (ph < 0.5f ? 1.0f : -1.0f);
            r = r * 1664525u + 1013904223u;
            nz = (float)(int32_t)r * (1.0f / 2147483648.0f);
            v = v * (1.0f - p->noise) + nz * p->noise;
            trace(x, 67 - (int32_t)(fclamp(v, -1.1f, 1.1f) * 54.0f), &py, COL_TEXT_HI);
            if (p->crackle > 0.05f && ((r >> 16) & 255u) < (uint32_t)(p->crackle * 18.0f))
                cv_rect(x, 67 - (int32_t)(fclamp(v, -1.0f, 1.0f) * 54.0f) - 10, 2, 20, COL_BREAK);
        }
    } else if (page == PG_SFX2) {
        float ms = sfx_ev_ms(), lo = 0.0f, hi = 0.0f, v[240];
        uint32_t r = 777u;
        float held = 0.5f;
        int32_t lastc = -1;
        for (x = 0; x < 240; x++) {
            float tt = (float)x * (1.0f / 239.0f), lph = p->rate * tt * ms * 0.001f, w;
            int32_t cyc = (int32_t)lph;
            lph -= (float)cyc;
            if (p->wave == JFX_RAND) {
                if (cyc != lastc || x == 0) { r = r * 1664525u + 1013904223u + (uint32_t)cyc; held = (float)((r >> 8) & 0xFFFFu) * (1.0f / 65536.0f); lastc = cyc; }
                w = held;
            } else
                w = jfx_lfo_at(p->wave, lph);
            v[x] = jfx_sweep_at(p, tt, sfx.flip) + p->depth * w;
            lo = fm_minf(lo, v[x]); hi = fm_maxf(hi, v[x]);
        }
        if (hi - lo < 12.0f) { float c = (hi + lo) * 0.5f; lo = c - 6.0f; hi = c + 6.0f; }
        for (y = (int32_t)fm_floorf(lo * (1.0f / 12.0f)) * 12; (float)y <= hi; y += 12) {
            int32_t yy = 126 - (int32_t)(((float)y - lo) / (hi - lo) * 116.0f);
            if (yy >= 4 && yy < 130) cv_rect(0, yy, 240, 1, y == 0 ? COL_GRID_BAR : COL_GRID);
        }
        for (x = 0; x < 240; x++)
            trace(x, clamp(126 - (int32_t)((v[x] - lo) / (hi - lo) * 116.0f), 6, 128), &py, COL_TEXT_HI);
        if (sfx.on && sfx.len) {
            int32_t px = (int32_t)fclamp((float)sfx.held / (float)sfx.len * 236.0f, 3.0f, 236.0f);
            int32_t pyc = clamp(126 - (int32_t)((sfx.shown_pitch - lo) / (hi - lo) * 116.0f), 6, 128);
            draw_playhead(px, 2, 130);
            cv_rect(px - 4, pyc - 4, 9, 9, COL_SFX);
        }
    } else if (page == PG_SFX3) {
        int k;
        draw_freq_grid(0, 240, 134, 40);
        for (k = 0; k < 2; k++) {
            float fc = k ? sfx.shown_cut : p->cut;
            if (k && (!sfx.on || fc <= 0.0f)) continue;
            for (x = 0; x < 240; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 239.0f)), w = f * (1.0f / 900.0f);
                float tl = (1.0f - 0.5f * p->tilt + (1.0f + p->tilt) * w) / (1.0f + w);
                float db = fclamp(lp_db(f, fc, fclamp(p->q, 0.5f, 10.0f)) + 6.0206f * fm_log2f(fm_maxf(tl, 1e-3f)), -48.0f, 24.0f);
                y = clamp(40 - (int32_t)(db * 1.85f), 4, 130);
                if (x == 0) py = y;
                vline(x, py, y, k ? COL_SFX : COL_TEXT_HI);
                py = y;
            }
        }
    } else if (page == PG_SFX4) {
        float ms = sfx_ev_ms(), tot = p->att + ms + p->rel, sc = 224.0f / tot;
        int k;
        for (k = 0; k < 2; k++)
            for (x = 0; x < 226; x++) {
                float m = (float)x / sc, v;
                if (k == 0) v = p->fenv > 0.0f ? fm_expf(-m / fm_maxf(p->fdec * 0.3f, 1.0f)) : 0.0f;
                else if (m < p->att) v = m / fm_maxf(p->att, 0.5f);
                else if (m < p->att + ms) v = 1.0f;
                else v = fm_expf(-(m - p->att - ms) / fm_maxf(p->rel * 0.25f, 1.0f));
                trace(x, 128 - (int32_t)(v * 118.0f), &py, k ? COL_TEXT_HI : COL_GRID_BAR);
            }
        cv_rect(231, 6, 7, 122, COL_SURF2);
        y = (int32_t)(fclamp(sfx.shown_amp, 0.0f, 1.0f) * 120.0f);
        if (y > 0) cv_rect(231, 128 - y, 7, y, COL_SFX);
    } else if (page == PG_SFX5) {
        float slope = 1.0f - 1.0f / fm_maxf(sfx_comp.ratio, 1.0f);
        float mk = -sfx_comp.thr * slope * 0.5f;
        draw_comp_curve(8, 224, 134, sfx_comp.thr, slope, 0.0f, mk, sfx_comp.gr, COL_TEXT_HI);
    } else {
        draw_delay_taps(FX_SDLY, (float)sfx_dmix * (1.0f / 127.0f), 0, 0, COL_SFX);
    }
    cv_blit(0, 62);
}

static void draw_mix_view(void)
{
    static const char *const MN[NPART] = {"BRK1", "BRK2", "BASS", "SFX", "PADS"};
    static const uint8_t MI[NPART] = {MT_BRK, MT_BRK2, MT_BASS, MT_HITS, MT_PADS};
    static const uint16_t SCOL[3] = {COL_FX, COL_PADS, COL_BREAK};
    int i, s;
    cv_begin(240, 134, COL_BG);
    /* dB scale reference lines */
    cv_rect(0, 32, 240, 1, COL_BORDER);
    cv_rect(0, 64, 240, 1, COL_GRID);
    cv_rect(0, 96, 240, 1, COL_GRID);
    for (i = 0; i < NPART; i++) {
        int k = MIX_ORD[i];
        int32_t cx = i * 48;
        int in_win = i >= (int)mix_win && i < (int)mix_win + 4;
        int muted = part[k].mute || part[k].db < -30;
        int rest = part[k].pat.rest;
        float lv = muted ? 0.0f : db_frac(fall(MI[i], mt_pk[MI[i]]));
        int32_t segs, fy;
        if (lv > pk_hold[k]) pk_hold[k] = lv;
        else pk_hold[k] *= 0.96f;
        if (in_win)
            cv_rect(cx, 131, 48, 3, COL_TEXT_HI);
        cv_text(cx + (48 - text_w(&FONT_T, MN[i])) / 2, 2, &FONT_T, MN[i], muted || rest ? COL_TEXT_DIM : PART_COL[k]);
        /* 3 FX send pips (D, R, M) */
        for (s = 0; s < 3; s++) {
            uint8_t sv = part[k].send[s];
            cv_rect(cx + 8 + s * 11, 15, 9, 5, sv > 0 ? SCOL[s] : COL_SURF2);
        }
        /* 17-seg LED meter (y = 24..128) */
        segs = (int32_t)(lv * 17.0f + 0.5f);
        for (s = 0; s < 17; s++) {
            int32_t sy = 124 - s * 6;
            cv_rect(cx + 6, sy, 18, 4, s < segs ? (s >= 15 ? COL_CLIP : PART_COL[k]) : COL_SURF1);
        }
        if (!muted && pk_hold[k] > 0.05f) {
            int32_t py = 124 - clamp((int32_t)(pk_hold[k] * 17.0f), 0, 16) * 6;
            cv_rect(cx + 6, py, 18, 2, COL_TEXT_HI);
        }
        /* physical fader track + cap */
        cv_rect(cx + 34, 24, 2, 102, COL_BORDER);
        fy = 120 - (clamp(part[k].db, -31, 6) + 31) * 94 / 37;
        cv_rect(cx + 30, fy, 10, 6, muted ? COL_TEXT_DIM : in_win ? COL_TEXT_HI : COL_TEXT_MID);
        if (muted || rest) {
            const char *st = part[k].mute ? "MUTE" : part[k].db < -30 ? "OFF" : "REST";
            cv_rect(cx + 4, 66, 40, 18, COL_SURF2);
            cv_text(cx + (48 - text_w(&FONT_T, st)) / 2, 69, &FONT_T, st, part[k].mute ? COL_SFX : COL_TEXT_DIM);
        }
    }
    cv_blit(0, 62);
}

static void draw_mix_sends(int fx)
{
    static const char *const MN[NPART] = {"BRK1", "BRK2", "BASS", "SFX", "PADS"};
    static const uint8_t MI[NPART] = {MT_BRK, MT_BRK2, MT_BASS, MT_HITS, MT_PADS};
    static const char *const RL[3] = {"DLY RET", "REV RET", "MOD RET"};
    int i;
    int32_t rw = (int32_t)(db_frac(fall(MT_DLY + fx, mt_pk[MT_DLY + fx])) * 172.0f);
    cv_begin(240, 134, COL_BG);
    cv_text(8, 4, &FONT_T, RL[fx], COL_TEXT_MID);
    cv_rect(60, 6, 172, 8, COL_SURF2);
    if (rw > 0) cv_rect(60, 6, rw, 8, COL_FX);
    for (i = 0; i < NPART; i++) {
        int k = MIX_ORD[i];
        int32_t cx = i * 48 + 7;
        int in_win = i >= (int)mix_win && i < (int)mix_win + 4;
        uint8_t sv = part[k].send[fx];
        int32_t fh = (int32_t)sv * 94 / 127;
        int32_t sh = (int32_t)(db_frac(fall(MI[i], mt_pk[MI[i]])) * 94.0f);
        int muted = part[k].mute || part[k].pat.rest;
        cv_text(i * 48 + (48 - text_w(&FONT_T, MN[i])) / 2, 18, &FONT_T, MN[i], in_win ? PART_COL[k] : COL_TEXT_DIM);
        cv_rect(cx, 32, 24, 94, COL_SURF1);
        if (fh > 0) {
            cv_rect(cx, 126 - fh, 24, fh, muted ? COL_BORDER : PART_COL[k]);
            cv_rect(cx, 126 - fh, 24, 3, COL_TEXT_HI);
        }
        cv_rect(cx + 28, 32, 5, 94, COL_SURF2);
        if (sh > 0 && !muted) cv_rect(cx + 28, 126 - sh, 5, sh, COL_TEXT_HI);
        if (in_win)
            cv_rect(i * 48, 131, 48, 3, COL_TEXT_HI);
    }
    cv_blit(0, 62);
}

static void draw_fx_view(void)
{
    static const char *const FN[3] = {"DLY", "REV", "MOD"};
    static const uint16_t FC[3] = {COL_FX, COL_PADS, COL_BREAK};
    uint32_t x, w0 = hist_w;
    int k;
    char u[12];
    cv_begin(240, 134, COL_BG);
    /* Top mirrored DRY/WET scope (y = 2..51, mid = 27) */
    cv_rect(0, 27, 240, 1, COL_BORDER);
    for (x = 0; x < 204u; x++) {
        uint32_t i = (w0 + 36u + x) % 240u;
        int32_t d = (hist_dry[i] > 18 ? hist_dry[i] - 18 : 0) * 23 / 30;
        int32_t e = (hist_wet[i] > 18 ? hist_wet[i] - 18 : 0) * 23 / 30;
        if (d) cv_rect(36 + (int32_t)x, 27 - d, 1, d, COL_TEXT_HI);
        if (e) cv_rect(36 + (int32_t)x, 28, 1, e, COL_FX);
    }
    cv_text(4, 11, &FONT_T, "DRY", COL_TEXT_MID);
    cv_text(4, 31, &FONT_T, "WET", COL_FX);
    /* 3 Send Return bars (y = 55..97) */
    for (k = 0; k < 3; k++) {
        int32_t y = 55 + k * 14;
        int32_t bw = (int32_t)(db_frac(fall(MT_DLY + k, mt_pk[MT_DLY + k])) * 138.0f);
        cv_text(6, y, &FONT_T, FN[k], COL_TEXT_MID);
        cv_rect(40, y + 2, 138, 8, COL_SURF2);
        if (bw > 0) cv_rect(40, y + 2, bw, 8, FC[k]);
        u[0] = 0;
        if (k == 0) dly_text(fx_kn[FX_DLY][0], u);
        else if (k == 1) upper(fx_pick_name(fx_pick[FX_REV]), u);
        else upper(fx_pick_name(fx_pick[FX_MOD]), u);
        u[6] = 0;
        cv_text(234 - text_w(&FONT_T, u), y, &FONT_T, u, COL_TEXT_DIM);
    }
    cv_rect(6, 99, 228, 1, COL_GRID);
    /* Right-to-left COMP & PUMP gain reduction bars (y = 103..131) */
    {
        float gr = fall(NMT, master_gr_db(MST)), pm = fall(NMT + 1, pump_shown_db());
        int32_t gw = (int32_t)(fclamp(gr * (1.0f / 16.0f), 0.0f, 1.0f) * 138.0f);
        int32_t pw = (int32_t)(fclamp(pm * (1.0f / 24.0f), 0.0f, 1.0f) * 138.0f);
        cv_text(6, 103, &FONT_T, "COMP", COL_TEXT_MID);
        cv_rect(40, 105, 138, 8, COL_SURF2);
        if (gw > 0) cv_rect(40 + 138 - gw, 105, gw, 8, COL_SFX);
        u[0] = 0; cat(u, "-"); f1_text(gr, u + 1);
        cv_text(234 - text_w(&FONT_T, u), 103, &FONT_T, u, COL_SFX);

        cv_text(6, 118, &FONT_T, "PUMP", COL_TEXT_MID);
        cv_rect(40, 120, 138, 8, COL_SURF2);
        if (pw > 0) cv_rect(40 + 138 - pw, 120, pw, 8, COL_BREAK);
        u[0] = 0; cat(u, "-"); f1_text(pm, u + 1);
        cv_text(234 - text_w(&FONT_T, u), 118, &FONT_T, u, COL_BREAK);
    }
    cv_blit(0, 62);
}

static void draw_fx_edit(void)
{
    int32_t x, y, py = 0;
    cv_begin(240, 134, COL_BG);
    if (page == PG_MASTER) {
        static const float R[6] = {1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f};
        int cv = master_get(MST, MS_COMP), pv = master_get(MST, MS_PUMP), rv = master_get(MST, MS_PUMP_REL);
        int ri = cv ? 1 + (int)((float)cv * (4.0f / 127.0f) + 0.5f) : 0;
        float thr = -4.0f - 28.0f * (float)cv * (1.0f / 127.0f);
        float slope = 1.0f - 1.0f / R[ri];
        float mk = ri ? fm_minf(-thr * slope * 0.85f, 24.0f) : 0.0f;
        /* Left: Bus Comp curve + GR bar */
        draw_comp_curve(2, 114, 134, thr, slope, 6.0f, mk, fall(NMT, master_gr_db(MST)), COL_TEXT_HI);
        /* Center: 1-beat Pump envelope + live dot */
        cv_rect(122, 4, 80, 126, COL_SURF1);
        {
            float pdb = 24.0f * (float)pv * (1.0f / 127.0f);
            float rel_ms = master_pump_ms(rv);
            float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
            float beat_ms = 60000.0f / bpm;
            for (x = 0; x <= 76; x += 2) {
                float ms = (float)x * beat_ms * (1.0f / 76.0f);
                float d = ms < 12.0f ? pdb * (ms * (1.0f / 12.0f))
                                     : pdb * fm_expf(-(ms - 12.0f) / fm_maxf(rel_ms * 0.45f, 10.0f));
                y = 10 + (int32_t)(d * (110.0f / 24.0f));
                if (x == 0) py = y;
                vline(124 + x, py, y, COL_BREAK);
                py = y;
            }
            if (shown_tick >= 0) {
                int32_t bx = 124 + (shown_tick % 24) * 76 / 24;
                int32_t by = 10 + (int32_t)(fclamp(fall(NMT + 1, pump_shown_db()), 0.0f, 24.0f) * (110.0f / 24.0f));
                cv_rect(bx - 4, by - 4, 8, 8, COL_TEXT_HI);
            }
        }
        /* Right: Stereo L/R output + -1.9 dBFS Limiter ceiling */
        {
            int32_t lh = (int32_t)(db_frac(fall(MT_L, mt_pk[MT_L])) * 126.0f);
            int32_t rh = (int32_t)(db_frac(fall(MT_R, mt_pk[MT_R])) * 126.0f);
            cv_rect(210, 4, 11, 126, COL_SURF2);
            cv_rect(224, 4, 11, 126, COL_SURF2);
            if (lh > 0) cv_rect(210, 130 - lh, 11, lh, COL_FX);
            if (rh > 0) cv_rect(224, 130 - rh, 11, rh, COL_FX);
            cv_rect(208, 12, 29, 2, COL_CLIP);    /* -1.9 dBFS limiter ceiling */
        }
    } else if (page == PG_DUCK) {             /* the mode, then the duck and the comp's reduction as bars */
        char u[24];
        float dk = fall(NMT + 1, pump_shown_db()), gr = fall(NMT, master_gr_db(MST));
        int32_t dw = (int32_t)(fclamp(dk * (1.0f / 24.0f), 0.0f, 1.0f) * 160.0f);
        int32_t gw = (int32_t)(fclamp(gr * (1.0f / 16.0f), 0.0f, 1.0f) * 160.0f);
        cv_text(6, 8, &FONT_L, pump_mode_name(master_get(MST, MS_PUMP_BY)), COL_TEXT_HI);
        cv_text(6, 52, &FONT_T, "DUCK", COL_TEXT_MID);
        cv_rect(60, 54, 160, 12, COL_SURF2);
        if (dw > 0) cv_rect(60, 54, dw, 12, COL_BASS);
        cv_text(6, 80, &FONT_T, "COMP", COL_TEXT_MID);
        cv_rect(60, 82, 160, 12, COL_SURF2);
        if (gw > 0) cv_rect(60, 82, gw, 12, COL_SFX);
        u[0] = 0;
        cat(u, "SC ");
        if (master_get(MST, MS_SC_HPF)) hz_text(master_sc_hz(master_get(MST, MS_SC_HPF)), u + 3); else cat(u, "OFF");
        cv_text(6, 108, &FONT_T, u, COL_TEXT_MID);
    } else if (page == PG_TONE) {
        float lo = ((float)master_get(MST, MS_EQ_LO) - 64.0f) * (12.0f / 64.0f);
        float mid = ((float)master_get(MST, MS_EQ_MID) - 64.0f) * (12.0f / 64.0f);
        float hi = ((float)master_get(MST, MS_EQ_HI) - 64.0f) * (12.0f / 64.0f);
        int tape = master_get(MST, MS_CTYPE) == MC_TAPE ? master_get(MST, MS_CAMT) : 0;
        draw_freq_grid(0, 240, 134, 67);
        if (tape > 0) {
            float fc_t = 12000.0f - (float)tape * (9000.0f / 127.0f);
            for (x = 0; x < 240; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 239.0f));
                float r1 = f * (1.0f / 120.0f), r2 = (f * 0.001f - 1000.0f / f) * 0.8f, r3 = 6000.0f / f, rt = f / fc_t;
                float db = lo / (1.0f + r1 * r1) + mid / (1.0f + r2 * r2) + hi / (1.0f + r3 * r3) - 3.0103f * fm_log2f(1.0f + rt * rt);
                y = clamp(67 - (int32_t)(db * 4.0f), 6, 128);
                if (x == 0) py = y;
                vline(x, py, y, COL_BREAK);
                py = y;
            }
        }
        for (x = 0; x < 240; x += 2) {
            float f = 30.0f * fm_exp2f((float)x * (9.228819f / 239.0f));
            float r1 = f * (1.0f / 120.0f), r2 = (f * 0.001f - 1000.0f / f) * 0.8f, r3 = 6000.0f / f;
            float db = lo / (1.0f + r1 * r1) + mid / (1.0f + r2 * r2) + hi / (1.0f + r3 * r3);
            y = clamp(67 - (int32_t)(db * 4.0f), 6, 128);
            if (x == 0) py = y;
            vline(x, py, y, COL_TEXT_HI);
            py = y;
        }
        {   /* 3 band handles */
            static const float BF[3] = {120.0f, 1000.0f, 6000.0f};
            float bd[3] = {lo, mid, hi};
            int k;
            for (k = 0; k < 3; k++) {
                int32_t hx = (int32_t)(fm_log2f(BF[k] * (1.0f / 30.0f)) * (239.0f / 9.228819f));
                int32_t hy = clamp(67 - (int32_t)(bd[k] * 4.0f), 6, 126);
                cv_rect(hx - 4, hy - 4, 9, 9, (act_k == k && plat_ms() < act_until) ? COL_FX : COL_TEXT_HI);
            }
        }
        if (tape > 0) {                           /* Tape saturation S-curve inset (above 10K label) */
            float g = 0.8f + (float)tape * (3.5f / 127.0f), ig = 1.0f / fm_tanhf(g);
            cv_rect(186, 76, 48, 38, COL_SURF1);
            cv_rect(186, 76, 48, 1, COL_BREAK);
            for (x = 0; x <= 42; x += 2) {
                float u = (float)x * (2.0f / 42.0f) - 1.0f;
                y = 95 - (int32_t)(fm_tanhf(u * g) * ig * 14.0f);
                if (x == 0) py = y;
                vline(189 + x, py, y, COL_BREAK);
                py = y;
            }
        }
    } else if (page == PG_DELAY) {
        draw_delay_taps(FX_DLY, 1.0f, dly_width, 1, COL_FX);
    } else if (page == PG_REVERB) {
        int mode = fx_pick[FX_REV] - FXT_REVERB;
        float sz = (float)fx_kn[FX_REV][0] * (1.0f / 127.0f);
        float dk = (float)fx_kn[FX_REV][1] * (1.0f / 127.0f);
        float tn = (float)fx_kn[FX_REV][2] * (1.0f / 127.0f);
        float dp = (float)fx_kn[FX_REV][3] * (1.0f / 127.0f);
        int is_echo = mode >= RV_HALF_ECHO && mode <= RV_ECHO_ONE;
        int32_t pre = (mode == RV_LUSH || is_echo) ? 4 + (int32_t)(sz * 22.0f) : 3;
        float tau = 18.0f + (mode == RV_PLATE ? sz : dk) * 120.0f;
        float tau_hf = tau / (1.0f + dp * 2.5f);
        uint32_t r = 0x5A31u + (uint32_t)mode * 997u;
        int32_t k, ntap = is_echo ? 14 : 52;
        for (k = 0; k < ntap; k++) {
            int32_t tx, th;
            r = r * 1664525u + 1013904223u;
            tx = pre + (is_echo ? k * (int32_t)(8.0f + sz * 12.0f) : (int32_t)((r >> 16) % 165u));
            if (tx >= 174) continue;
            th = (int32_t)(fm_expf(-(float)(tx - pre) / tau) * (0.45f + 0.55f * (float)((r >> 8) & 255u) * (1.0f / 255.0f)) * 104.0f);
            if (th > 2) cv_rect(tx, 116 - th, is_echo ? 4 : 2, th, COL_BORDER);
        }
        for (x = pre; x < 176; x += 2) {
            float e2 = fm_expf(-(float)(x - pre) / tau_hf);
            y = 116 - (int32_t)(e2 * 106.0f);
            if (x == pre) py = y;
            vline(x, py, y, COL_BREAK);
            py = y;
        }
        for (x = pre; x < 176; x += 2) {
            float e1 = fm_expf(-(float)(x - pre) / tau);
            y = 116 - (int32_t)(e1 * 106.0f);
            if (x == pre) py = y;
            vline(x, py, y, COL_TEXT_HI);
            py = y;
        }
        {   /* live tail bar */
            int32_t tw_r = (int32_t)(db_frac(fall(MT_REV, mt_pk[MT_REV])) * 174.0f);
            cv_rect(2, 122, 174, 8, COL_SURF2);
            if (tw_r > 0) cv_rect(2, 122, tw_r, 8, COL_PADS);
        }
        /* right-side Tone LP/HP slope panel */
        cv_rect(182, 4, 54, 126, COL_SURF1);
        cv_rect(182, 67, 54, 1, COL_GRID_BAR);
        for (x = 0; x < 50; x += 2) {
            float u = (float)x * (1.0f / 50.0f);
            float sl = (tn - 0.5f) * 2.0f;
            float db = sl < 0.0f ? sl * u * u * 36.0f : -sl * (1.0f - u) * (1.0f - u) * 36.0f;
            y = clamp(67 - (int32_t)(db * 1.3f), 10, 124);
            if (x == 0) py = y;
            vline(184 + x, py, y, (act_k == 2 && plat_ms() < act_until) ? COL_FX : COL_TEXT_HI);
            py = y;
        }
    } else {                                      /* PG_MOD: Chorus / Phaser / Lofi */
        int typ = fx_pick_type(fx_pick[FX_MOD]);
        float t_s = (float)(plat_ms() & 65535u) * 0.001f;
        if (typ == FXT_CHORUS) {
            float cyc = 1.0f + (float)fx_kn[FX_MOD][0] * (3.5f / 127.0f);
            float amp_m = 10.0f + (float)fx_kn[FX_MOD][1] * (48.0f / 127.0f);
            float wid = (float)fx_kn[FX_MOD][3] * (0.5f / 127.0f);
            float ph = t_s * (0.3f + (float)fx_kn[FX_MOD][0] * (2.5f / 127.0f));
            cv_rect(0, 67, 226, 1, COL_GRID_BAR);
            for (x = 0; x < 226; x += 2) {
                float u = (float)x * (1.0f / 226.0f) * cyc + ph;
                y = 67 - (int32_t)(fm_sin_turns(u + wid) * amp_m);
                if (x == 0) py = y;
                vline(x, py, y, COL_BREAK);
                py = y;
            }
            for (x = 0; x < 226; x += 2) {
                float u = (float)x * (1.0f / 226.0f) * cyc + ph;
                y = 67 - (int32_t)(fm_sin_turns(u) * amp_m);
                if (x == 0) py = y;
                vline(x, py, y, COL_TEXT_HI);
                py = y;
            }
        } else if (typ == FXT_PHASER) {
            float base_hz = 120.0f * fm_exp2f((float)fx_kn[FX_MOD][0] * (4.5f / 127.0f));
            float dep = 0.4f + (float)fx_kn[FX_MOD][1] * (2.4f / 127.0f);
            float rate = 0.15f + (float)fx_kn[FX_MOD][2] * (2.2f / 127.0f);
            float fb = 0.3f + (float)fx_kn[FX_MOD][3] * (0.65f / 127.0f);
            float swL = fm_sin_turns(t_s * rate), swR = fm_sin_turns(t_s * rate + 0.25f);
            float n1 = base_hz * fm_exp2f(swL * dep), n2 = n1 * 3.1f;
            float r1 = base_hz * fm_exp2f(swR * dep), r2 = r1 * 3.1f;
            draw_freq_grid(0, 226, 134, 42);
            for (x = 0; x < 226; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 225.0f));
                float d1 = fm_fabsf(fm_log2f(f / fm_maxf(r1, 20.0f))), d2 = fm_fabsf(fm_log2f(f / fm_maxf(r2, 20.0f)));
                float nt = -34.0f * fb * (fm_expf(-d1 * d1 * 24.0f) + fm_expf(-d2 * d2 * 24.0f));
                y = clamp(42 - (int32_t)(nt * 1.8f), 8, 128);
                if (x == 0) py = y;
                vline(x, py, y, COL_FX);
                py = y;
            }
            for (x = 0; x < 226; x += 2) {
                float f = 30.0f * fm_exp2f((float)x * (9.228819f / 225.0f));
                float d1 = fm_fabsf(fm_log2f(f / fm_maxf(n1, 20.0f))), d2 = fm_fabsf(fm_log2f(f / fm_maxf(n2, 20.0f)));
                float nt = -34.0f * fb * (fm_expf(-d1 * d1 * 24.0f) + fm_expf(-d2 * d2 * 24.0f));
                y = clamp(42 - (int32_t)(nt * 1.8f), 8, 128);
                if (x == 0) py = y;
                vline(x, py, y, COL_TEXT_HI);
                py = y;
            }
        } else {                                  /* FXT_LOFI staircase */
            int32_t step = clamp(28 - (int32_t)fx_kn[FX_MOD][0] * 24 / 127, 2, 28);
            float lvls = 2.0f + (float)fx_kn[FX_MOD][1] * (12.0f / 127.0f), held = 0.0f;
            cv_rect(0, 67, 226, 1, COL_GRID_BAR);
            for (x = 0; x < 226; x += 2) {
                float v = fm_sin_turns((float)x * (2.0f / 226.0f) + t_s * 0.25f);
                y = 67 - (int32_t)(v * 52.0f);
                if (x == 0) py = y;
                vline(x, py, y, COL_BORDER);
                py = y;
            }
            for (x = 0; x < 226; x += 2) {
                float v = fm_sin_turns((float)x * (2.0f / 226.0f) + t_s * 0.25f);
                if ((x % step) < 2) held = fm_floorf(v * lvls + 0.5f) / lvls;
                y = 67 - (int32_t)(held * 52.0f);
                if (x == 0) py = y;
                vline(x, py, y, COL_TEXT_HI);
                py = y;
            }
        }
        {
            int32_t mh = (int32_t)(db_frac(fall(MT_MOD, mt_pk[MT_MOD])) * 122.0f);
            cv_rect(231, 6, 6, 122, COL_SURF2);
            if (mh > 0) cv_rect(231, 128 - mh, 6, mh, COL_FX);
        }
    }
    cv_blit(0, 62);
}

static void draw_lfo_stage(void)
{
    const glfo_t *f = LE;
    int is_off = f->to >= LTO_NONE;
    float sw = is_off ? 0.0f : f->shown_w;
    float pos = is_off ? -1.0f : lfo_shown_pos;
    int L[3], tot, k, x;
    lens(&f->c, L);
    tot = L[0] + L[1] + L[2];
    cv_begin(240, 134, COL_BG);
    if (page == PG_LFO) {                         /* LFO OUT: Left routed filter (or OFF), Right mini 3-stage cycle */
        draw_freq_grid(0, 144, 134, 44);
        if (is_off) {
            cv_text((144 - text_w(&FONT_M, "LFO OFF")) / 2, 54, &FONT_M, "LFO OFF", COL_TEXT_DIM);
        } else {
            float base = f->to == LTO_PADS ? stab.p.cut : f->to != LTO_BASS ? f->base : edited()->cut;
            float qv = f->to == LTO_PADS ? stab.p.q : f->to != LTO_BASS ? fclamp(f->q, 0.5f, 12.0f)
                                                                         : fm_exp2f(edited()->q * (1.0f / 6.0206f));
            float top = fm_minf(base * fm_exp2f(f->oct), 18000.0f);
            float live = fm_minf(base * fm_exp2f(f->oct * sw), 18000.0f);
            int32_t py = 0;
            for (k = 0; k < 3; k++) {
                float fc = k == 0 ? top : k == 1 ? base : live;
                uint16_t c = k == 0 ? COL_GRID_BAR : k == 1 ? COL_TEXT_HI : sec_color(SC_LFO);
                for (x = 0; x < 144; x += 2) {
                    float fq = 30.0f * fm_exp2f((float)x * (9.228819f / 143.0f));
                    float db = fclamp(lp_db(fq, fc, qv), -48.0f, 24.0f);
                    int32_t y = clamp(44 - (int32_t)(db * 1.8f), 4, 130);
                    if (x == 0) py = y;
                    vline(x, py, y, c);
                    py = y;
                }
            }
        }
        cv_rect(147, 4, 1, 126, COL_BORDER);
        draw_lfo_curve(&f->c, pos, sw, (int)f->k, 150, 88, 6, 122, -1);
    } else {                                      /* PG_LFOV or PG_ST1..3 */
        int focus = page == PG_LFOV ? -1 : (int)(page - PG_ST1);
        draw_lfo_curve(&f->c, pos, sw, (int)f->k, 0, 240, 2, 104, focus);
        for (k = 0, x = 0; k < 3; k++) {
            int32_t w = L[k] * 240 / tot;
            const char *rt = LFO_S[f->c.l[k] % BASS_NLFO];
            const felucca_font_t *fn = text_w(&FONT_B, rt) <= w - 2 ? &FONT_B : &FONT_XS;
            int is_on = focus >= 0 ? (k == focus) : (pos >= 0.0f && k == (int)f->k);
            cv_text(x + (w - text_w(fn, rt)) / 2, 110, fn, rt, (focus < 0 || k == focus) ? LFO_ST_COL[k] : COL_TEXT_DIM);
            if (is_on)
                cv_rect(x + 4, 129, w > 8 ? w - 8 : w, 3, LFO_ST_COL[k]);
            x += w;
        }
    }
    cv_blit(0, 62);
}

static void draw_pitch(void);
static void draw_steps(void);
static void draw_glo_stage(void);
static void draw_page(void)
{
    int sc = sec_of(page);
    uint16_t accent = sec_color(sc);
    char hdr_r[32], ctx_l[40], ctx_r[24], u[16];
    hdr_r[0] = ctx_l[0] = ctx_r[0] = 0;
    /* Header right badge */
    if (sc == SC_BREAK && BRK->pat.now >= 0) upper(brk_name((uint32_t)BRK->pat.now), hdr_r);
    else if (sc == SC_LAYER) upper(BRK2->pat.now >= 0 && !BRK2->pat.rest ? brk_name((uint32_t)BRK2->pat.now) : "resting", hdr_r);
    else if (sc == SC_BASS) upper(BASS_SOUND_NAME[bass_sound_idx(BAS->pat.now)], hdr_r);
    else if (page == PG_MASTER) { cat(hdr_r, "GR -"); f1_text(master_gr_db(MST), u); cat(hdr_r, u); }
    else if (page == PG_REVERB || page == PG_FXV) upper(fx_pick_name(fx_pick[FX_REV]), hdr_r);
    else if (page == PG_MOD) upper(fx_pick_name(fx_pick[FX_MOD]), hdr_r);
    else if (sc == SC_PADS) upper(stab_pre >= 0 ? STAB_SOUND_NAME[stab_pre] : "custom", hdr_r);
    else if (sc == SC_HITS && !part[P_HITS].pat.rest) upper(SFX_NAME[part[P_HITS].pat.now], hdr_r);
    else if (sc == SC_LFO) upper(LE->pre >= 0 ? LFO_PRE[LE->pre].name : "custom", hdr_r);

    /* Z2 Context strip strings (eliminates all empty dead bands) */
    if (page == PG_STEPS) {                       /* STEPS: the break and its variation */
        const part_t *q = &part[sq_part];
        hdr_r[0] = 0;
        if (q->pat.now >= 0) upper(brk_name((uint32_t)q->pat.now), hdr_r);
        cat(ctx_l, sq_part == P_BRK2 ? "BREAK 2  " : "BREAK 1  ");
        if (q->var.now > 0 && q->pat.now >= 0) upper(pt_kvar_name((uint32_t)q->pat.now, (uint32_t)q->var.now - 1u), u);
        else u[0] = 0, cat(u, "ORIG");
        cat(ctx_l, u);
        cat(ctx_r, "SEQ: BACK");
    } else if (page == PG_BRKP) {                        /* the PITCH page: the bar shown and its own pitch */
        cat(ctx_l, bp_eb ? "BAR 2  " : "BAR 1  "); s_text(bp_bar[bp_eb], u); cat(ctx_l, u); cat(ctx_l, " ST");
        cat(ctx_r, bp_eb ? "SEL: BAR 2" : "SEL: BAR 1");
    } else if (sc == SC_GLO) {
        cat(ctx_l, page == PG_GLO1 ? "CLOCK AND TEMPO" : "SYSTEM " FW_VERSION);
        cat(ctx_r, page == PG_GLO1 ? "ALGO: SYSTEM" : "ALGO: GLOBAL");
    } else if (sc == SC_BREAK) {
        if (page == PG_BREAKV) {
            cat(ctx_l, "HPF ");
            if (b1_hpf > 62.0f) { hz_text(b1_hpf, u); cat(ctx_l, u); } else cat(ctx_l, "OFF");
            if (b1_pitch != 0) { cat(ctx_l, " "); s_text(b1_pitch, u); cat(ctx_l, u); cat(ctx_l, "ST"); }
        } else if (fit_slice) cat(ctx_l, "SLICE (0 ST)");
        else if (BRK->pat.now >= 0) {
            float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
            float loop_s = (float)BARS_T[bars_i] * (60.0f / 24.0f) / bpm;
            float sp = (float)brk_len((uint32_t)BRK->pat.now) / BK_RATE / loop_s;
            int32_t st10 = (int32_t)(12.0f * fm_log2f(sp) * 10.0f + (sp >= 1.0f ? 0.5f : -0.5f));
            cat(ctx_l, "VARI "); s_text(st10 / 10, u); cat(ctx_l, u); cat(ctx_l, ".");
            u_text((uint32_t)(st10 < 0 ? -st10 : st10) % 10u, u); cat(ctx_l, u); cat(ctx_l, " ST");
        }
        if (BRK->var.now > 0 && BRK->pat.now >= 0) upper(pt_kvar_name(BRK->pat.now, BRK->var.now - 1), ctx_r);
        else cat(ctx_r, "ORIG");
    } else if (sc == SC_BASS) {
        if (page == PG_BASS1) {
            const bass_sound_t *p = edited();
            hz_text(p->cut, u); cat(ctx_l, u); cat(ctx_l, " > ");
            hz_text(fclamp(p->cut + p->eamt, 30.0f, 18000.0f), u); cat(ctx_l, u);
            cat(ctx_r, p->ftype == BASS_BP ? "BP" : "LP");
        } else if (page == PG_BASS2) {
            const bass_sound_t *p = edited();
            cat(ctx_l, "GLIDE "); u_text((uint32_t)(p->glide + 0.5f), u); cat(ctx_l, u); cat(ctx_l, "MS");
            cat(ctx_r, "DRV "); f1_text(p->drive, u); cat(ctx_r, u);
        } else {
            upper(pt_bass_name(BAS->pat.now), ctx_l);
            if (BAS->var.now > 0) upper(pt_bass_vname(BAS->pat.now, BAS->var.now - 1), ctx_r);
            else cat(ctx_r, "ORIG");
        }
    } else if (sc == SC_PADS) {
        const stab_sound_t *p = &stab.p;
        if (page == PG_PADSV) {
            upper(part[P_PADS].pat.rest ? "resting" : pt_stab_name(part[P_PADS].pat.now), ctx_l);
            cat(ctx_r, "PRE SOUND");
        } else if (page == PG_PAD1) {
            cat(ctx_l, STAB_WAVES_S[p->waves % STAB_NWAVES]);
            if (p->sync > 1.01f) { cat(ctx_r, "SYNC "); f1_text(p->sync, u); cat(ctx_r, u); }
        } else if (page == PG_PAD2) {
            hz_text(p->cut, u); cat(ctx_l, u); cat(ctx_l, " > "); hz_text(fm_minf(p->cut * fm_exp2f(p->env), 18000.0f), u); cat(ctx_l, u);
            cat(ctx_r, "LP");
        } else if (page == PG_PAD3) {
            cat(ctx_l, "A "); u_text((uint32_t)p->att, u); cat(ctx_l, u);
            cat(ctx_l, " D "); u_text((uint32_t)p->dec, u); cat(ctx_l, u);
            cat(ctx_r, "R "); u_text((uint32_t)p->rel, u); cat(ctx_r, u);
        } else if (page == PG_PAD5) {
            cat(ctx_l, STAB_LWAVE_S[p->lwave % STAB_NLWAVES]); cat(ctx_l, " "); cat(ctx_l, STAB_LRATE_S[p->lrate % STAB_NLRATES]);
            cat(ctx_r, p->lsync ? "EACH CHORD" : "BAR SYNC");
        } else {
            if (p->notch >= 100.0f) { cat(ctx_l, "NOTCH "); hz_text(stab.shown_notch, u); cat(ctx_l, u); }
            else cat(ctx_l, "NOTCH OFF");
            f1_text(p->nrate, ctx_r); cat(ctx_r, "HZ");
        }
    } else if (sc == SC_HITS) {
        const jfx_sound_t *p = sfx_edited();
        if (page == PG_SFXV) {
            cat(ctx_l, part[P_HITS].var.now > 0 ? JFX_VAR_NAME[part[P_HITS].var.now - 1] : "ORIG");
            cat(ctx_r, "DLY "); pct_text(sfx_dmix, u); cat(ctx_r, u);
        } else if (page == PG_SFX1) {
            kn_text(&KN[PG_SFX1][0], p->shape, ctx_l);
            if (p->noise > 0.01f) { cat(ctx_r, "HISS "); u_text((uint32_t)(p->noise * 100.0f + 0.5f), u); cat(ctx_r, u); }
        } else if (page == PG_SFX2) {
            cat(ctx_l, JFX_WAVE_S[p->wave % JFX_NWAVE]); cat(ctx_l, " "); f1_text(p->rate, u); cat(ctx_l, u); cat(ctx_l, "HZ");
            u_text((uint32_t)(sfx_ev_ms() + 0.5f), ctx_r); cat(ctx_r, "ms");
        } else if (page == PG_SFX3) {
            cat(ctx_l, "LP "); hz_text(p->cut, u); cat(ctx_l, u);
            cat(ctx_r, "DRV "); f1_text(p->drive, u); cat(ctx_r, u);
        } else if (page == PG_SFX4) {
            cat(ctx_l, "A "); u_text((uint32_t)(p->att + 0.5f), u); cat(ctx_l, u);
            cat(ctx_r, "R "); u_text((uint32_t)p->rel, u); cat(ctx_r, u);
        } else if (page == PG_SFX5) {
            cat(ctx_l, "GR -"); f1_text(sfx_comp.gr, u); cat(ctx_l, u); cat(ctx_l, "dB");
            cat(ctx_r, "SFX COMP");
        } else {
            dly_text(fx_kn[FX_SDLY][0], ctx_l);
            if (part[P_HITS].var.now == JV_THROW) cat(ctx_r, "THROW");
        }
    } else if (sc == SC_LAYER) {
        if (page == PG_LAYERV) {
            cat(ctx_l, "HPF ");
            if (l2_hpf > 62.0f) { hz_text(l2_hpf, u); cat(ctx_l, u); } else cat(ctx_l, "OFF");
            if (l2_pitch != 0) { cat(ctx_l, " "); s_text(l2_pitch, u); cat(ctx_l, u); cat(ctx_l, "ST"); }
            if (BRK2->var.now > 0 && BRK2->pat.now >= 0) upper(pt_kvar_name(BRK2->pat.now, BRK2->var.now - 1), ctx_r);
            else cat(ctx_r, BRK2->pat.rest ? "ARP BACK" : "ORIG");
        } else {
            cat(ctx_l, l2_fit_slice ? "SLICE " : "VARI ");
            cat(ctx_l, BARS_S[l2_bars_i]);
            s_text(l2_nudge_ms, u); cat(ctx_r, u); cat(ctx_r, "ms");
        }
    } else if (sc == SC_MIX) {
        if (page == PG_MIXV) cat(ctx_l, "CH LEVELS");
        else if (page == PG_MIX1) cat(ctx_l, "DELAY SENDS");
        else if (page == PG_MIX2) cat(ctx_l, "REVERB SENDS");
        else cat(ctx_l, "MOD SENDS");
        cat(ctx_r, mix_win ? "SEL 2-5" : "SEL 1-4");
    } else if (sc == SC_FX) {
        if (page == PG_FXV) { dly_text(fx_kn[FX_DLY][0], ctx_l); cat(ctx_l, "  "); upper(fx_pick_name(fx_pick[FX_MOD]), u); cat(ctx_l, u); cat(ctx_r, "BUS"); }
        else if (page == PG_MASTER || page == PG_DUCK) { cat(ctx_l, pump_mode_name(master_get(MST, MS_PUMP_BY))); cat(ctx_l, " -"); f1_text(pump_shown_db(), u); cat(ctx_l, u); cat(ctx_r, "SEL MODE"); }
        else if (page == PG_TONE) {
            int ct = master_get(MST, MS_CTYPE);
            cat(ctx_l, "3-BAND EQ");
            cat(ctx_r, ct == MC_TAPE ? "PRE TAPE" : ct == MC_SAMPLER ? "PRE SAMP" : "PRE OFF");
        }
        else if (page == PG_DELAY) {
            float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
            dly_text(fx_kn[FX_DLY][0], ctx_l);
            cat(ctx_r, fx_delay_halves(fx_kn[FX_DLY][0], fx_kn[FX_DLY][1], bpm) ? "HALVED" : "PING-PONG");
        } else if (page == PG_REVERB) { cat(ctx_l, "PRE MODE"); upper(fx_pick_name(fx_pick[FX_REV]), ctx_r); }
        else { cat(ctx_l, "PRE TYPE"); upper(fx_pick_name(fx_pick[FX_MOD]), ctx_r); }
    } else if (sc == SC_LFO) {
        if (LE->to >= LTO_NONE) {
            cat(ctx_l, lfo_cur ? "LFO 2 OFF" : "LFO 1 OFF");
            cat(ctx_r, "OFF");
        } else {
            cat(ctx_l, lfo_cur ? "LFO 2 TO " : "LFO 1 TO "); cat(ctx_l, ROUTE_S[LE->to]);
            if (LE->oct > 0.0f) { f1_text(LE->oct, ctx_r); cat(ctx_r, " OCT"); } else cat(ctx_r, "OFF");
        }
    }

    /* Draw Z3 Stage FIRST (y = 52..195) so an active 62px Top Ribbon cleanly overlaps only Z3's top 10px breathing pad */
    if (page == PG_BRKP)     draw_pitch();
    else if (page == PG_STEPS) draw_steps();
    else if (sc == SC_GLO)   draw_glo_stage();
    else if (sc == SC_BREAK) draw_break_stage(page == PG_BREAK);
    else if (sc == SC_LAYER) draw_layer_stage(page == PG_LAYER1);
    else if (page == PG_BASSV) draw_bass_view();
    else if (sc == SC_BASS)  draw_bass_edit();
    else if (page == PG_PADSV) draw_pads_view();
    else if (sc == SC_PADS)  draw_pad_viz();
    else if (page == PG_SFXV) draw_sfx_view();
    else if (sc == SC_HITS)  draw_sfx_viz();
    else if (page == PG_MIXV) draw_mix_view();
    else if (sc == SC_MIX)   draw_mix_sends((int)(page - PG_MIX1));
    else if (page == PG_FXV) draw_fx_view();
    else if (sc == SC_FX)    draw_fx_edit();
    else                     draw_lfo_stage();

    if (sc == SC_LFO) {                           /* the LFO pages: which LFO, first in the title (SEL: the other) */
        char ttl[24];
        ttl[0] = 0; cat(ttl, lfo_cur ? "LFO 2" : "LFO 1");
        if (PAGE[page].title[0]) { cat(ttl, " "); cat(ttl, PAGE[page].title); }
        draw_top_band(ttl, (int)(page - SEC[sc].first), (int)SEC[sc].n, hdr_r, ctx_l, ctx_r, accent, 0, 1);
    } else
        draw_top_band(PAGE[page].title, (int)(page - SEC[sc].first), (int)SEC[sc].n, hdr_r, ctx_l, ctx_r, accent, page == PG_MIXV, 1);
    draw_dock(accent);
}

static const felucca_font_t *fit_font(const char *t, int32_t w)   /* the largest font t fits w in (L and M: capitals) */
{
    return text_w(&FONT_L, t) <= w ? &FONT_L : text_w(&FONT_M, t) <= w ? &FONT_M : &FONT_B;
}
/* the break's PITCH page (Z3): the step picked and its pitch large; the lane below as bars (up from the 0 line up,
 * down down; the picked or held ones in the break's colour; the one playing marked under it; the bar's own pitch a line) */
static void draw_pitch(void)
{
    char t[24], u[12];
    int32_t k, mid = 80, h = 134, play = -1, multi = bp_held && (bp_held & (bp_held - 1u));
    cv_begin(240, (uint32_t)h, COL_BG);
    t[0] = 0;
    if (multi) { u_text((uint32_t)__builtin_popcount(bp_held), u); cat(t, u); cat(t, " STEPS"); }
    else { cat(t, "STEP "); u_text(bp_cur + 1u, u); cat(t, u); }
    cv_text(8, 6, &FONT_M, t, COL_TEXT_HI);
    s_text(bp_st[bp_eb][bp_held ? __builtin_ctz(bp_held) : bp_cur], u);
    cv_text(232 - text_w(&FONT_L, u), 2, &FONT_L, u, COL_BREAK);
    if (shown_tick >= 0 && shown_phase >= 0.0f && ((shown_tick / 96) & 1) == bp_eb)
        play = (int32_t)(shown_phase * 16.0f) & 15;
    for (k = 0; k < 16; k += 4)                   /* the beats */
        cv_rect(k * 15, 40, k ? 1 : 2, 90, COL_GRID_BAR);
    cv_rect(0, mid - 36, 240, 1, COL_GRID), cv_rect(0, mid + 36, 240, 1, COL_GRID);   /* +12, -12 */
    cv_rect(0, mid, 240, 1, COL_BORDER);
    if (bp_bar[bp_eb])
        cv_rect(0, mid - 3 * bp_bar[bp_eb], 240, 2, COL_TEXT_DIM);
    for (k = 0; k < 16; k++) {
        int32_t v = bp_st[bp_eb][k], x = k * 15 + 2, on = k == bp_cur || (bp_held >> k & 1u);
        uint16_t c = on ? COL_BREAK : COL_TEXT_HI;
        if (v > 0) cv_rect(x, mid - 3 * v, 11, 3 * v, c);
        else if (v < 0) cv_rect(x, mid + 1, 11, -3 * v, c);
        else cv_rect(x, mid - 1, 11, 3, on ? COL_BREAK : COL_TEXT_DIM);
        if (k == play)
            cv_rect(x, 124, 11, 6, COL_TEXT_HI);
    }
    cv_blit(0, 62);
}
/* the STEPS page (Z3): the step picked and its slice large; below, the 16 steps across and the 16 slices up: each
 * step's slice a block (the picked or held in the part's colour), its own slice a dim mark (as the original: a
 * diagonal), the one playing marked under it */
static void draw_steps(void)
{
    char t[24], u[12];
    int32_t k, h = 134, top = 32, rh = 6, play = -1, multi = sq_held && (sq_held & (sq_held - 1u));
    uint16_t accent = sec_color(SC_STEPS);
    float ph = sq_part == P_BRK2 ? shown_phase2 : shown_phase;
    cv_begin(240, (uint32_t)h, COL_BG);
    t[0] = 0;
    if (multi) { u_text((uint32_t)__builtin_popcount(sq_held), u); cat(t, u); cat(t, " STEPS"); }
    else { cat(t, "STEP "); u_text(sq_cur + 1u, u); cat(t, u); }
    cv_text(8, 6, &FONT_M, t, COL_TEXT_HI);
    t[0] = 0; cat(t, "SLICE "); u_text(sq_slice(sq_step()) + 1u, u); cat(t, u);
    cv_text(232 - text_w(&FONT_L, t), 2, &FONT_L, t, accent);
    if (shown_tick >= 0 && ph >= 0.0f)
        play = (int32_t)(ph * 16.0f) & 15;
    for (k = 0; k < 16; k += 4)                   /* the beats */
        cv_rect(k * 15, top, k ? 1 : 2, 16 * rh, COL_GRID_BAR);
    for (k = 0; k < 16; k++) {
        int32_t x = k * 15 + 2, sl = (int32_t)sq_slice((uint32_t)k), on = k == sq_cur || (sq_held >> k & 1u);
        if (sl != k) {                            /* (moved: where its own slice was, an outline) */
            cv_rect(x, top + (15 - k) * rh, 11, 1, COL_TEXT_MID), cv_rect(x, top + (15 - k) * rh + rh - 2, 11, 1, COL_TEXT_MID);
            cv_rect(x, top + (15 - k) * rh, 1, rh - 1, COL_TEXT_MID), cv_rect(x + 10, top + (15 - k) * rh, 1, rh - 1, COL_TEXT_MID);
        }
        {                                         /* (its gate: the block's width; its level: its height) */
            uint32_t gl = sq_gl((uint32_t)k);
            int32_t w = 11 - (int32_t)(gl >> 4) * 9 / 7, bh = rh - 1 - (int32_t)(gl & 7u) * 3 / 7;
            cv_rect(x, top + (15 - sl) * rh + (rh - 1 - bh), w, bh, on ? accent : sl == k && !gl ? COL_TEXT_DIM : COL_TEXT_HI);
        }
        if (k == play)
            cv_rect(x, top + 16 * rh + 4, 11, 4, COL_TEXT_HI);
    }
    cv_blit(0, 62);
}
/* GLO's pages (Z3): what they set, large (the dock below has the knobs) */
static void draw_glo_stage(void)
{
    char t[32], u[16];
    cv_begin(240, 134, COL_BG);
    if (page == PG_GLO1) {
        float bpm = mc_bpm() > 1.0f ? mc_bpm() : (float)int_bpm;
        u_text((uint32_t)(bpm + 0.5f), t); cat(t, " BPM");
        cv_text((240 - text_w(&FONT_L, t)) / 2, 8, &FONT_L, t, COL_TEXT_HI);
        t[0] = 0; cat(t, mc_is_internal() ? "INTERNAL CLOCK" : "SYNC TO DAW");
        cv_text((240 - text_w(&FONT_M, t)) / 2, 50, &FONT_M, t, mc_is_internal() ? COL_MASTER : COL_ARM);
        t[0] = 0; cat(t, "PRESETS LOAD AT "); cat(t, SLOTQ_S[slot_qi]);
        cv_text((240 - text_w(&FONT_B, t)) / 2, 96, &FONT_B, t, COL_TEXT_MID);
    } else {
        t[0] = 0; cat(t, "CPU "); u_text((uint32_t)plat_cpu_pct(), u); cat(t, u); cat(t, "%");
        cv_text((240 - text_w(&FONT_L, t)) / 2, 8, &FONT_L, t, COL_TEXT_HI);
        t[0] = 0; cat(t, "XRUNS "); u_text((uint32_t)plat_xruns(), u); cat(t, u);
        cv_text((240 - text_w(&FONT_M, t)) / 2, 50, &FONT_M, t, COL_TEXT_MID);
        cv_text((240 - text_w(&FONT_B, fact_arm ? "FACTORY ARMED: TURN K4" : "FACTORY: K1 RIGHT, K4")) / 2, 96, &FONT_B,
                fact_arm ? "FACTORY ARMED: TURN K4" : "FACTORY: K1 RIGHT, K4", fact_arm ? COL_CLIP : COL_TEXT_DIM);
    }
    cv_blit(0, 62);
}

static void draw_slots(void)
{
    char t[28], u[12], hdr_r[16];
    int k, armed = slot_load >= 0 && mc_running();
    const char *st = slot_said;
    uint16_t accent = armed ? COL_ARM : COL_MASTER;
    hdr_r[0] = 0;
    if (shown_tick >= 0 && mc_running()) {
        cat(hdr_r, "BAR "); u_text((uint32_t)shown_tick / 96u + 1u, u); cat(hdr_r, u); cat(hdr_r, ".");
        u_text((uint32_t)shown_tick / 24u % 4u + 1u, u); cat(hdr_r, u);
    } else cat(hdr_r, "SLOTS");
    t[0] = 0;
    if (armed) { cat(t, "LOADS AT BAR "); u_text((uint32_t)slot_bar + 1u, u); cat(t, u); }
    else if (slot_store >= 0) cat(t, "STORES AT STOP");
    else if (st[0]) cat(t, st);
    else cat(t, (slot_full >> slot_cur & 1u) ? "SAVED SLOT" : "EMPTY SLOT");

    cv_begin(240, 134, COL_BG);
    {   /* big 7-segment digit (y = 4..68) */
        static const uint8_t SEG[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
        const int32_t w = 42, h = 64, th = 9, x = (240 - w) / 2, y = 4, m = y + (h - th) / 2;
        uint32_t g = SEG[slot_cur + 1];
        uint16_t c = armed ? COL_ARM : slot_store >= 0 ? COL_SFX : (slot_full >> slot_cur & 1u) ? COL_TEXT_HI : COL_TEXT_DIM;
        if (g & 0x01u) cv_rect(x, y, w, th, c);
        if (g & 0x02u) cv_rect(x + w - th, y, th, h / 2 + th / 2, c);
        if (g & 0x04u) cv_rect(x + w - th, m, th, h - (m - y), c);
        if (g & 0x08u) cv_rect(x, y + h - th, w, th, c);
        if (g & 0x10u) cv_rect(x, m, th, h - (m - y), c);
        if (g & 0x20u) cv_rect(x, y, th, h / 2 + th / 2, c);
        if (g & 0x40u) cv_rect(x, m, w, th, c);
    }
    if (armed && shown_tick >= 0) {               /* quantized load countdown bar */
        int32_t prog = (shown_tick % 96) * 160 / 96;
        cv_rect(40, 73, 160, 6, COL_SURF2);
        cv_rect(40, 73, prog, 6, COL_ARM);
    }
    /* symmetric 8 numbered tiles: x = 10 + k * 28, w = 24 -> 10..230 */
    for (k = 0; k < NSLOT; k++) {
        int32_t x = 10 + k * 28;
        int full = (slot_full >> k) & 1u, sel = k == slot_cur;
        uint16_t c = sel ? COL_ARM : COL_BORDER;
        char d[2]; d[0] = (char)('1' + k); d[1] = 0;
        if (sel) cv_rect(x + 7, 83, 10, 3, COL_ARM);
        if (full) {
            cv_rect(x, 89, 24, 40, sel ? COL_ARM : COL_TEXT_HI);
            cv_text(x + (24 - text_w(&FONT_B, d)) / 2, 101, &FONT_B, d, COL_BG);
        } else {
            cv_rect(x, 89, 24, 2, c); cv_rect(x, 127, 24, 2, c);
            cv_rect(x, 89, 2, 40, c); cv_rect(x + 22, 89, 2, 40, c);
            cv_text(x + (24 - text_w(&FONT_B, d)) / 2, 101, &FONT_B, d, sel ? COL_ARM : COL_TEXT_MID);
        }
        if (k == slot_now)                        /* (the one playing: a bar under it) */
            cv_rect(x, 130, 24, 3, COL_BREAK);
    }
    cv_blit(0, 62);
    draw_top_band("PRESET", 0, 1, hdr_r, t, "SAVE+KEY", accent, 0, 0);
    cv_begin(240, 44, COL_SURF1);
    cv_rect(0, 0, 240, 1, COL_BORDER);
    cv_text(10, 14, &FONT_B, "KEY/SEL load", COL_TEXT_HI);
    cv_text(230 - text_w(&FONT_B, "SAVE+KEY store"), 14, &FONT_B, "SAVE+KEY store", accent);
    cv_blit(0, 196);
}

static void draw_pop(void)                        /* the large message (pop): two lines, the screen its own */
{
    const felucca_font_t *f;
    cv_begin(240, 120, C_BLACK);
    f = fit_font(pop_t[0], 232);
    cv_text((240 - text_w(f, pop_t[0])) / 2, 14, f, pop_t[0], C_WHITE);
    f = fit_font(pop_t[1], 232);
    cv_text((240 - text_w(f, pop_t[1])) / 2, 66, f, pop_t[1], C_HI);
    cv_blit(0, 60);
}

/* HOME held: the controls of the page it came from, a line each (the control, what it does there) */
static void draw_map(void)
{
    static const char *const ALL[][2] = {{"SELECT", "section"}, {"ALGO", "page"}, {"PRESET", "scene slots"},
                                         {"SAVE", "scenes"}, {"FX LFO", "effects"}};
    const char *L[10][2];
    int n = 0, i, h, sc = sec_of(home_from);
    if (sc == SC_SLOTS) {
        L[n][0] = "KEY / SEL", L[n++][1] = "load at bar";
        L[n][0] = "SAVE+KEY", L[n++][1] = "store there";
        L[n][0] = "SAVE hold", L[n++][1] = "store picked";
        L[n][0] = "PRESET", L[n++][1] = "pick a slot";
    } else if (home_from == PG_BRKP) {
        L[n][0] = "WHITE", L[n++][1] = "pick a step";
        L[n][0] = "WHITE+K1", L[n++][1] = "step pitch";
        L[n][0] = "K2", L[n++][1] = "bar pitch";
        L[n][0] = "K3  K4", L[n++][1] = "mode, tail";
        L[n][0] = "SEL tap", L[n++][1] = "bar 1 / 2";
        L[n][0] = "OCT - +", L[n++][1] = "12 down / up";
        L[n][0] = "OCT both", L[n++][1] = "0 (1s clear)";
    } else if (sc == SC_MIX) {
        L[n][0] = "WHITE 1-5", L[n++][1] = "mute a part";
        L[n][0] = "SEL tap", L[n++][1] = "strips 1-4 / 2-5";
        L[n][0] = "K1-K4", L[n++][1] = "levels, sends";
    } else if (sc == SC_GLO) {
        L[n][0] = "K1", L[n++][1] = "clock INT/SYNC";
        L[n][0] = "K3", L[n++][1] = "preset load bars";
        L[n][0] = "ALGO", L[n++][1] = "factory, CPU";
    } else {
        int p = sc == SC_BASS ? P_BASS : sc == SC_HITS ? P_HITS : sc == SC_PADS ? P_PADS : sc == SC_LAYER ? P_BRK2 : P_BREAK;
        L[n][0] = "WHITE", L[n++][1] = p == P_BASS ? "bass lines" : p == P_HITS ? "sfx patterns" : p == P_PADS ? "pad patterns" : p == P_BRK2 ? "break 2" : "breaks";
        L[n][0] = "BLACK", L[n++][1] = "variations";
        if (sc == SC_BASS || sc == SC_PADS || sc == SC_BREAK || sc == SC_LAYER)
            L[n][0] = "OCT - +", L[n++][1] = sc == SC_BASS ? "bass octave" : sc == SC_PADS ? "pad octave" : "pitch 12 st";
        if (sc == SC_HITS)
            L[n][0] = "OCT - +", L[n++][1] = "pitch 12 st";
        if (home_from == PG_MASTER)
            L[n][0] = "SEL tap", L[n++][1] = "duck mode";
        if (sc == SC_LFO)
            L[n][0] = "SEL tap", L[n++][1] = "lfo 1 / lfo 2";
        if (sc == SC_BASS || sc == SC_PADS || sc == SC_LFO || home_from == PG_REVERB || home_from == PG_MOD || home_from == PG_TONE || home_from == PG_FXV)
            L[n][0] = "SEL+PRE", L[n++][1] = sc == SC_BASS ? "bass sound" : sc == SC_PADS ? "pad sound" : sc == SC_LFO ? "lfo preset" : "mode / color";
        if (sc == SC_BREAK || sc == SC_LAYER || sc == SC_BASS || sc == SC_HITS || sc == SC_PADS)
            L[n][0] = "ENV", L[n++][1] = (sc == SC_BREAK || sc == SC_LAYER) ? "time page" : sc == SC_BASS ? "filter, decay" : "envelope";
        if (home_from != PG_MAIN)
            L[n][0] = "SEL hold", L[n++][1] = "fine knobs";
    }
    for (i = 0; i < 5 && n < 10; i++)
        L[n][0] = ALL[i][0], L[n++][1] = ALL[i][1];
    cv_begin(240, 30, C_BLACK);
    cv_text(8, 5, &FONT_B, "CONTROLS", C_WHITE);
    {
        const char *ht = home_from == PG_MAIN ? "MAIN" : sc == SC_LFO ? (lfo_cur ? "LFO 2" : "LFO 1") : PAGE[home_from].title;
        cv_text(232 - text_w(&FONT_B, ht), 5, &FONT_B, ht, C_GRAY);
    }
    cv_blit(0, 0);
    for (h = 0; h < 2; h++) {                     /* (two halves: the canvas holds less than the screen) */
        cv_begin(240, 90, C_BLACK);
        for (i = h * 5; i < n && i < h * 5 + 5; i++) {
            cv_text(8, 1 + (i - h * 5) * 18, &FONT_B, L[i][0], C_HI);
            cv_text(104, 1 + (i - h * 5) * 18, &FONT_B, L[i][1], C_WHITE);
        }
        cv_blit(0, (uint32_t)(30 + h * 90));
    }
    bottom_bar("let go of HOME", "");
}

static void draw_home(void)
{
    static const char *const PN[NPART] = {"B1", "B2", "BAS", "SFX", "PAD"};
    static const uint8_t MI[NPART] = {MT_BRK, MT_BRK2, MT_BASS, MT_HITS, MT_PADS};
    char t[40], u[16];
    float bpm = mc_bpm();
    uint32_t bpm_i = (uint32_t)(bpm + 0.5f);
    int32_t tk = shown_tick, b = BRK->pat.now, x, k, i;
    int active = act_k >= 0 && act_k < 4 && plat_ms() < act_until;

    /* Strip 1: Clock & Transport Hero (y = 0..51, h = 52) */
    cv_begin(240, 52, COL_SURF1);
    cv_rect(0, 51, 240, 1, COL_BORDER);
    if (mc_count(0) || mc_is_internal()) {
        u_text(bpm_i, u);
        cv_text(8, 2, &FONT_L, u, COL_TEXT_HI);
    } else {
        cv_text(8, 8, &FONT_M, "NO CLK", COL_SFX);
    }
    cv_text(8, 35, &FONT_T, "BPM", COL_TEXT_MID);
    cv_rect(35, 33, 38, 15, COL_SURF2);
    {
        const char *md = mc_is_internal() ? "INT" : "SYNC";
        cv_text(35 + (38 - text_w(&FONT_T, md)) / 2, 35, &FONT_T, md, mc_is_internal() ? COL_BREAK : COL_BASS);
    }
    if (mc_running() && tk >= 0) {
        uint32_t bar = (uint32_t)tk / 96u + 1u, beat = (uint32_t)tk / 24u % 4u + 1u;
        t[0] = 0; u_text(bar, u); cat(t, u); cat(t, "."); u_text(beat, u); cat(t, u);
        cv_text(232 - text_w(&FONT_L, t), 2, &FONT_L, t, beat == 1u ? COL_BREAK : COL_TEXT_HI);
        for (k = 0; k < 4; k++) {
            int on = (uint32_t)(k + 1) == beat;
            cv_rect(136 + k * 25, 34, 21, 7, on ? (k == 0 ? COL_BREAK : COL_TEXT_HI) : COL_SURF2);
        }
        /* 2-bar cycle phase bar */
        cv_rect(136, 44, 46, 3, ((bar - 1u) & 1u) == 0u ? COL_LFO : COL_SURF2);
        cv_rect(186, 44, 46, 3, ((bar - 1u) & 1u) == 1u ? COL_LFO : COL_SURF2);
    } else {
        const char *st = mc_armed() ? "START" : "STOP";
        cv_text(232 - text_w(&FONT_M, st), 8, &FONT_M, st, mc_armed() ? COL_ARM : COL_TEXT_DIM);
        for (k = 0; k < 4; k++)
            cv_rect(136 + k * 25, 34, 21, 7, COL_SURF2);
    }
    cv_blit(0, 0);

    /* Strip 2 + Strip 3 combined in ONE atomic 240x144 canvas (y = 52..195)! */
    cv_begin(240, 144, COL_BG);
    /* Groove Waveform (local y = 0..76) */
    t[0] = 0;
    if (b >= 0) { u_text((uint32_t)b + 1u, u); cat(t, u); cat(t, " "); upper(brk_name((uint32_t)b), u); cat(t, u); }
    cv_text(8, 2, &FONT_B, t, BRK->mute || BRK->pat.rest ? COL_TEXT_DIM : COL_BREAK);
    /* Single highest-priority right status badge (includes Break 2 live status!) */
    t[0] = 0;
    {
        uint16_t bc = COL_TEXT_MID, bg = COL_SURF2;
        if (BRK->pat.next >= 0) {
            cat(t, "> "); upper(brk_name((uint32_t)BRK->pat.next), u); cat(t, u);
            bc = COL_BG; bg = COL_ARM;
        } else if (!BRK2->pat.rest && BRK2->pat.now >= 0) {
            cat(t, "+"); upper(brk_name((uint32_t)BRK2->pat.now), u); cat(t, u);
            bc = BRK2->mute ? COL_TEXT_DIM : COL_BG;
            bg = BRK2->mute ? COL_SURF2 : COL_LAYER;
        } else if ((lfo[0].to < LTO_NONE && lfo[0].oct > 0.0f) || (lfo[1].to < LTO_NONE && lfo[1].oct > 0.0f)) {   /* (LFO 1's, else LFO 2's) */
            static const char *const LS[5] = {"LFO>BAS", "LFO>B1", "LFO>B2", "LFO>DRM", "LFO>PAD"};
            const glfo_t *f = (lfo[0].to < LTO_NONE && lfo[0].oct > 0.0f) ? &lfo[0] : &lfo[1];
            cat(t, LS[f->to < 5u ? f->to : 0u]);
            bc = COL_ARM;
        } else if (BRK->var.now > 0 && b >= 0) {
            upper(pt_kvar_name(b, BRK->var.now - 1), t);
            bc = COL_TEXT_HI;
        } else if (fit_slice) {
            cat(t, "SLICE");
        }
        if (t[0]) {
            int32_t bw = text_w(&FONT_T, t) + 10;
            if (bw > 106) bw = 106;
            cv_rect(232 - bw, 2, bw, 15, bg);
            cv_text(232 - bw + (bw - text_w(&FONT_T, t)) / 2, 4, &FONT_T, t, bc);
        }
    }
    if (wv_for != BRK->pat.now || wv_buf != play_b)
        wave_peaks();
    {
        int32_t act_sl = shown_phase >= 0.0f ? (int32_t)(shown_phase * 16.0f) : -1;
        int muted = BRK->mute || BRK->pat.rest;
        for (x = 0; x < 16; x++)
            cv_rect(x * 15, 20, 1, 54, x % 4 ? COL_GRID : COL_BORDER);
        for (x = 0; x < 240; x++) {
            int32_t sl = x / 15, c = (int32_t)kslice((uint32_t)sl) * 15 + x % 15;
            int32_t lo = wv_lo[c] * 25 / 128, hi = wv_hi[c] * 25 / 128;
            cv_rect(x, 47 - hi, 1, hi - lo + 1, muted ? COL_BORDER : sl == act_sl ? COL_TEXT_HI : COL_BREAK);
        }
        if (shown_phase >= 0.0f)
            draw_playhead((int32_t)(shown_phase * 240.0f), 20, 54);
    }
    cv_rect(0, 76, 240, 1, COL_GRID);

    /* 5-Part Performance Deck matching MIX order 1:1 (B1, B2, BAS, SFX, PAD; local y = 78..137) */
    for (i = 0; i < NPART; i++) {
        int kp = MIX_ORD[i];
        int32_t cx = 2 + i * 48;
        int muted = part[kp].mute || part[kp].db < -30;
        int rest = part[kp].pat.rest;
        float lv = (muted || rest) ? 0.0f : db_frac(fall(MI[i], mt_pk[MI[i]]));
        int multi = (part[kp].pat.set & (part[kp].pat.set - 1u)) != 0u;
        cv_rect(cx, 80, 44, 55, COL_SURF1);
        if (rest) {
            cv_rect(cx, 80, 44, 1, COL_BORDER);
            cv_text(cx + (44 - text_w(&FONT_B, PN[i])) / 2, 84, &FONT_B, PN[i], COL_TEXT_DIM);
            cv_rect(cx + 4, 102, 36, 18, COL_BG);
            cv_text(cx + (44 - text_w(&FONT_T, "REST")) / 2, 105, &FONT_T, "REST", COL_TEXT_DIM);
        } else if (muted) {
            cv_rect(cx, 80, 44, 3, COL_BORDER);
            cv_text(cx + (44 - text_w(&FONT_B, PN[i])) / 2, 84, &FONT_B, PN[i], COL_TEXT_DIM);
            cv_rect(cx + 4, 102, 36, 18, COL_SURF2);
            cv_text(cx + (44 - text_w(&FONT_T, part[kp].mute ? "MUTE" : "OFF")) / 2, 105, &FONT_T,
                    part[kp].mute ? "MUTE" : "OFF", COL_SFX);
        } else {
            int s, segs = (int32_t)(lv * 5.0f + 0.5f);
            cv_rect(cx, 80, 44, 3, lv > 0.85f ? COL_TEXT_HI : PART_COL[kp]);
            cv_text(cx + (44 - text_w(&FONT_B, PN[i])) / 2, 84, &FONT_B, PN[i], PART_COL[kp]);
            for (s = 0; s < 5; s++)
                cv_rect(cx + 6, 118 - s * 4, 32, 3, s < segs ? (s == 4 ? COL_TEXT_HI : PART_COL[kp]) : COL_SURF2);
        }
        t[0] = 'P'; u_text((uint32_t)(part[kp].pat.now >= 0 ? part[kp].pat.now + 1 : 0), t + 1);
        if (multi) cat(t, "+");
        cv_text(cx + 5, 123, &FONT_T, t, muted || rest ? COL_TEXT_DIM : COL_TEXT_MID);
        if (part[kp].var.now > 0 && !rest)
            cv_rect(cx + 35, 126, 5, 5, COL_ARM);
    }
    /* Master Wet FX + Pump glue micro-rail (local y = 139..141) */
    {
        float wet = db_frac(fm_maxf(fm_maxf(fall(MT_DLY, mt_pk[MT_DLY]), fall(MT_REV, mt_pk[MT_REV])), fall(MT_MOD, mt_pk[MT_MOD])));
        float pm = fclamp(fall(NMT + 1, pump_shown_db()) * (1.0f / 24.0f), 0.0f, 1.0f);
        cv_rect(4, 139, 114, 3, COL_SURF2);
        if (wet > 0.02f) cv_rect(4, 139, (int32_t)(wet * 114.0f), 3, COL_FX);
        cv_rect(122, 139, 114, 3, COL_SURF2);
        if (pm > 0.02f) cv_rect(122, 139, (int32_t)(pm * 114.0f), 3, COL_BREAK);
    }
    cv_blit(0, 52);

    /* Strip 4: HOME 4-Knob Dock (K1 TEMPO, K2 BASS, K3 BRK2, K4 BRK1; y = 196..239, h = 44) */
    if (plat_ms() < msg_until) {
        draw_dock(COL_MASTER);
    } else {
        static const uint16_t HKC[4] = {COL_MASTER, COL_BASS, COL_LAYER, COL_BREAK};
        cv_begin(240, 44, COL_SURF1);
        cv_rect(0, 0, 240, 1, COL_BORDER);
        for (k = 0; k < 4; k++) {
            char nm[24], vl[24];
            int32_t num, lo, hi, x = k * 60;
            int is_act = active && act_k == k;
            uint16_t kc = HKC[k];
            box(k, nm, vl, &num, &lo, &hi);
            if (is_act) { cv_rect(x, 1, 60, 43, COL_SURF2); cv_rect(x, 0, 60, 2, kc); }
            if (k) cv_rect(x, 4, 1, 36, COL_BG);
            cv_text(x + (60 - text_w(&FONT_XS, nm + 3)) / 2, 2, &FONT_XS, nm + 3, is_act ? COL_TEXT_HI : COL_TEXT_MID);
            cv_text(x + (60 - text_w(&FONT_B, vl)) / 2, 17, &FONT_B, vl, is_act ? kc : COL_TEXT_HI);
            draw_bar(x + 4, 35, 52, 6, num, lo, hi, k >= 1, is_act ? kc : COL_TEXT_MID, COL_BG);
        }
        cv_blit(0, 196);
    }
}

static void draw(void)
{
    static int over_was;
    int over = map_up ? 3 : (int32_t)(pop_until - plat_ms()) > 0 ? 2 : page == PG_SLOTS ? 1 : 0;
    if (over != over_was) {                       /* (a message, the map, the slots: the screen its own, then back) */
        lcd_fill(0, 0, 240, 240, COL_BG);
        over_was = over;
    }
    if (over == 3)
        draw_map();
    else if (over == 2)
        draw_pop();
    else if (over == 1)
        draw_slots();
    else if (page)
        draw_page();
    else
        draw_home();
}

void app_ui_init(void)
{
    (void)knob_box;
    (void)bottom_knobs;
    (void)bottom_bar;
    touch_on(1);
    lcd_fill(0, 0, 240, 240, COL_BG);
    mc_internal(1, (float)int_bpm);              /* the internal clock at power-on: PLAY plays (GLO's CLOCK: SYNC to a DAW) */
    pre_boot();                                   /* (the settings kept: as they were at power-off) */
    slot_scan();
}
void app_redraw(void) { ui_dirty = 1; }

static void bank_draw_pct(const char *title, uint32_t pct)
{
    char t[16], u[8];
    if (pct > 100u) pct = 100u;
    cv_begin(240, 120, COL_BG);
    cv_text((240 - text_w(&FONT_B, title)) / 2, 18, &FONT_B, title, COL_BREAK);
    cv_rect(20, 52, 200, 16, COL_SURF2);
    if (pct > 0u)
        cv_rect(20, 52, (int32_t)(pct * 2u), 16, COL_BREAK);
    t[0] = 0; u_text(pct, u); cat(t, u); cat(t, "%");
    cv_text((240 - text_w(&FONT_M, t)) / 2, 78, &FONT_M, t, COL_TEXT_HI);
    cv_blit(0, 60);
}
/* a bank's data from the host (after its header, at host offset `at`) into flash at phys(0..bytes), each sector erased
 * as it is reached, the CRCs kept on the way; 0 = done, else the error code (5..7) */
static int bank_stream(uint32_t at, uint32_t bytes, uint32_t (*phys_of)(uint32_t, uint32_t *),
                       uint32_t *data_crc, uint32_t *file_crc, const char *title)
{
    uint8_t chunk[512];
    uint32_t pos, last_sec = 0xFFFFFFFFu, last_pct = 999u;
    bank_draw_pct(title, 0u);
    for (pos = 0; pos < bytes; ) {
        uint32_t take = bytes - pos, sub = 0, pct;
        if (take > 512u) take = 512u;
        if (plat_host_read(at + pos, chunk, take) != 0) return 5;
        *data_crc = brkb_crc_step(*data_crc, chunk, take);
        *file_crc = brkb_crc_step(*file_crc, chunk, take);
        while (sub < take) {
            uint32_t avail = 0, phys = phys_of(pos + sub, &avail);
            uint32_t sec = phys & ~0xFFFu;
            uint32_t step = take - sub;
            if (step > avail) step = avail;
            if (step > (sec + 4096u) - phys) step = (sec + 4096u) - phys;
            if (sec != last_sec) {
                if (plat_data_erase(sec) != 0) return 6;
                last_sec = sec;
            }
            if (plat_data_write(phys, chunk + sub, step) != 0) return 7;
            sub += step;
        }
        pos += take;
        pct = pos * 100u / bytes;
        if (pct >= last_pct + 2u || pct == 100u || last_pct == 999u) {
            bank_draw_pct(title, pct);
            last_pct = pct;
        }
    }
    return 0;
}
static void bank_ack(int err, const char *what)  /* the host's last read: OK, or FAIL | the error code */
{
    uint8_t ack[8];
    plat_host_patience(1000u, 3000u);
    plat_host_read(err ? BRKB_FAIL_ADDR | (uint32_t)(err & 0xFF) : BRKB_OK_ADDR, ack, 8u);
    pop(what, err ? "LOAD FAILED" : "LOADED", 1800u);
}
static void brkb_restage(void)                    /* the breaks playing, from the bank now in flash */
{
    int cur = BRK->pat.now >= 0 ? BRK->pat.now : 0;
    int cur2 = BRK2->pat.now;
    BRK->pat.next = -1; BRK->pat.now = -1;
    BRK2->pat.next = -1; BRK2->pat.now = -1;
    stage_owner = -1; pend_ready = 0; pend2_ready = 0; stage_turn = 0;
    choose((uint32_t)cur);
    if (cur2 >= 0 && !BRK2->pat.rest) choose2((uint32_t)cur2);
    wv_for = -1; wv2_for = -1;
}
static void brkb_upload(uint32_t total_len, uint32_t want_crc)
{
    uint32_t data_crc = 0xFFFFFFFFu, file_crc;
    brkb_hdr_t hdr;
    int err = 0;
    if (total_len < (uint32_t)sizeof hdr + 16u || total_len > (uint32_t)sizeof hdr + BRKB_MAX_DATA) { err = 1; goto done; }
    plat_host_patience(2000u, 180000u);
    if (plat_host_read(0u, (uint8_t *)&hdr, (uint32_t)sizeof hdr) != 0) { err = 2; goto done; }
    if (!brkb_hdr_valid(&hdr) || (uint32_t)sizeof hdr + hdr.data_bytes != total_len) { err = 3; goto done; }
    lcd_fill(0, 0, 240, 240, COL_BG);
    brkb = 0;                                     /* invalidate old header first so interrupted upload never reads junk */
    if (plat_data_erase(BRKB_HDR_SEC) != 0) { err = 4; goto done; }
    file_crc = brkb_crc_step(0xFFFFFFFFu, (const uint8_t *)&hdr, (uint32_t)sizeof hdr);
    err = bank_stream((uint32_t)sizeof hdr, hdr.data_bytes, brkb_phys, &data_crc, &file_crc, "LOADING BREAK BANK");
    if (err) goto done;
    if (~data_crc != hdr.data_crc || ~file_crc != want_crc) { err = 8; goto done; }
    if (plat_data_write(BRKB_HDR_SEC, &hdr, (uint32_t)sizeof hdr) != 0) { err = 9; goto done; }
done:
    brkb_scan();
    if (!err && !brkb) err = 10;
    brkb_restage();
    bank_ack(err, "BREAK BANK");
}
static uint32_t patb_phys(uint32_t off, uint32_t *avail)
{
    if (avail) *avail = PATB_MAX_DATA - off;
    return PATB_DATA + off;
}
static void patb_upload(uint32_t total_len, uint32_t want_crc)
{
    uint32_t data_crc = 0xFFFFFFFFu, file_crc;
    patb_hdr_t hdr;
    int err = 0;
    if (total_len < (uint32_t)sizeof hdr || total_len > (uint32_t)sizeof hdr + PATB_MAX_DATA) { err = 1; goto done; }
    plat_host_patience(2000u, 60000u);
    if (plat_host_read(0u, (uint8_t *)&hdr, (uint32_t)sizeof hdr) != 0) { err = 2; goto done; }
    if (!patb_hdr_ok(&hdr) || (uint32_t)sizeof hdr + hdr.data_bytes != total_len) { err = 3; goto done; }
    lcd_fill(0, 0, 240, 240, COL_BG);
    patb_builtin();                               /* nothing plays from the flash while it is rewritten */
    stab_chords_extra(pt_chord, 0u);
    bass_for_var = -1, stab_for_var = -1, sfx_for_var = -1;
    if (plat_data_erase(PATB_HDR_SEC) != 0) { err = 4; goto done; }
    file_crc = brkb_crc_step(0xFFFFFFFFu, (const uint8_t *)&hdr, (uint32_t)sizeof hdr);
    if (hdr.data_bytes)
        err = bank_stream((uint32_t)sizeof hdr, hdr.data_bytes, patb_phys, &data_crc, &file_crc, "LOADING PATTERNS");
    if (err) goto done;
    if (~data_crc != hdr.data_crc || ~file_crc != want_crc) { err = 8; goto done; }
    if (plat_data_write(PATB_HDR_SEC, &hdr, (uint32_t)sizeof hdr) != 0) { err = 9; goto done; }
done:
    patb_load();
    if (!err && !patb) err = 10;
    bank_ack(err, "PATTERNS");
}
void app_usb_cmd(const uint8_t *d, uint32_t n)    /* a bank upload: breaks (BRKB_CMD) or patterns (PATB_CMD) */
{
    uint8_t ack[8];
    int brk;
    if (n != 19u || (d[2] != BRKB_CMD && d[2] != PATB_CMD))
        return;
    brk = d[2] == BRKB_CMD;
    if (rd32(d + 6) != (brk ? BRKB_MAGIC : PATB_MAGIC))
        return;
    if (mc_running()) {
        if (mc_is_internal())
            mc_int_run(0);
        else {
            plat_host_patience(500u, 2000u);
            plat_host_read(BRKB_FAIL_ADDR | 10u, ack, 8u);
            pop("STOP DAW", brk ? "TO LOAD BREAKS" : "TO LOAD PATTERNS", 1600u);
            return;
        }
    }
    if (brk)
        brkb_upload(rd32(d + 10), rd32(d + 14));
    else
        patb_upload(rd32(d + 10), rd32(d + 14));
    lcd_fill(0, 0, 240, 240, COL_BG);
    ui_dirty = 1;
}
void app_frame(void)
{
    static uint32_t last;
    uint32_t now = plat_ms();
    input();
    pre_keep();
    ped_keep();
    slot_poll();
    if (ui_dirty || now - last >= 40u) {
        ui_dirty = 0;
        last = now;
        draw();
    }
}

#ifdef PLAT_HOST
int pad_notes_max;
uint32_t pad_tp_max, pad_tp_sum, pad_blocks;
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "sqcur"))                   /* STEPS (#47) */
        *got = sq_cur + 1;
    else if (!strcmp(what, "sqslice"))
        *got = (int)sq_slice(sq_cur) + 1;
    else if (!strcmp(what, "sqpitch"))
        *got = bp_st[0][sq_cur] == bp_st[1][sq_cur] ? bp_st[0][sq_cur] : 99;
    else if (!strcmp(what, "sqgate"))             /* the gate, 1..8 eighths of the step; the level's cut, 0..7 */
        *got = 8 - (int)(sq_gl(sq_cur) >> 4);
    else if (!strcmp(what, "sqlevel"))
        *got = (int)(sq_gl(sq_cur) & 7u);
    else if (!strcmp(what, "sqmoved"))
        *got = (int)__builtin_popcount(sq_moved());
    else if (!strcmp(what, "kslice"))             /* what Break 1 plays at the step picked */
        *got = (int)kslice(sq_cur) + 1;
    else if (!strcmp(what, "pedn"))
        *got = (int)ped_kcount();
    else if (!strcmp(what, "pedsaved"))
        *got = (int)ped_saved;
    else if (!strcmp(what, "break"))
        *got = BRK->pat.now;
    else if (!strcmp(what, "run"))
        *got = mc_running();
    else if (!strcmp(what, "bassvar"))
        *got = BAS->var.now;
    else if (!strcmp(what, "breakvar"))
        *got = BRK->var.now;
    else if (!strcmp(what, "bassline"))
        *got = BAS->pat.now;
    else if (!strcmp(what, "padpat"))
        *got = part[P_PADS].pat.now;
    else if (!strcmp(what, "padvar"))
        *got = part[P_PADS].var.now;
    else if (!strcmp(what, "padsound"))
        *got = stab_pre;
    else if (!strcmp(what, "sfxpat"))
        *got = part[P_HITS].pat.now;
    else if (!strcmp(what, "sfxvar"))
        *got = part[P_HITS].var.now;
    else if (!strcmp(what, "sfxrest"))
        *got = part[P_HITS].pat.rest;
    else if (!strcmp(what, "sfxon"))
        *got = sfx.on;
    else if (!strcmp(what, "lfoto"))              /* (the LFO the pages edit: lfocur) */
        *got = LE->to;
    else if (!strcmp(what, "lfocur"))
        *got = lfo_cur;
    else if (!strcmp(what, "basscut"))
        *got = (int)(edited()->cut + 0.5f);
    else if (!strcmp(what, "padcut"))
        *got = (int)(stab.p.cut + 0.5f);
    else if (!strcmp(what, "padrez"))
        *got = (int)(stab.p.q * 10.0f + 0.5f);
    else if (!strcmp(what, "sfxcut"))
        *got = (int)(sfx_edited()->cut + 0.5f);
    else if (!strcmp(what, "lfocut"))
        *got = (int)(LE->base + 0.5f);
    else if (!strcmp(what, "bassxmul"))
        *got = (int)(bass.xmul * 1000.0f + 0.5f);
    else if (!strcmp(what, "padlfooct"))
        *got = (int)(stab.xoct * 1000.0f + 0.5f);
    else if (!strcmp(what, "lfobrk1hz"))
        *got = (int)(lfo_shown_hz[0] + 0.5f);
    else if (!strcmp(what, "lfopre"))
        *got = LE->pre;
    else if (!strcmp(what, "page"))
        *got = page;
    else if (!strcmp(what, "padrest"))
        *got = part[P_PADS].pat.rest;
    else if (!strcmp(what, "breakrest"))
        *got = BRK->pat.rest;
    else if (!strcmp(what, "presetkept"))        /* the times the settings were kept in the flash */
        *got = pre_saved;
    else if (!strcmp(what, "presetload")) {      /* the kept one put in, taken again: the same (1) */
        static uint8_t a[PRE_MAX], c[PRE_MAX];
        int n = plat_store_load(OBJ_STATE, a, PRE_MAX);
        uint32_t m;
        *got = n > 0 && pre_put(a, (uint32_t)n, PUT_ALL);
        m = pre_take(c);
        *got = *got && m == (uint32_t)n && !memcmp(a, c, m);
    } else if (!strcmp(what, "presetsize"))
        *got = (int)pre_take(pre_io);
    else if (!strcmp(what, "padnotes"))          /* the most pad notes sounding at once since last asked */
        *got = pad_notes_max, pad_notes_max = 0;
    else if (!strcmp(what, "padtp"))             /* the pads' most time in a block (host ticks), since asked */
        *got = (int)pad_tp_max, pad_tp_max = 0;
    else if (!strcmp(what, "padavg"))
        *got = pad_blocks ? (int)(pad_tp_sum / pad_blocks) : 0, pad_tp_sum = pad_blocks = 0;
    else if (!strcmp(what, "slots"))             /* bit k: slot k holds settings */
        *got = (int)slot_full;
    else if (!strcmp(what, "slot"))              /* the slot picked (1..8) */
        *got = slot_cur + 1;
    else if (!strcmp(what, "slotload"))          /* the slot loading (1..8), 0 none */
        *got = slot_load + 1;
    else if (!strcmp(what, "bpm"))
        *got = (int)int_bpm;
    else if (!strcmp(what, "mute"))              /* the muted parts: bits 0 break, 1 bass, 2 SFX, 3 pads, 4 layer */
        *got = BRK->mute | BAS->mute << 1 | part[P_HITS].mute << 2 | part[P_PADS].mute << 3 | BRK2->mute << 4;
    else if (!strcmp(what, "layer"))
        *got = BRK2->pat.now;
    else if (!strcmp(what, "layervar"))
        *got = BRK2->var.now;
    else if (!strcmp(what, "layerrest"))
        *got = BRK2->pat.rest;
    else if (!strcmp(what, "layerhpf"))
        *got = (int)(l2_hpf + 0.5f);
    else if (!strcmp(what, "layertight"))
        *got = (int)l2_tight;
    else if (!strcmp(what, "layerpitch"))
        *got = (int)l2_pitch;
    else if (!strcmp(what, "layerpan"))
        *got = (int)l2_pan;
    else if (!strcmp(what, "layerbars"))
        *got = (int)l2_bars_i;
    else if (!strcmp(what, "layerxf"))
        *got = (int)l2_xf_ms;
    else if (!strcmp(what, "b1hpf"))
        *got = (int)(b1_hpf + 0.5f);
    else if (!strcmp(what, "b1tight"))
        *got = (int)b1_tight;
    else if (!strcmp(what, "b1pitch"))
        *got = (int)b1_pitch;
    else if (!strcmp(what, "b1pan"))
        *got = (int)b1_pan;
    else if (!strcmp(what, "mixwin"))
        *got = (int)mix_win;
    else if (!strcmp(what, "brk2mod"))
        *got = (int)part[P_BRK2].send[FX_MOD];
    else if (!strcmp(what, "sfxrev"))
        *got = (int)part[P_HITS].send[FX_REV];
    else if (!strcmp(what, "bassrest"))
        *got = BAS->pat.rest;
    else if (!strcmp(what, "slotnow"))           /* the slot loaded last (1..8), 0 none */
        *got = slot_now + 1;
    else if (!strcmp(what, "ledlit"))            /* the buttons lit (bits B_*) */
        *got = (int)led_lit;
    else if (!strcmp(what, "leddim"))            /* the buttons glowing (doing something here) */
        *got = (int)led_dim;
    else if (!strcmp(what, "bassoct"))
        *got = bass_oct;
    else if (!strcmp(what, "padoct"))
        *got = pad_oct;
    else if (!strcmp(what, "sfxpitch"))
        *got = sfx_pitch;
    else if (!strcmp(what, "clock"))             /* 1 the internal clock, 0 SYNC */
        *got = mc_is_internal();
    else if (!strcmp(what, "factarm"))
        *got = fact_arm;
    else if (!strcmp(what, "bpst"))              /* the PITCH page: the picked step's pitch, in the bar shown */
        *got = bp_st[bp_eb][bp_cur];
    else if (!strcmp(what, "bpbar"))
        *got = bp_bar[bp_eb];
    else if (!strcmp(what, "bpany"))
        *got = bp_any;
    else if (!strcmp(what, "bpcur"))
        *got = bp_cur + 1;
    else if (!strcmp(what, "bpeb"))
        *got = bp_eb + 1;
    else if (!strcmp(what, "bpsum"))             /* every step of both bars, summed */
    { int i, a = 0; for (i = 0; i < 32; i++) a += bp_st[i >> 4][i & 15]; *got = a; }
    else if (!strcmp(what, "bptail"))            /* upward pitch tail: 0 CUT, 1 RUN */
        *got = bp_tail;
    else if (!strcmp(what, "bpmode"))            /* the break's voice: 0 S950, 1 CLEAN */
        *got = bp_mode;
    else if (!strcmp(what, "dlylo"))             /* the delays' low cut (0..127) and the delay's tone */
        *got = dly_lo;
    else if (!strcmp(what, "sdlylo"))
        *got = sdly_lo;
    else if (!strcmp(what, "dlytone"))
        *got = fx_kn[FX_DLY][3];
    else if (!strcmp(what, "sdlytone"))
        *got = fx_kn[FX_SDLY][3];
    else if (!strcmp(what, "map"))               /* HOME held: the controls map up */
        *got = map_up;
    else if (!strcmp(what, "pop"))               /* a large message up */
        *got = (int32_t)(pop_until - plat_ms()) > 0;
    else if (!strcmp(what, "bassshift"))
        *got = bass.shift;
    else if (!strcmp(what, "padkey"))
        *got = stab.key;
    else
        return 0;
    return 1;
}
#endif
