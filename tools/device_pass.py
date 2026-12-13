#!/usr/bin/env python3
"""A listening pass on the FM-1 (#23): one part's patterns (and variations) played in order, each switch confirmed
against the unit's state, xruns logged per step, the audio recorded through an audio interface.

  uv run --with mido --with python-rtmidi --with sounddevice --with soundfile --with numpy \
      python tools/device_pass.py PART OUT [--pats 1-16] [--vars 0] [--bars 4] [--mix solo|full] [--input "Volt 2"]

PART: break, bass, sfx or pads. --vars: variations per pattern, 0 = plain (e.g. 0,4,8,11). --mix solo mutes the
other strips on MIX; full unmutes them all. OUT gets PART_pass.wav (48 kHz) and PART_pass.json (per step: when it
starts in the recording, the state line, new xruns, whether the switch landed).

Switching: a key is tapped about a bar and a half before its step (changes land on the next bar line, two bars for
the bass, pads and SFX lines), then the state is read just after the step begins. A key is tapped again only if the
unit is still on something else two bars later: tapping the key of what is already playing rests it.
"""
import argparse
import json
import re
import sys
import threading
import time
from pathlib import Path

import mido

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "base" / "tools"))
from fm1_wire import ask, text            # noqa: E402

# macOS names the FM-1's port "Felucca"; fm1_remote looks for "FM-1": show it under both names
_outs, _ins, _oo, _oi = mido.get_output_names, mido.get_input_names, mido.open_output, mido.open_input
_alias = lambda names: [f"FM-1 {n}" if "Felucca" in n and "FM-1" not in n else n for n in names]
_real = lambda n: n[5:] if n.startswith("FM-1 Felucca") else n
mido.get_output_names = lambda *a, **k: _alias(_outs(*a, **k))
mido.get_input_names = lambda *a, **k: _alias(_ins(*a, **k))
mido.open_output = lambda n=None, *a, **k: _oo(_real(n) if n else n, *a, **k)
mido.open_input = lambda n=None, *a, **k: _oi(_real(n) if n else n, *a, **k)
import fm1_remote                          # noqa: E402

WHITE = [0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26]
BLACK = [1, 3, 5, 8, 10, 13, 15, 17, 20, 22, 25]
# part: EDIT taps from HOME, its page, its MIX strip key, its bit in the state's mute mask, the state line's word
PARTS = {"break": (1, 1, 0, 0, "break"), "bass": (3, 4, 2, 1, "bass"), "sfx": (4, 7, 3, 2, "sfx"),
         "pads": (5, 14, 4, 4, "pads")}
STRIP_BIT = {0: 0, 1: 4, 2: 1, 3: 2, 4: 3}  # MIX strip key (BRK1, BRK2, BASS, SFX, PADS) -> mute mask bit
NAMES = {"bass": ("bass_data.h", "BASS_LINE_NAME"), "sfx": ("sfx_data.h", "SFX_NAME"),
         "pads": ("stab_data.h", "STAB_PAT_NAME")}


def names(part):
    if part not in NAMES:
        return None
    f, sym = NAMES[part]
    src = (ROOT / "app" / f).read_text()
    body = src[src.index(sym):]
    body = body[body.index("{") + 1:body.index("};")]
    return re.findall(r'"([^"]*)"', body)


def state():
    r = ask(0x10, want=(0x10, 0x11), timeout=5)
    return "\n".join(text(b) for _, b in r) if r else ""


def line(s, word):
    return next((l for l in s.splitlines() if l.startswith(word + " ")), "")


def num(s, word, key):
    w = line(s, word).split()
    return int(w[w.index(key) + 1]) if key in w else None


