#!/usr/bin/env python3
"""Play an arrangement on Breakage over USB and record it from the audio interface.

Each section is a whole preset (built from a base preset by changes), sent over USB a moment before its bar line.
The Mac follows the unit's own clock (its tick, read from the state report), so the changes land on the bar.

    uv run --with mido --with python-rtmidi --with sounddevice --with soundfile --with numpy \
        python tools/arrange.py BASE_PRESET OUT.wav [--dry]
"""
import copy
import json
import os
import re
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import brg1  # noqa: E402

BPM = 168
BAR = 4 * 60.0 / BPM
TPB = 96                     # the unit's ticks a bar
Z16 = [0] * 16


def sections(base):
    """(start bar, name, preset IR). Bars count from 0; 8-bar phrases."""
    out = []

    def sec(bar, name, **ch):
        ir = copy.deepcopy(base)
        P = ir["parts"]
        for part in ("break", "bass", "pads", "sfx"):
            if part in ch:
                P[part].update(ch.pop(part))
        P["sfx"]["mute"] = True
        if "pitch" in ch:
            st, bars = ch.pop("pitch")
            P["break"]["pitch_steps"], P["break"]["pitch_bars"] = st, bars
        for k, v in ch.pop("glob", {}).items():
            ir["global"][k] = v
        for k, v in ch.pop("sends", {}).items():
            part, slot = k.split(".")
            P[part]["sends"][slot] = v
        assert not ch, ch
        out.append((bar, name, ir))

    B = lambda vn, vs=None, pn=3, ps=None: {"var_now": vn, "var_set": vs if vs is not None else ([vn] if vn else []),
                                            "pat_now": pn, "pat_set": ps or [pn], "mute": False}
    MUTE = {"mute": True}
    ON = {"mute": False}
    CALL = ([Z16, Z16], [-7, 0])            # the call and response: bar 1 a fifth down
    FLAT = ([Z16, Z16], [0, 0])
    FILL = ([Z16, Z16[:12] + [3, 5, 7, 12]], [-7, 0])      # the response climbs out of its last beat
    sec(0, "intro: the break alone, wet", **{"break": B(0)}, bass=MUTE, pads=MUTE, pitch=FLAT,
        sends={"break.reverb": 70, "break.delay": 30})
    sec(8, "pads in", **{"break": B(0)}, bass=MUTE, pads=ON, pitch=FLAT, sends={"break.reverb": 55})
    sec(16, "the call and response starts", **{"break": B(4)}, bass=MUTE, pads=ON, pitch=CALL)
    sec(24, "DROP: everything", **{"break": B(4)}, bass=ON, pads=ON, pitch=CALL)
    sec(40, "two-step", **{"break": B(5)}, bass=ON, pads=ON, pitch=CALL)
    sec(48, "the answer climbs", **{"break": B(4, [4, 5])}, bass=ON, pads=ON, pitch=FILL)
    sec(56, "a fourth instead", **{"break": B(1, [1, 4])}, bass=ON, pads=ON, pitch=([Z16, Z16], [-5, 0]))
    sec(64, "breakdown: the break out", **{"break": MUTE}, bass=ON, pads=ON, pitch=CALL,
        sends={"pads.reverb": 90, "pads.delay": 80})
    sec(72, "the break back, an octave call", **{"break": B(7)}, bass=MUTE, pads=ON, pitch=([Z16, Z16], [-12, 0]))
    sec(80, "DROP 2", **{"break": B(5)}, bass=ON, pads=ON, pitch=CALL)
    sec(88, "kick kick", **{"break": B(6, [6, 4])}, bass=ON, pads=ON, pitch=CALL)
    sec(96, "pitched steps", **{"break": B(4)}, bass=ON, pads=MUTE,
        pitch=([[0, 0, 0, 0, -7, 0, 0, -5, 0, 0, 0, 0, -7, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 7, 0, 12, 0, 7, 0]],
               [0, 0]))
    sec(104, "amen, the call", **{"break": B(5, pn=1)}, bass=ON, pads=ON, pitch=CALL)
    sec(112, "amen and think", **{"break": B(0, pn=1, ps=[1, 3])}, bass=ON, pads=ON, pitch=CALL)
    sec(120, "breakdown 2: the break alone, wet", **{"break": B(7)}, bass=MUTE, pads=MUTE, pitch=CALL,
        sends={"break.reverb": 90, "break.delay": 60})
    sec(128, "FINAL DROP", **{"break": B(4, [4, 5, 1])}, bass=ON, pads=ON, pitch=CALL)
    sec(144, "the call swapped", **{"break": B(5, [5, 6])}, bass=ON, pads=ON, pitch=([Z16, Z16], [0, -7]))
    sec(152, "roll out", **{"break": B(9, [9, 4])}, bass=ON, pads=ON, pitch=FILL)
    sec(160, "outro: the break and its echo", **{"break": B(4)}, bass=MUTE, pads=ON, pitch=CALL,
        sends={"break.reverb": 90, "break.delay": 70})
    sec(168, "end: all out, the tails ring", **{"break": MUTE}, bass=MUTE, pads=MUTE, pitch=FLAT)
    return out


