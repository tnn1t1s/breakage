#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Breakage presets: every setting on the FM-1 (the parts' keys, levels, sends and mutes; the sounds as edited; the
effects, the master, the LFO; the break's knobs; the tempo) to a file here, and back.

    uv run --with mido --with python-rtmidi python tools/breakage_preset.py save NAME    -> app/presets/NAME.json
    uv run --with mido --with python-rtmidi python tools/breakage_preset.py load NAME    (or a path to a .json)
    uv run --with mido --with python-rtmidi python tools/breakage_preset.py load-slots N1 [N2 .. N8]
        Push 1..8 presets straight into FM-1 hardware flash slots 1..8 (stops transport briefly for clean flash writes,
        loads slot 1 on the PRESET page, and resumes playback if it was running).

The file keeps the unit's state report too (readable). Each setting is a labelled record, so a later firmware still
loads an earlier one's (what it does not know it passes over); the unit checks the whole arrived (its sum) and refuses
otherwise, nothing changed. The unit also keeps its settings itself (in its flash, a moment after the transport stops)."""
import datetime
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mido  # noqa: E402
from fm1_wire import HDR, ask, port, text  # noqa: E402

DIR = os.path.join(HERE, "..", "app", "presets")


def path_of(name):
    return name if name.endswith(".json") else os.path.join(DIR, name + ".json")


def save(name):
    got = ask(0x5A, want=(0x12, 0x11), timeout=10)
    if not got:
        sys.exit("no answer (is Breakage on the FM-1?)")
    blob = {}
    for _, b in got:
        off = b[0] << 7 | b[1]
        nb = b[2:]
        blob[off] = bytes((nb[i] << 4 | nb[i + 1]) for i in range(0, len(nb) - 1, 2))
    data = b"".join(blob[k] for k in sorted(blob))
    size = int.from_bytes(data[4:8], "little")
    if len(data) != size:
        sys.exit(f"incomplete: {len(data)} of {size} bytes")
    state = [text(b) for _, b in (ask(0x10, want=(0x10, 0x11), timeout=3) or [])]
    os.makedirs(DIR, exist_ok=True)
    out = path_of(name)
    json.dump({"saved": datetime.datetime.now().isoformat(timespec="seconds"), "size": size, "state": state,
               "blob": data.hex()}, open(out, "w"), indent=1)
    print(f"saved {out} ({size} bytes)")
    for s in state:
        print("  " + s)


def _send_blob(i, o, data):
    for attempt in range(2):
        for off in range(0, len(data), 120):
            c = data[off:off + 120]
            nib = [x for b in c for x in (b >> 4, b & 15)]
            o.send(mido.Message("sysex", data=HDR + [0x5B, off >> 7 & 0x7F, off & 0x7F] + nib))
            time.sleep(0.035)
        o.send(mido.Message("sysex", data=HDR + [0x5C]))
        end = time.time() + 3
        while time.time() < end:
            m = i.poll()
            if m is None:
                time.sleep(0.002)
                continue
            if m.type == "sysex" and list(m.data[:2]) == HDR and m.data[2] == 0x10:
                ans = text(m.data[3:])
                if "ok" in ans or attempt == 1:
                    return ans
                break
        time.sleep(0.05)
    sys.exit("no answer")


def load(name):
    p = json.load(open(path_of(name)))
    data = bytes.fromhex(p["blob"])
    n = port(required=True)
    with mido.open_input(n) as i, mido.open_output(n) as o:
        time.sleep(0.03)
        while i.poll():
            pass
        print(_send_blob(i, o, data))


def load_slots(names):
    if not names or len(names) > 8:
        sys.exit("load-slots takes 1..8 preset names")
    LC = [0x7D, 0x4C, 0x43]
    WK = [0, 2, 4, 6, 7, 9, 11, 12]
    B_SAVE = 1 << 7

    def send_btn(o, mask):
        o.send(mido.Message("sysex", data=LC + [1, mask & 0x7F, (mask >> 7) & 0x7F]))

    def send_keys(o, mask):
        o.send(mido.Message("sysex", data=LC + [2, mask & 0x7F, (mask >> 7) & 0x7F, (mask >> 14) & 0x7F, (mask >> 21) & 0x7F]))

    # Check whether internal transport is running so we can pause cleanly for flash writes and resume after.
    st = [text(b) for _, b in (ask(0x10, want=(0x10, 0x11), timeout=3) or [])]
    was_running = any("int run" in line for line in st)
    if was_running:
        ask(0x54, [0], want=(), timeout=0.2)
        time.sleep(0.25)

    n = port(required=True)
    with mido.open_input(n) as i, mido.open_output(n) as o:
        time.sleep(0.05)
        while i.poll():
            pass
        send_btn(o, 0)
        time.sleep(0.04)
        send_keys(o, 0)
        time.sleep(0.04)

        for idx, name in enumerate(names):
            p = json.load(open(path_of(name)))
            data = bytes.fromhex(p["blob"])
            ans = _send_blob(i, o, data)
            if "ok" not in ans:
                sys.exit(f"slot {idx + 1} ({name}) failed: {ans}")
            time.sleep(0.08)
            # Hold SAVE, tap white key idx (0..7) to write directly to flash slot 1..8
            send_btn(o, B_SAVE)
            time.sleep(0.08)
            send_keys(o, 1 << WK[idx])
            time.sleep(0.09)
            send_keys(o, 0)
            time.sleep(0.06)
            send_btn(o, 0)
            time.sleep(0.45)
            label = p.get("title") or name
            print(f"slot {idx + 1}/8: {name} ({label}) -> {ans}, stored")

        # Load slot 1 onto the active engine (screen is already on PG_SLOTS) and release all remote controls
        send_keys(o, 1 << WK[0])
        time.sleep(0.1)
        send_keys(o, 0)
        time.sleep(0.12)
        send_btn(o, 0)
        time.sleep(0.04)
        o.send(mido.Message("sysex", data=LC + [4, 4097 & 0x7F, 4097 >> 7]))
        time.sleep(0.05)

    if was_running:
        ask(0x54, [1], want=(), timeout=0.2)
        print("resumed playback on slot 1 (PRESET slots screen open: tap white keys 1-8 to switch)")
    else:
        print("ready on slot 1 (PRESET slots screen open: tap white keys 1-8 to switch)")


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "load-slots":
        load_slots(sys.argv[2:])
    elif len(sys.argv) == 3 and sys.argv[1] in ("save", "load"):
        (save if sys.argv[1] == "save" else load)(sys.argv[2])
    else:
        sys.exit(__doc__)
