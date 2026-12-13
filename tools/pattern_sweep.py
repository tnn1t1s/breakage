#!/usr/bin/env python3
"""Play every pattern and variation of every part in the host simulator, solo, and flag the bad ones (#22).

  uv run --with numpy --with soundfile python tools/pattern_sweep.py OUT [--parts break,bass,sfx,pads] [--bars 4]

For each part, pattern (white key 1..16) and variation (none, then black keys 1..11) it writes a simulator script,
runs app/build/host/breakage_host (build it first: app/tests/run.sh does), records the part alone (the other strips
muted on MIX) and measures the take. OUT gets the WAVs, report.json and index.html (a page to listen through).

Flags: SILENT (rms below -60 dBFS), CLIP (samples at full scale), HOT (peak above -0.3 dBFS), CLICK (a jump in the
waveform far above its neighbourhood), DC (offset above 1 %), WRONG (the simulator did not land on the pattern or
variation asked for). The firmware ships without sampled breaks, so the break part plays the built-in synth drums:
the slice variations are tested, the break audio is not.
"""
import argparse
import concurrent.futures as cf
import html
import json
import subprocess
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "app" / "build" / "host" / "breakage_host"
BPM = 168                                   # the simulator's boot tempo
PARTS = {                                   # EDIT taps from HOME, MIX strip (white key), the expect names
    "break": (1, 0, "break", "breakvar"),
    "bass": (3, 2, "bassline", "bassvar"),
    "sfx": (4, 3, "sfxpat", "sfxvar"),
    "pads": (5, 4, "padpat", "padvar"),
}
NVAR = 11


def script(part, pat, var, bars, wav):
    taps, strip, pname, vname = PARTS[part]
    s = ["wait 300"] + ["tap EDIT", "wait 80"] * taps
    playing_at_boot = part in ("break", "bass")          # (pattern 0 already on: tapping its key would rest it)
    if not (playing_at_boot and pat == 0):
        s += [f"tapkey w{pat}", "wait 80"]
    if var is not None:                                   # then a black key: that pattern's variation (1-based)
        s += [f"tapkey b{var}", "wait 80"]
    s += [f"expect {pname} {pat}", f"expect {vname} {0 if var is None else var + 1}"]
    s += ["tap EDIT", "wait 80"] * (6 - taps)                         # to MIX (page 20)
    s += ["expect page 20"] + [f"tapkey w{k}\nwait 60" for k in range(5) if k != strip]
    ms = int(bars * 4 * 60000 / BPM)
    s += [f"wav {wav}", "tap PLAY", f"wait {ms}", "tap PLAY", "wait 1200", "wavstop"]
    return "\n".join(s) + "\n"


def measure(path):
    x, fs = sf.read(path, always_2d=True)
    m = x.mean(axis=1)
    peak = float(np.abs(x).max()) if x.size else 0.0
    rms = float(np.sqrt(np.mean(m ** 2))) if m.size else 0.0
    db = lambda v: 20 * np.log10(max(v, 1e-9))
    clip = int(np.sum(np.abs(x) >= 0.999))
    # clicks: a jump in the waveform (second difference, 5 ms windows, the louder channel) at least 4x the largest
    # in the two windows either side: a lone event. (Measured against the local median instead, the edges of bright
    # sounds, saw corners, a laser sweeping high, crackle, counted as clicks: 70 SFX takes the user heard as clean.)
    ch = x[:, int(np.argmax(np.abs(x).max(axis=0)))]
    d2 = np.abs(np.diff(ch, 2))
    w = max(1, int(0.005 * fs))
    n = len(d2) // w * w
    clicks = 0
    if n > 5 * w:
        mx = d2[:n].reshape(-1, w).max(axis=1)
        p = np.pad(mx, 2)
        nb = np.max(np.stack([p[:-4], p[1:-3], p[3:-1], p[4:]]), axis=0)
        clicks = int(np.sum((mx > 0.05) & (mx > 4 * (nb + 1e-4))))
    dc = float(abs(m.mean())) if m.size else 0.0
    return {"peak_db": round(db(peak), 1), "rms_db": round(db(rms), 1), "clip": clip, "clicks": clicks,
            "dc": round(dc, 4), "secs": round(len(x) / fs, 2)}


