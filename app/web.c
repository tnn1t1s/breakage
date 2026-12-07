/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage's own exports for the browser emulator (included by fm1-base's web/emu/emu_web.c when app.h defines APP_WEB,
 * in the same unit as app.c, so the app's statics are in reach). What the FM-1 gets over USB-MIDI, the page gets
 * here (app/web/emu/app.js, app_worklet.js):
 *   a break bank (.brkb)  the way tools/breakage_bank.py loads one on the FM-1 (app_usb_cmd), but straight into the
 *                         simulated flash: the page writes the file to web_bank_buf and calls web_bank_load(n).
 *                         0 = loaded; otherwise the step that failed (as app_usb_cmd's err; 10: synced to a DAW and
 *                         running, which the FM-1 refuses too; 11: no bank found after the write)
 *   SysEx                 the Mac's commands (shared/wire.c, tools/breakage_ctl.py) from a Web MIDI input: the bytes
 *                         between F0 and F7 in web_app_sx_buf, then web_app_sysex(n); as main_fm1.c hands a frame on
 *                         (the screen reader's first, then the app's). The answers (plat_sysex_send) have no way out of
 *                         the host build, so the asking commands (0x10 state, 0x5A preset) answer nothing here
 *   presets (BRG1)        what tools/breakage_preset.py save / load move over SysEx (0x5A, 0x5B + 0x5C): the settings
 *                         now into web_preset_buf (web_preset_take: its length, 0 none), or a preset written there
 *                         put into the unit (web_preset_put(n): 1 taken, 0 refused, nothing changed)
 * (MIDI clock comes in through fm1-base's web_midi_in, the dim lights out through its web_dim_buttons / web_dim_keys.) */

/* ---- the break bank */
static uint8_t web_bank[sizeof(brkb_hdr_t) + BRKB_MAX_DATA];

__attribute__((used, visibility("default"))) uint8_t *web_bank_buf(void) { return web_bank; }
__attribute__((used, visibility("default"))) uint32_t web_bank_max(void) { return (uint32_t)sizeof web_bank; }

static void web_bank_rechoose(void)               /* as app_usb_cmd's end: the playing breaks again, from the bank now */
{
    int cur = BRK->pat.now >= 0 ? BRK->pat.now : 0;
    int cur2 = BRK2->pat.now;
    BRK->pat.next = -1; BRK->pat.now = -1;
    BRK2->pat.next = -1; BRK2->pat.now = -1;
    stage_owner = -1; pend_ready = 0; pend2_ready = 0;
    choose((uint32_t)cur);
    if (cur2 >= 0 && !BRK2->pat.rest) choose2((uint32_t)cur2);
    wv_for = -1; wv2_for = -1;
}

static int web_bank_write(uint32_t n, int *touched)
{
    brkb_hdr_t hdr;
    const uint8_t *data = web_bank + sizeof hdr;
    uint32_t pos = 0, last_sec = 0xFFFFFFFFu;
    if (n < (uint32_t)sizeof hdr + 16u || n > (uint32_t)sizeof web_bank)
        return 1;
    memcpy(&hdr, web_bank, sizeof hdr);
    if (!brkb_hdr_valid(&hdr) || (uint32_t)sizeof hdr + hdr.data_bytes != n)
        return 3;
    if (~brkb_crc_step(0xFFFFFFFFu, data, hdr.data_bytes) != hdr.data_crc)
        return 8;                                 /* (checked before the flash is touched: the old bank stays) */
    *touched = 1;
    brkb = 0;                                     /* (as the FM-1: the old header gone first) */
    if (plat_data_erase(BRKB_HDR_SEC) != 0)
        return 4;
    while (pos < hdr.data_bytes) {
        uint32_t avail = 0, phys = brkb_phys(pos, &avail);
        uint32_t sec = phys & ~0xFFFu, step = hdr.data_bytes - pos;
        if (step > avail) step = avail;
        if (step > (sec + 4096u) - phys) step = (sec + 4096u) - phys;
        if (!step)
            return 6;
        if (sec != last_sec) {
            if (plat_data_erase(sec) != 0)
                return 6;
            last_sec = sec;
        }
        if (plat_data_write(phys, data + pos, step) != 0)
            return 7;
        pos += step;
    }
    if (plat_data_write(BRKB_HDR_SEC, &hdr, (uint32_t)sizeof hdr) != 0)
        return 9;
    return 0;
}

__attribute__((used, visibility("default"))) int web_bank_load(uint32_t n)
{
    int err, touched = 0;
    if (mc_running()) {                           /* as app_usb_cmd: the internal clock stopped; a DAW's, refused */
        if (!mc_is_internal()) {
            pop("STOP DAW", "TO LOAD BREAKS", 1600u);
            return 10;
        }
        mc_int_run(0);
    }
    err = web_bank_write(n, &touched);
    if (touched) {                                /* (the flash changed: what is there now, or the built-in breaks) */
        brkb_scan();
        if (!err && !brkb)
            err = 11;
        web_bank_rechoose();
    }
    pop("BREAK BANK", err ? "LOAD FAILED" : "LOADED", 1800u);
    ui_dirty = 1;
    return err;
}

/* ---- SysEx in (a Web MIDI input): the screen reader's, else the app's commands */
static uint8_t web_app_sx[512];
__attribute__((used, visibility("default"))) uint8_t *web_app_sx_buf(void) { return web_app_sx; }
__attribute__((used, visibility("default"))) uint32_t web_app_sx_max(void) { return (uint32_t)sizeof web_app_sx; }
__attribute__((used, visibility("default"))) int web_app_sysex(uint32_t n)
{
    if (n > sizeof web_app_sx)
        return 0;
    if (ann_frame(web_app_sx, n, now_ms))
        return 1;
    return app_sysex(web_app_sx, n);
}

/* ---- presets: the BRG1 blob (app/presets/NAME.json's "blob"; tools/brg1.py) */
__attribute__((used, visibility("default"))) uint8_t *web_preset_buf(void) { return pre_io; }
__attribute__((used, visibility("default"))) uint32_t web_preset_max(void) { return (uint32_t)PRE_MAX; }
__attribute__((used, visibility("default"))) uint32_t web_preset_take(void) { return pre_take(pre_io); }
__attribute__((used, visibility("default"))) int web_preset_put(uint32_t n)
{
    int ok = n >= 12u && n <= PRE_MAX && pre_put(pre_io, n, PUT_ALL);   /* (as SysEx 0x5C: all of it, now) */
    pop("PRESET", ok ? "LOADED" : "REFUSED", 1300u);
    ui_dirty = 1;
    return ok;
}