def recs(blob):
    out, i, n = [], 12, len(blob)
    while i + 4 <= n:
        ln = blob[i + 3]
        out.append(blob[i:i + 4 + ln])
        i += 4 + ln
    return out


def blob_of(ir, raw):
    """the base preset byte for byte, its parts' records (keys, variations, levels, sends, mutes, pitch) from ir"""
    keep = [r for r in recs(raw) if r[0] != brg1.PB_PART]
    parts = [r for r in recs(brg1.encode(ir)) if r[0] == brg1.PB_PART]
    body = b"".join(keep + parts)
    import struct
    return brg1.PRE_MAGIC + struct.pack("<II", 12 + len(body), brg1.fnv1a(body)) + body


def main():
    base_path, out_wav = sys.argv[1], sys.argv[2]
    dry = "--dry" in sys.argv
    p = json.load(open(base_path if base_path.endswith(".json") else os.path.join(HERE, "..", "app", "presets",
                                                                                  base_path + ".json")))
    raw = bytes.fromhex(p["blob"])
    base = brg1.decode(raw)
    secs = [(b, n, blob_of(ir, raw)) for b, n, ir in sections(base)]
    for b, n, d in secs:
        assert brg1.decode(d)["parts"]["break"]["mute"] is not None
        print(f"bar {b + 1:3d}  {b * BAR:6.1f} s  {n}  ({len(d)} bytes)")
    if dry:
        return

    import mido
    import numpy as np
    import sounddevice as sd
    import soundfile as sf
    from fm1_wire import HDR, port, text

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
        end = t0 + 0.5
        while time.perf_counter() < end:
            m = i.poll()
            if m is None:
                time.sleep(0.0005)
                continue
            if m.type == "sysex" and list(m.data[:2]) == HDR and m.data[2] == 0x10:
                s = text(m.data[3:])
                r = re.search(r"tick ([+-]?\d+)", s)
                if r:
                    t1 = time.perf_counter()
                    return (t0 + t1) / 2, int(r.group(1)), t1 - t0
        return None

    # stopped: the first section loads whole
    send(0x54, [0])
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
    total = secs[-1][0] * BAR + 8.0
    frames = []
    rec_t0 = [None]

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

    def fit():
        good = sorted(pts, key=lambda x: x[2])[: max(6, len(pts) // 2)]   # the quickest answers
        t = np.array([g[0] for g in good])
        k = np.array([g[1] for g in good], float)
        # the rate is known (the unit's tempo); only the offset is fitted, from the quickest answers
        rate = TPB / BAR
        return float(np.median(t - k / rate)), rate

    time.sleep(0.3)
    for _ in range(25):
        r = tick_poll()
        if r and r[1] > 0:
            pts.append(r)
        time.sleep(0.04)
    t_tick0, rate = fit()
    print(f"tick 0 at {t_tick0 - t_play:+.3f} s after play; {len(pts)} polls")

    log = []
    polls = []
    for b, n, d in secs[1:]:
        t_bar = t_tick0 + b * TPB / rate
        while time.perf_counter() < t_bar - 1.2:   # keep the clock fit fresh
            r = tick_poll()
            if r:
                polls.append((r[0] - t_play, r[1]))
                if r[1] < 0:
                    print(f"!! the unit's clock is stopped at {r[0] - t_play:.2f} s (tick {r[1]})", flush=True)
            if r and r[1] > 0:
                pts.append(r)
                pts[:] = pts[-40:]
                t_tick0, rate = fit()
                t_bar = t_tick0 + b * TPB / rate
            time.sleep(0.15)
        stage(d)
        while time.perf_counter() < t_bar - 0.015:
            time.sleep(0.0005)
        send(0x5C)
        log.append((b, n, time.perf_counter() - t_bar))
        time.sleep(0.05)
        ans = drain()
        for _ in range(3):                                # a piece lost: again at once (a moment late, not a bar)
            if not any("refused" in a for a in ans[-1:]):
                break
            stage(d)
            send(0x5C)
            time.sleep(0.05)
            ans += [a + f" (again, {(time.perf_counter() - t_bar) * 1000:.0f} ms late)" for a in drain()]
        print(f"bar {b + 1:3d} {n:40s} sent {log[-1][2] * 1000:+.1f} ms  {' / '.join(a for a in ans if 'preset' in a)}")

    while time.perf_counter() < t_tick0 + total:
        time.sleep(0.05)
    send(0x54, [0])
    time.sleep(0.3)
    stream.stop()
    stream.close()
    x = np.concatenate(frames)
    # the audio from tick 0 (the recording began rec_t0; input latency is small, the onset is found below)
    start = int((t_tick0 - rec_t0[0]) * sr)
    pre = max(0, start - int(0.3 * sr))
    seg = x[pre:]
    env = np.abs(seg).max(axis=1)
    onset = int(np.argmax(env > 0.05))
    print(f"onset {(onset + pre - start) / sr * 1000:+.1f} ms from the fitted tick 0")
    a = pre + onset
    sf.write(out_wav, x[a:a + int(total * sr)], sr, subtype="PCM_24")
    json.dump({"base": base_path, "tick0_minus_play": t_tick0 - t_play, "sends": log, "polls": polls}, open(out_wav + ".json", "w"),
              indent=1)
    print("wrote", out_wav)


if __name__ == "__main__":
    main()
