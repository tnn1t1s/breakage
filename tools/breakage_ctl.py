#!/usr/bin/env python3
"""Drive Breakage on the FM-1 from the Mac (its app_sysex; the protocol: tools/fm1_wire.py).

  breakage_ctl.py state              where it is: the break, the knobs, the clock
  breakage_ctl.py break N            the break on white key N (1..16): it comes in at the next bar line
  breakage_ctl.py xfade MS           K1: 0..20 ms
  breakage_ctl.py fit vari|slice     K2
  breakage_ctl.py bars 1/2|1|2       K3
  breakage_ctl.py nudge MS           K4: -20..20 ms
  breakage_ctl.py sync on|off        follow the DAW's clock, or the internal one
  breakage_ctl.py tempo BPM          the internal tempo (40..250)
  breakage_ctl.py play | stop        the internal clock (sync off)
  breakage_ctl.py send SRC SLOT V    a send: SRC break|bass, SLOT delay|reverb|mod, V 0..127
  breakage_ctl.py fxpick SLOT PICK   a slot's effect: 0 chorus 1 delay 2 lofi 3 phaser, 4.. the reverb's modes
                                      (4 plate 5 room 6..8 studio S M L 9 hall 10 half echo 11 space echo
                                      12 chaos echo 13 one echo 14 lush)
  breakage_ctl.py fxknob SLOT K V    a slot's knob K (0..3) to V (0..127)
  breakage_ctl.py master P V         the master's setting P (loomfx.h MS_*: 10 comp, 11 pump, 15 level) to V
  breakage_ctl.py lfo route bass|break|brk2|drums|pads|none | lfo depth TENTHS | lfo preset 0..9   LFO 1
  breakage_ctl.py lfo2 route ... | lfo2 depth TENTHS | lfo2 preset 0..9                    LFO 2 (the same)
"""
import sys

from fm1_wire import ask, text


def main():
    a = sys.argv[1:] or ["state"]
    c = a[0]
    if c == "state":
        r = ask(0x10, want=(0x10, 0x11), timeout=5)
        print("\n".join(text(b) for _, b in r) if r else "no answer (Breakage on the FM-1, on USB?)")
        return
    if c == "break" and len(a) == 2:
        ask(0x50, [max(1, min(16, int(a[1]))) - 1])
    elif c in ("xfade", "fit", "bars", "nudge") and len(a) == 2:
        knob = ("xfade", "fit", "bars", "nudge").index(c)
        v = {"fit": {"vari": 0, "slice": 1}, "bars": {"1/2": 0, "1": 1, "2": 2}}.get(c, {}).get(a[1])
        v = int(a[1]) if v is None else v
        ask(0x51, [knob, v + 64])
    elif c == "sync" and len(a) == 2:
        ask(0x52, [1 if a[1] == "on" else 0])
    elif c == "tempo" and len(a) == 2:
        b = int(float(a[1]))
        ask(0x53, [b // 128, b % 128])
    elif c in ("lfo", "lfo2") and len(a) == 3:   # 0x55 w 4: a 0..2 LFO 1's route, depth, preset; 3..5 LFO 2's
        k = {"route": 0, "depth": 1, "preset": 2}[a[1]]
        routes = {"bass": 0, "break": 1, "brk2": 2, "drums": 3, "pads": 4, "none": 5}
        ask(0x55, [4, k + (3 if c == "lfo2" else 0), routes[a[2]] if k == 0 else int(a[2])])
    elif c in ("send", "fxpick", "fxknob", "master"):
        SL = {"delay": 0, "reverb": 1, "mod": 2}
        sl = lambda s: SL[s] if s in SL else int(s)
        if c == "send":
            ask(0x55, [0, {"break": 0, "bass": 1}[a[1]] * 3 + sl(a[2]), int(a[3])])
        elif c == "fxpick":
            ask(0x55, [1, sl(a[1]), int(a[2])])
        elif c == "fxknob":
            ask(0x55, [2, sl(a[1]) * 4 + int(a[2]), int(a[3])])
        else:
            ask(0x55, [3, int(a[1]), int(a[2])])
    elif c in ("play", "stop"):
        ask(0x54, [1 if c == "play" else 0])
    else:
        sys.exit(__doc__)
    print("sent")


if __name__ == "__main__":
    main()
