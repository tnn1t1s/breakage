/* SPDX-License-Identifier: MPL-2.0 */
/* Breakage: 16 one-bar breaks on the white keys, looped in time with MIDI clock over USB (the shared
 * midiclock), with bass, jungle FX, dub chord stabs, mixer, FX bus, and 3-stage LFO.
 * Built on fm1-base; keeps its settings and 8 preset slots in flash (OBJ_STATE, OBJ_SLOT0..7). */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "BREAKAGE"
#define APP_SPLASH_RGB RGB(38, 166, 154)
#define APP_BLOCK 256u
#define FM1B_UAC_DEEP 1                  /* 4 KB UAC ring in .pool: glitch-free USB recording even under load */
#define APP_TOUCH                        /* the keys (lib/touch.h) */
#define APP_TICK                         /* app_tick: MIDI in, read 1,000 times a second and time-stamped */
void app_tick(void);
#define APP_SYSEX                        /* app_sysex: the Mac's commands (tools/breakage_ctl.py, shared/wire.c) */
int app_sysex(const uint8_t *p, uint32_t n);
#define APP_USB_CMD                      /* app_usb_cmd: break-bank upload over USB-MIDI (tools/breakage_bank.py) */
void app_usb_cmd(const uint8_t *d, uint32_t n);
#define APP_WEB                          /* app/web.c: the browser emulator loads a break bank (app/web/emu/app.js) */

enum { OBJ_PANEL, OBJ_BLE, OBJ_STATE, OBJ_SLOT0, OBJ_NOBJ = OBJ_SLOT0 + 8 };   /* platform calibration/BLE records,
                                                    * saved settings (app.c pre_keep), and 8 PRESET slots (slot_*) */
#define APP_STORE_MAP {0xDC000u, 0xDE000u, 0xD2000u, 0xC2000u, 0xC4000u, 0xC6000u, 0xC8000u, 0xCA000u, 0xCC000u, \
                       0xCE000u, 0xD0000u}

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
#define APP_REDRAW                       /* app_redraw: screen mirror asks for a full redraw */
void app_redraw(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
