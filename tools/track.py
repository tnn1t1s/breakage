#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Play a composed track (or a mix of tracks) on Breakage over USB and record it from the audio interface.

A track is a persona's preset plus changes at bar lines. Each change is a dotted path into the BRG1 IR
("parts.bass.mute", "master.pump", "pad.cut", ...) and changes build up: a section keeps what the last one set.
Each section goes to the unit as a whole preset a moment before its bar line (as tools/arrange.py does).

    track JSON: {"title", "persona", "base": "demo_02_sub_pressure" | path, "bpm": 174,
                 "import": [["demo_02_sub_pressure", "bass.reese"], ...],   # fill whole sound slots first (optional)
                 "set": {path: value, ...},                     # the whole track, before bar 1
                 "sections": [[bar, "name", {path: value}], ...],  # bars count from 0
                 "end": bar, "tail": 8.0}                        # where it stops; the seconds the tails ring after
    mix JSON:   {"title", "bpm": 170, "tracks": ["a.json", "b.json", ...]}   # back to back, one tempo

The two LFOs (#17): "lfo.lfo" / "lfo.l" / "lfo.h" / "lfo.s" and "global.lfo_to" / "global.lfo_oct" /
"global.lfo_base_hz" / "global.lfo_q" / "global.lfo_preset" are LFO 1; "lfo2.*" and "global.lfo2_*" the same of LFO 2
(a base preset without LFO 2: off, as the firmware loads it). The bass sound's own LFO no longer plays: a track that sets
bass.<sound>.lfo / l / h / s / ldepth (and no lfo2 path) has it moved to LFO 2 routed to the bass, section by section:
the sound playing (parts.bass.pat_now, its line_sounds pick or the factory one; or the one sound such a track names),
its threecycle as LFO 2's (a single rate: three equal sine stages at it), DEPTH = log2(1 + ldepth / cut) octaves.

    uv run --with mido --with python-rtmidi --with sounddevice --with soundfile --with numpy \
        python tools/track.py TRACK_OR_MIX.json OUT.wav [--dry]
"""
import copy
import json
import math
import os
import re
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import brg1  # noqa: E402

TPB = 96                     # the unit's ticks a bar

# ---- the bass sound's own LFO (gone from the firmware, #17) as LFO 2 on the bass
BASS_OWN_LFO = ("lfo", "l", "h", "s", "ldepth")
# the factory sounds' cut, lfo, ldepth (app/bass_data.h BASS_SOUND; every one's l, h, s: 4n 8n 16n, sines, 8 4 4)
BASS_FACTORY = {"808": (9000.0, "off", 0.0), "reese": (450.0, "2m", 140.0), "foghorn": (260.0, "off", 0.0),
                "fm": (9000.0, "off", 0.0), "womp": (180.0, "off", 0.0), "wobble": (150.0, "8t", 2200.0),
                "sub": (9000.0, "off", 0.0), "neuro": (250.0, "16n", 900.0)}
FACTORY_LINE_SOUND = [1, 2, 0, 0, 3, 4, 5, 0, 1, 0, 7, 5, 7, 7, 1, 4]   # app/bass_data.h BASS_LINE_SOUND
LFO1_DEFAULT_GLOBAL = {"lfo_preset": 0, "lfo_to": "bass", "lfo_oct": 0.0, "lfo_base_hz": 400.0, "lfo_q": 4.0}


def bass_lfo_paths(t, rel):
    """the bass sounds whose own LFO a track sets (its set, sections, imports); and whether it sets LFO 2 itself"""
    keys = list(t.get("set", {})) + [k for _, _, ch in t["sections"] for k in ch]
    snds = {k.split(".")[1] for k in keys if re.fullmatch(r"bass\.[^.]+\.(" + "|".join(BASS_OWN_LFO) + ")", k)}
    for src, path in t.get("import", []):
        sir = brg1.decode(bytes.fromhex(load_preset(src, rel)["blob"]))
        ks = path.split(".")
        if ks[0] == "bass":
            for sn, sd in (sir.get("bass") or {}).items():
                if (len(ks) == 1 or ks[1] == sn) and sd.get("lfo", "off") != "off" and sd.get("ldepth", 0.0) > 0.0:
                    snds.add(sn)
    own2 = any(k.startswith("lfo2.") or k.startswith("global.lfo2_") for k in keys)
    return snds, own2


def bass_lfo_to_lfo2(ir, snds):
    """LFO 2 from the bass sound playing's own LFO (in place)"""
    g, pb = ir["global"], ir["parts"]["bass"]
    if len(snds) == 1:
        sn = next(iter(snds))
    else:
        now = pb.get("pat_now", 0)
        ls = pb.get("line_sounds") or [None] * 16
        sn = (ls[now - 1] or brg1.BASS_SOUND_NAMES[FACTORY_LINE_SOUND[now - 1]]) if 1 <= now <= 16 else None
    if sn not in snds:
        g["lfo2_oct"] = 0.0
        return
    cut0, lfo0, ld0 = BASS_FACTORY[sn]
    sd = (ir.get("bass") or {}).get(sn, {})
    cut, lfo, ldepth = float(sd.get("cut", cut0)), sd.get("lfo", lfo0), float(sd.get("ldepth", ld0))
    l, h, st = sd.get("l", ["4n", "8n", "16n"]), sd.get("h", ["sine"] * 3), sd.get("s", [8, 4, 4])
    if lfo == "off" or ldepth <= 0.0 or cut <= 0.0:
        g["lfo2_oct"] = 0.0
        return
    if lfo in brg1.PERIOD_16THS:                  # a single rate: three equal sine stages at it
        ir["lfo2"].update({"lfo": "threecycle", "l": [lfo] * 3, "h": ["sine"] * 3, "s": [8, 4, 4]})
    else:
        ir["lfo2"].update({"lfo": lfo, "l": list(l), "h": list(h), "s": list(st)})
    g["lfo2_to"], g["lfo2_preset"] = "bass", -1
    g["lfo2_oct"] = round(min(6.0, math.log2(1.0 + ldepth / cut)), 3)


def load_preset(base, rel):
    for p in (base, os.path.join(rel, base), os.path.join(HERE, "..", "app", "presets", base + ".json")):
        if os.path.isfile(p):
            return json.load(open(p))
    sys.exit(f"no preset {base}")


def put(ir, path, v):
    keys = path.split(".")
    if len(keys) == 3 and keys[0] == "bass":      # a bass sound slot's field: any slot, any field (a preset carries few)
        if keys[1] not in brg1.BASS_SOUND_NAMES or keys[2] not in {f[1] for f in brg1.F_BASS}:
            sys.exit(f"bad path {path}")
        ir.setdefault("bass", {}).setdefault(keys[1], {})[keys[2]] = v
        return
    if len(keys) == 2 and keys[0] == "master" and keys[1] in brg1.MASTER_FIELDS:   # any master field (the DUCK
        ir.setdefault("master", {})[keys[1]] = v                                  # page's are new to old presets)
        return
    d = ir
    for k in keys[:-1]:
        if k not in d:
            sys.exit(f"bad path {path}: no {k}")
        d = d[k]
    if keys[-1] not in d:
        sys.exit(f"bad path {path}: no {keys[-1]}")
    old = d[keys[-1]]
    if isinstance(old, bool) != isinstance(v, bool) or (isinstance(old, str) and not isinstance(v, str)):
        sys.exit(f"bad value for {path}: {v!r} (was {old!r})")
    d[keys[-1]] = v


def track_sections(path, bpm=None, bar0=0):
    """(bar, name, blob) for one track; bar0 shifts it into a mix"""
    t = json.load(open(path))
    rel = os.path.dirname(os.path.abspath(path))
    ir = brg1.decode(bytes.fromhex(load_preset(t["base"], rel)["blob"]))
    br = ir["parts"]["break"]                     # the pitch lane is always there to set (zeros: flat)
    br.setdefault("pitch_steps", [[0] * 16, [0] * 16])
    br.setdefault("pitch_bars", [0, 0])
    ir["parts"]["bass"].setdefault("line_sounds", [None] * 16)   # each bass line's sound (None: its factory one)
    g = ir.setdefault("global", {})               # the delays' low cut (older presets: the firmware's ~150 Hz)
    g.setdefault("delay_lowcut", 43)
    g.setdefault("sfx_delay_lowcut", 43)
    for k, v in {**LFO1_DEFAULT_GLOBAL, **brg1.LFO2_DEFAULT_GLOBAL}.items():   # both LFOs' paths always there to set
        g.setdefault(k, v)
    for key in ("lfo", "lfo2"):
        d = ir.setdefault(key, {})
        for k, v in brg1.LFO2_DEFAULT.items():
            d.setdefault(k, copy.deepcopy(v))
    snds, own2 = bass_lfo_paths(t, rel)
    move = bool(snds) and not own2               # (a track that sets LFO 2 itself: its own, no move)
    if snds:
        print(f"  {t['title']}: the bass sound LFO ({', '.join(sorted(snds))}) "
              + ("-> LFO 2 on the bass" if move else "ignored (the track sets LFO 2 itself)"), file=sys.stderr)
    for src, path in t.get("import", []):         # a whole block from another preset, under the base's own fields
        sir = brg1.decode(bytes.fromhex(load_preset(src, rel)["blob"]))
        keys = path.split(".")
        s_d, d = sir, ir
        for k in keys[:-1]:
            s_d, d = s_d[k], d.setdefault(k, {})
        d[keys[-1]] = {**copy.deepcopy(s_d[keys[-1]]), **d.get(keys[-1], {})}
    for k, v in t.get("set", {}).items():
        put(ir, k, v)
    put(ir, "global.bpm", bpm or t["bpm"])
    out = []
    for bar, name, ch in t["sections"]:
        for k, v in ch.items():
            put(ir, k, v)
        put(ir, "global.bpm", bpm or t["bpm"])
        if move:
            bass_lfo_to_lfo2(ir, snds)
        blob = brg1.encode(ir)
        assert brg1.decode(blob)["parts"]["break"] is not None
        out.append((bar0 + bar, f"{t['title']}: {name}", blob))
    return out, bar0 + t["end"], t


def plan(path):
    j = json.load(open(path))
    if "tracks" in j:
        rel = os.path.dirname(os.path.abspath(path))
        secs, bar = [], 0
        for f in j["tracks"]:
            s, bar, _ = track_sections(os.path.join(rel, f), j["bpm"], bar)
            secs += s
        return secs, bar, j["bpm"], j["title"], j.get("tail", 8.0)
    s, end, t = track_sections(path)
    return s, end, t["bpm"], t["title"], t.get("tail", 8.0)


def play(secs, end, bpm, out_wav, tail=8.0):
    import mido
    import numpy as np
    import sounddevice as sd
    import soundfile as sf
    from fm1_wire import HDR, port, text

    BAR = 4 * 60.0 / bpm
    name = port(required=True)
    i, o = mido.open_input(name), mido.open_output(name)
    time.sleep(0.05)

    def drain():
        got = []
        while (m := i.poll()) is not None:
            if m.type == "sysex" and list(m.data[:2]) == HDR and m.data[2] == 0x10:
                got.append(text(m.data[3:]))
        return got

    def send(cmd, data=()):
        o.send(mido.Message("sysex", data=HDR + [cmd] + list(data)))

    def stage(d):
        for off in range(0, len(d), 120):
            c = d[off:off + 121]                  # one byte more: the unit drops a piece's last byte
            if off + 120 >= len(d):
                c += b"\0"
            send(0x5B, [off >> 7 & 0x7F, off & 0x7F] + [x for b in c for x in (b >> 4, b & 15)])
            time.sleep(0.035)

    def tick_poll():
        drain()
        t0 = time.perf_counter()
        send(0x10)
        stop = t0 + 0.5
        while time.perf_counter() < stop:
            m = i.poll()
            if m is None:
                time.sleep(0.0005)
                continue
            if m.type == "sysex" and list(m.data[:2]) == HDR and m.data[2] == 0x10:
                r = re.search(r"tick ([+-]?\d+)", text(m.data[3:]))
                if r:
                    t1 = time.perf_counter()
                    return (t0 + t1) / 2, int(r.group(1)), t1 - t0
        return None

    send(0x54, [0])                               # stopped: the first section loads whole
    time.sleep(0.5)
    for _ in range(4):
        stage(secs[0][2])
        send(0x5C)
        time.sleep(0.4)
        first = drain()
        if not any("refused" in a for a in first):
            break
    print(first)

    sr = 48000
    dev = [k for k, d in enumerate(sd.query_devices()) if d["name"].startswith("Volt 2") and d["max_input_channels"] >= 2][0]
    total = end * BAR + tail
    frames, rec_t0 = [], [None]

    def cb(indata, n, ti, status):
        if rec_t0[0] is None:
            rec_t0[0] = time.perf_counter()
        frames.append(indata.copy())

    stream = sd.InputStream(samplerate=sr, channels=2, device=dev, dtype="float32", callback=cb, blocksize=512)
    stream.start()
    time.sleep(1.0)
    t_play = time.perf_counter()
    send(0x54, [1])
    pts = []
    rate = TPB / BAR

    def fit():
        good = sorted(pts, key=lambda x: x[2])[: max(6, len(pts) // 2)]   # the quickest answers
        return float(np.median([g[0] - g[1] / rate for g in good]))

    time.sleep(0.3)
    for _ in range(25):
        r = tick_poll()
        if r and r[1] > 0:
            pts.append(r)
        time.sleep(0.04)
    t_tick0 = fit()
    print(f"tick 0 at {t_tick0 - t_play:+.3f} s after play; {len(pts)} polls", flush=True)
    log = []
    for b, n, d in secs[1:]:
        t_bar = t_tick0 + b * BAR
        while time.perf_counter() < t_bar - 1.2:   # keep the clock fit fresh
            r = tick_poll()
            if r and r[1] > 0:
                pts.append(r)
                pts[:] = pts[-40:]
                t_tick0 = fit()
                t_bar = t_tick0 + b * BAR
            time.sleep(0.15)
        stage(d)
        while time.perf_counter() < t_bar - 0.015:
            time.sleep(0.0005)
        send(0x5C)
        log.append((b, n, time.perf_counter() - t_bar))
        time.sleep(0.05)
        ans = drain()
        for _ in range(3):                         # a piece lost: again at once (a moment late, not a bar)
            if not any("refused" in a for a in ans[-1:]):
                break
            stage(d)
            send(0x5C)
            time.sleep(0.05)
            ans += [a + " (again)" for a in drain()]
        print(f"bar {b + 1:3d} {n:56s} {log[-1][2] * 1000:+.1f} ms  {' / '.join(a for a in ans if 'preset' in a)}",
              flush=True)

    while time.perf_counter() < t_tick0 + total:
        time.sleep(0.05)
    send(0x54, [0])
    time.sleep(0.3)
    stream.stop()
    stream.close()
    x = np.concatenate(frames)
    start = int((t_tick0 - rec_t0[0]) * sr)
    pre = max(0, start - int(0.3 * sr))
    env = np.abs(x[pre:]).max(axis=1)
    onset = int(np.argmax(env > 0.05))
    a = pre + onset
    y = x[a:a + int(total * sr)]
    sf.write(out_wav, y, sr, subtype="PCM_24")
    pk = float(np.abs(y).max())
    print(f"wrote {out_wav}: {len(y) / sr:.1f} s, peak {20 * np.log10(pk + 1e-9):.1f} dBFS")
    json.dump({"sends": log}, open(out_wav + ".json", "w"), indent=1)


def main():
    src, out = sys.argv[1], sys.argv[2]
    secs, end, bpm, title, tail = plan(src)
    bar = 4 * 60.0 / bpm
    print(f"{title}: {len(secs)} sections, {end} bars at {bpm} BPM, {end * bar / 60:.1f} min")
    for b, n, d in secs:
        print(f"  bar {b + 1:3d}  {b * bar // 60:2.0f}:{b * bar % 60:04.1f}  {n}  ({len(d)} B)")
    if "--dry" not in sys.argv:
        play(secs, end, bpm, out, tail)


if __name__ == "__main__":
    main()
