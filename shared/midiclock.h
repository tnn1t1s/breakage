/* SPDX-License-Identifier: MPL-2.0 */
/* midiclock: follow MIDI clock (24 ticks a beat) for Breakage.
 * Measured with synctest (#12 stage 1): about 4 ms behind the clock, steady, at 90 to 174 BPM.
 *
 *   app_tick (1 kHz, the timer interrupt):   for each MIDI packet in: mc_midi(pkt, plat_ticks24()); then
 *                                            mc_tick(plat_ticks24()) (no clock for 0.5 s: as a Stop)
 *   app_render, once a block:                mc_block(plat_ticks24())
 *   app_render, each sample:                 k = mc_advance(&f): the clock, tick k since bar 1 plus f (0..1);
 *                                            k < 0: not running
 *
 * Start: the next clock tick is bar 1, beat 1. Stop: not running. Continue: on from where it stopped.
 * Include midiclock.c once, in the app's unity build. */
#pragma once
#include <stdint.h>

void mc_midi(uint32_t pkt, uint32_t now);         /* a USB-MIDI packet (status in bits 8..15); others are ignored */
void mc_tick(uint32_t now);
void mc_block(uint32_t now);
int32_t mc_advance(float *frac);                  /* this sample's tick since bar 1 (-1: not running), then on */
int mc_running(void);                             /* 1 running; 0 stopped (or never started) */
int mc_armed(void);                               /* Start seen, waiting for its first tick */
float mc_bpm(void);                               /* the smoothed tempo (0: no clock yet) */
float mc_bpm_steady(void);                        /* jitter-suppressed tempo for delay/FX (fm1-x0x#51) */
uint32_t mc_jitter_us(void);                      /* the last beat's worst tick gap off its average */
uint32_t mc_count(int what);                      /* messages in: 0 clock, 1 Start, 2 Stop, 3 Continue */

/* the internal clock (no DAW, or SYNC off): MIDI clock is ignored, the tempo is set here, Start / Stop by hand.
 * mc_internal(1, bpm) switches to it (stopped); mc_int_run(1) starts it from bar 1, (0) stops it. */
void mc_internal(int on, float bpm);
void mc_int_run(int on);
int mc_is_internal(void);