def on_target(s, part, pat, var, nm):
    l = line(s, PARTS[part][4])
    if not l:
        return None
    hit = l.startswith(f"break {pat + 1} ") if part == "break" else l[len(part) + 1:].startswith(nm[pat] + " ")
    return hit and f" var {var} " in l + " "


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("part", choices=PARTS)
    ap.add_argument("out", type=Path)
    ap.add_argument("--pats", default="1-16")
    ap.add_argument("--vars", default="0")
    ap.add_argument("--bars", type=int, default=4)
    ap.add_argument("--mix", choices=("solo", "full"), default="solo")
    ap.add_argument("--input", default="Volt 2")
    ap.add_argument("--no-record", action="store_true")
    a = ap.parse_args()
    lo, hi = (int(v) for v in a.pats.split("-"))
    steps = [(p, v) for p in range(lo - 1, hi) for v in (int(x) for x in a.vars.split(","))]
    taps, page, strip, _, word = PARTS[a.part]
    nm = names(a.part)
    a.out.mkdir(parents=True, exist_ok=True)

    rem = fm1_remote.FM1()
    go = lambda n: rem.run(["tap", "HOME", "wait", "300"] + ["tap", "EDIT", "wait", "150"] * n)
    s = state()
    if not s:
        sys.exit("no answer from Breakage on the FM-1")
    w = line(s, "int").split()
    bpm = int(w[w.index("bpm") + 1].split("/")[0]) / 10
    bar = 240.0 / bpm
    if num(s, "keys", "page") is None:
        sys.exit("unexpected state: " + line(s, "keys"))
    ask(0x54, [0])                                      # stopped while it is set up
    go(6)
    want = {k for k in range(5) if a.mix == "solo" and k != strip}
    mask = num(state(), "keys", "mute")
    for k in range(5):
        if bool(mask >> STRIP_BIT[k] & 1) != (k in want):
            rem.run(["tapkey", str(WHITE[k]), "release-all", "wait", "150"])
    mask = num(state(), "keys", "mute")
    need = sum(1 << STRIP_BIT[k] for k in want)
    print(f"mute mask {mask} ({a.mix})", flush=True)
    if mask != need:
        sys.exit(f"mute mask {mask}, wanted {need}: the MIX keys did not do what was expected")
    go(taps)
    if num(state(), "keys", "page") != page:
        sys.exit(f"not on the {a.part} page: " + line(state(), "keys"))

    def select(p, v, settle):
        """Put the part on pattern p, variation v; stopped, it lands at once."""
        s = state()
        if on_target(s, a.part, p, v, nm):
            return True
        if not (line(s, word).startswith(f"break {p + 1} ") if a.part == "break" else
                line(s, word)[len(a.part) + 1:].startswith(nm[p] + " ")):
            rem.run(["tapkey", str(WHITE[p]), "release-all"])
            time.sleep(settle)
            s = state()
        cur = num(s, word, "var")
        if cur != v:
            rem.run(["tapkey", str(BLACK[(v if v else cur) - 1]), "release-all"])   # (the playing variation's key: back to plain)
            time.sleep(settle)
        return bool(on_target(state(), a.part, p, v, nm))

    select(*steps[0], 0.3)
    frames, rec = [], None
    if not a.no_record:
        import sounddevice as sd
        rec = sd.InputStream(device=a.input, samplerate=48000, channels=2, latency="high",
                             callback=lambda d, n, t, st: frames.append(d.copy()))
        rec.start()
        time.sleep(0.5)
    rec_t0 = time.monotonic() - (0.5 if rec else 0)
    x0 = num(state(), "keys", "xruns")
    ask(0x54, [1])
    t0 = time.monotonic()
    log = []
    for k, (p, v) in enumerate(steps):
        start = t0 + k * a.bars * bar
        if k:
            while time.monotonic() < start - 1.5 * bar:
                time.sleep(0.01)
            s = state()
            if not on_target(s, a.part, p, v, nm):
                same_pat = (line(s, word).startswith(f"break {p + 1} ") if a.part == "break" else
                            line(s, word)[len(a.part) + 1:].startswith(nm[p] + " "))
                if not same_pat:
                    rem.run(["tapkey", str(WHITE[p]), "release-all"])
                elif v:
                    rem.run(["tapkey", str(BLACK[v - 1]), "release-all"])
                else:
                    rem.run(["tapkey", str(BLACK[num(s, word, 'var') - 1]), "release-all"])
        while time.monotonic() < start + 0.25 * bar:
            time.sleep(0.01)
        s = state()
        landed = on_target(s, a.part, p, v, nm)
        if not landed and a.bars > 2:                   # one more try, once the next two-bar line has passed
            while time.monotonic() < start + 2.25 * bar:
                time.sleep(0.01)
            s = state()
            landed = on_target(s, a.part, p, v, nm)
            if not landed:
                select(p, v, 0)
        while time.monotonic() < start + (a.bars - 0.3) * bar:
            time.sleep(0.02)
        s = state()
        xr = num(s, "keys", "xruns")
        row = {"step": k, "pat": p + 1, "var": v, "rec_start_s": round(start - rec_t0, 2), "landed": bool(landed),
               "state": line(s, word), "xruns_new": (xr - x0) if xr is not None and x0 is not None else None,
               "fx": line(s, "fx")}
        if xr is not None:
            x0 = xr
        log.append(row)
        print(f"{p + 1:2d} v{v:<2d} {row['rec_start_s']:7.2f}s  {'ok  ' if landed else 'MISS'}  xruns +{row['xruns_new']}  "
              f"{row['state']}", flush=True)
    time.sleep(0.3 * a.bars * bar)
    ask(0x54, [0])
    (a.out / f"{a.part}_pass.json").write_text(json.dumps({"bpm": bpm, "mix": a.mix, "steps": log}, indent=1))
    if rec:
        import numpy as np
        import soundfile as sf
        time.sleep(1.5)
        rec.stop()
        rec.close()
        sf.write(a.out / f"{a.part}_pass.wav", np.concatenate(frames), 48000, subtype="PCM_24")
        print("wrote", a.out / f"{a.part}_pass.wav")


if __name__ == "__main__":
    main()
