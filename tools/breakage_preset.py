#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Breakage presets: every setting on the FM-1 (the parts' keys, levels, sends and mutes; the sounds as edited; the
effects, the master, the LFO; the break's knobs; the tempo) to a file here, and back.

    uv run --with mido --with python-rtmidi python tools/breakage_preset.py save NAME    -> app/presets/NAME.json
    uv run --with mido --with python-rtmidi python tools/breakage_preset.py load NAME    (or a path to a .json)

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


def load(name):
    p = json.load(open(path_of(name)))
    data = bytes.fromhex(p["blob"])
    n = port(required=True)
    with mido.open_input(n) as i, mido.open_output(n) as o:
        time.sleep(0.03)
        while i.poll():
            pass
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
                        print(ans)
                        return
                    break
            time.sleep(0.05)
    sys.exit("no answer")


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("save", "load"):
        sys.exit(__doc__)
    (save if sys.argv[1] == "save" else load)(sys.argv[2])