def run_one(out, part, pat, var, bars):
    name = f"{part}_{pat + 1:02d}_{'v0' if var is None else f'v{var + 1:02d}'}"
    d = out / "runs" / name
    d.mkdir(parents=True, exist_ok=True)
    (d / "s.txt").write_text(script(part, pat, var, bars, f"{name}.wav"))
    r = subprocess.run([str(HOST), str(d / "s.txt"), str(d)], capture_output=True, text=True, timeout=120)
    log = r.stdout + r.stderr
    wav = d / f"{name}.wav"
    res = {"name": name, "part": part, "pat": pat + 1, "var": 0 if var is None else var + 1,
           "wav": str(wav.relative_to(out)) if wav.exists() else None}
    flags = []
    if "FAIL" in log or r.returncode not in (0, 1):
        flags.append("WRONG")
        res["fails"] = [l.strip() for l in log.splitlines() if "FAIL" in l][:4]
    if wav.exists():
        res.update(measure(wav))
        if res["rms_db"] < -60:
            flags.append("SILENT")
        if res["clip"]:
            flags.append("CLIP")
        elif res["peak_db"] > -0.3:
            flags.append("HOT")
        if res["clicks"]:
            flags.append("CLICK")
        if res["dc"] > 0.01:
            flags.append("DC")
    else:
        flags.append("NO WAV")
    res["flags"] = flags
    return res


def same(out, results):
    """SAME: a variation that sounds like its pattern played plain (less than 1 % rms difference)"""
    base = {(r["part"], r["pat"]): r for r in results if r["var"] == 0 and r.get("wav")}
    for r in results:
        b = base.get((r["part"], r["pat"]))
        if not r["var"] or not b or not r.get("wav"):
            continue
        x, _ = sf.read(out / r["wav"])
        y, _ = sf.read(out / b["wav"])
        n = min(len(x), len(y))
        ref = np.sqrt(np.mean(y[:n] ** 2))
        if ref > 1e-6 and np.sqrt(np.mean((x[:n] - y[:n]) ** 2)) < 0.01 * ref:
            r["flags"].append("SAME")


PAGE = """<!doctype html><meta charset=utf-8><title>Breakage pattern sweep</title>
<style>body{font:20px/1.4 system-ui;background:#111;color:#eee;margin:24px}h1{font-size:30px}h2{margin-top:32px}
table{border-collapse:collapse}td,th{padding:6px 10px;border-bottom:1px solid #333;text-align:left}
.f{color:#ff6b6b;font-weight:700}.ok{color:#7bd88f}audio{height:36px;width:320px}</style>
<h1>Breakage pattern sweep</h1><p>%s</p>%s"""


def page(out, results):
    secs = []
    for part in PARTS:
        rows = [r for r in results if r["part"] == part]
        if not rows:
            continue
        bad = sum(1 for r in rows if r["flags"])
        tr = []
        for r in rows:
            fl = " ".join(r["flags"])
            au = f'<audio controls preload=none src="{html.escape(r["wav"])}"></audio>' if r.get("wav") else ""
            tr.append(f'<tr><td>{r["pat"]}</td><td>{r["var"] or "-"}</td><td>{r.get("peak_db", "")}</td>'
                      f'<td>{r.get("rms_db", "")}</td><td class={"f" if fl else "ok"}>{fl or "ok"}</td><td>{au}</td></tr>')
        secs.append(f"<h2>{part}: {len(rows)} takes, {bad} flagged</h2><table><tr><th>pattern</th><th>var</th>"
                    f"<th>peak dB</th><th>rms dB</th><th>flags</th><th></th></tr>{''.join(tr)}</table>")
    n_bad = sum(1 for r in results if r["flags"])
    (out / "index.html").write_text(PAGE % (f"{len(results)} takes, {n_bad} flagged", "".join(secs)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--parts", default=",".join(PARTS))
    ap.add_argument("--bars", type=float, default=4)
    ap.add_argument("--pats", default="1-16")
    ap.add_argument("--jobs", type=int, default=8)
    a = ap.parse_args()
    if not HOST.exists():
        sys.exit(f"no {HOST}: build the host simulator first (app/tests/run.sh)")
    lo, hi = (int(v) for v in a.pats.split("-"))
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    jobs = [(p, k, v) for p in a.parts.split(",") for k in range(lo - 1, hi) for v in [None] + list(range(NVAR))]
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(lambda j: run_one(out, *j, a.bars), jobs))
    same(out, results)
    (out / "report.json").write_text(json.dumps(results, indent=1))
    page(out, results)
    for part in PARTS:
        rows = [r for r in results if r["part"] == part]
        if rows:
            bad = [r for r in rows if r["flags"]]
            print(f"{part:6s} {len(rows):4d} takes  {len(bad):4d} flagged  "
                  + " ".join(sorted({f for r in bad for f in r["flags"]})))
    print(f"page: {out / 'index.html'}")


if __name__ == "__main__":
    main()
