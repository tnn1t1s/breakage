/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage's own exports for the browser emulator (included by fm1-base's web/emu/emu_web.c when app.h defines APP_WEB,
 * in the same unit as app.c). The page loads a break bank (.brkb) the way tools/breakage_bank.py does on the FM-1,
 * but straight into the simulated flash: it writes the file to web_bank_buf and calls web_bank_load(n).
 * 0 = loaded; otherwise the step that failed (as app_usb_cmd's err). */
static uint8_t web_bank[sizeof(brkb_hdr_t) + BRKB_MAX_DATA];

__attribute__((used, visibility("default"))) uint8_t *web_bank_buf(void) { return web_bank; }
__attribute__((used, visibility("default"))) uint32_t web_bank_max(void) { return (uint32_t)sizeof web_bank; }

__attribute__((used, visibility("default"))) int web_bank_load(uint32_t n)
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
        return 8;
    if (mc_running() && mc_is_internal())
        mc_int_run(0);
    brkb = 0;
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
    brkb_scan();
    if (!brkb)
        return 10;
    {   /* as app_usb_cmd after an upload: the playing breaks again, from the new bank */
        int cur = BRK->pat.now >= 0 ? BRK->pat.now : 0;
        int cur2 = BRK2->pat.now;
        BRK->pat.next = -1; BRK->pat.now = -1;
        BRK2->pat.next = -1; BRK2->pat.now = -1;
        stage_owner = -1; pend_ready = 0; pend2_ready = 0;
        choose((uint32_t)cur);
        if (cur2 >= 0 && !BRK2->pat.rest) choose2((uint32_t)cur2);
        wv_for = -1; wv2_for = -1;
    }
    return 0;
}
