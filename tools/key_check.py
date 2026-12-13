#!/usr/bin/env python3
"""Key check: every note the bass and the pads play stays in F minor flat 9, whatever the player does (#22).

  uv run --with numpy python tools/key_check.py OUT [--random 300] [--jobs 8]

The key: F natural minor plus G flat, the flat 9 (F Gb G Ab Bb C Db Eb); the pads may also use D, the Dorian 6th
(their chords: Eb maj9, Bb9, F min6/9). Out of key: A, B, E, and D in the bass.
Runs the host simulator (app/build/host/breakage_host; build it with app/tests/run.sh) with BREAKAGE_NOTELOG, which
logs, at each new 16th, the bass note held and every note of every pad chord held (app.c, host_note_log), and checks
each against the key:

  bass       every bass line x variation, pads resting
  pads       every pad pattern x variation over every bass line (plain): the pads follow the bass
  random     both parts playing while keys are tapped at random moments: lines, patterns, variations, two-key sets
             (the pads re-fitting to a bass line that changed under them)

Also flags a note off the semitone grid (detuned by more than 5 cents). OUT gets report.json and a summary.
"""
import argparse
import collections
import concurrent.futures as cf
import json
import os
import random
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "app" / "build" / "host" / "breakage_host"
NAMES = "F Gb G Ab A Bb B C Db D Eb E".split()          # pitch classes from F
IN_KEY = {0, 1, 2, 3, 5, 7, 8, 10}                     # the bass
PAD_KEY = IN_KEY | {9}                                  # the pads add D, the Dorian 6th (as app.c PAD_KEY)
BAR_MS = int(4 * 60000 / 168)                          # the simulator's tempo


def nav(page):                                          # EDIT taps from HOME: bass 3, pads 5
    return ["tap HOME", "wait 80"] + ["tap EDIT", "wait 60"] * page


def pick(pat, var, playing_now=False):
    s = [] if (pat == 0 and playing_now) else [f"tapkey w{pat}", "wait 60"]
    return s + ([f"tapkey b{var - 1}", "wait 60"] if var else [])


def script_bass(line, var):
    return ["wait 300"] + nav(3) + pick(line, var, True) + ["tap PLAY", f"wait {4 * BAR_MS + 200}"]


def script_pads(line, pat, var):
    s = ["wait 300"] + nav(3) + pick(line, 0, True) + nav(5) + pick(pat, var)
    return s + ["tap PLAY", f"wait {4 * BAR_MS + 200}"]


def script_random(seed):
    r = random.Random(seed)
    s = ["wait 300"] + nav(3) + pick(r.randrange(16), 0, True) + nav(5) + pick(r.randrange(16), 0) + ["tap PLAY"]
    for _ in range(24):
        s.append(f"wait {r.randrange(60, 2 * BAR_MS)}")
        s += nav(r.choice((3, 5)))
        kind = r.random()
        if kind < 0.45:
            s += [f"tapkey w{r.randrange(16)}"]
        elif kind < 0.75:
            s += [f"tapkey b{r.randrange(11)}"]
        elif kind < 0.9:                                # a two-key set: held together
            a, b = r.sample(range(16), 2)
            s += [f"key w{a} down", f"key w{b} down", "wait 60", f"key w{a} up", f"key w{b} up"]
        else:                                           # OCT+ / OCT- (octaves only)
            s += [f"tap {r.choice(('OCT+', 'OCT-'))}"]
    return s + [f"wait {2 * BAR_MS}"]


def run(out, name, lines):
    d = out / "runs" / name
    d.mkdir(parents=True, exist_ok=True)
    (d / "s.txt").write_text("\n".join(lines) + "\n")
    env = dict(os.environ, BREAKAGE_NOTELOG=str(d / "notes.txt"))
    subprocess.run([str(HOST), str(d / "s.txt"), str(d)], env=env, capture_output=True, timeout=300)
    bad, n = [], 0
    for row in (d / "notes.txt").read_text().splitlines() if (d / "notes.txt").exists() else []:
        head, _, notes = row.partition(":")
        h = head.split()
        ctx = {"bass_line": int(h[4]) + 1, "bass_var": int(h[5]), "pad_pat": int(h[8]) + 1, "pad_var": int(h[9])}
        for tok in notes.split():
            note = float(tok[1:])
            n += 1
            pc = (round(note) - 5) % 12
            why = []
            if pc not in (IN_KEY if tok[0] == "B" else PAD_KEY):
                why.append(f"{NAMES[pc]} out of key")
            if abs(note - round(note)) > 0.05:
                why.append(f"off the grid by {abs(note - round(note)) * 100:.0f} cents")
            if why:
                bad.append({"part": "bass" if tok[0] == "B" else "pads", "note": note, "pc": NAMES[pc],
                            "why": why, "block": int(h[0]), **ctx})
    return {"name": name, "notes": n, "bad": bad}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", type=Path)
    ap.add_argument("--random", type=int, default=300)
    ap.add_argument("--jobs", type=int, default=8)
    a = ap.parse_args()
    if not HOST.exists():
        sys.exit(f"no {HOST}: build the host simulator first (app/tests/run.sh)")
    out = a.out.resolve()
    jobs = [(f"bass_{l + 1:02d}_v{v:02d}", script_bass(l, v)) for l in range(16) for v in range(12)]
    jobs += [(f"pads_{p + 1:02d}_v{v:02d}_over_bass_{l + 1:02d}", script_pads(l, p, v))
             for l in range(16) for p in range(16) for v in range(12)]
    jobs += [(f"random_{i:03d}", script_random(i)) for i in range(a.random)]
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        res = list(ex.map(lambda j: run(out, *j), jobs))
    (out / "report.json").write_text(json.dumps(res, indent=1))
    for group in ("bass", "pads", "random"):
        rs = [r for r in res if r["name"].startswith(group)]
        bad = [b for r in rs for b in r["bad"]]
        runs_bad = sum(1 for r in rs if r["bad"])
        print(f"{group:7s} {len(rs):5d} runs  {sum(r['notes'] for r in rs):8d} notes  {len(bad):6d} out of key "
              f"in {runs_bad} runs")
        if bad:
            by = collections.Counter((b["part"], b["pc"], b["bass_line"], b["pad_pat"]) for b in bad)
            for (part, pc, bl, pp), c in by.most_common(12):
                print(f"          {part} {pc:2s} x{c:<5d} bass line {bl}, pad pattern {pp}")
    print("report:", out / "report.json")


if __name__ == "__main__":
    main()
