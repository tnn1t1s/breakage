#!/usr/bin/env python3
"""Cut a bar range out of a track JSON as its own track, with everything set before the range folded in.
    python tools/track_slice.py TRACK.json FIRST_BAR BARS OUT.json [OVERRIDES_JSON]
FIRST_BAR counts from 1 (as the bar numbers in section names do). OVERRIDES_JSON ({path: value}) is put on top
of the folded state and again on every section in the range that sets the same path, so it holds for the loop.
"""
import json
import sys


def main():
    src, first, bars, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
    over = json.loads(sys.argv[5]) if len(sys.argv) > 5 else {}
    t = json.load(open(src))
    b0 = first - 1
    state = dict(t.get("set", {}))
    secs = []
    for bar, name, ch in sorted(t["sections"], key=lambda s: s[0]):
        if bar < b0:
            state.update(ch)
        elif bar < b0 + bars:
            ch = dict(ch)
            for k in ch.keys() & over.keys():
                ch[k] = over[k]
            secs.append([bar - b0, name, ch])
    state.update(over)
    if not secs or secs[0][0] != 0:
        secs.insert(0, [0, f"from bar {first}", {}])
    t2 = {**t, "title": f"{t['title']} bars {first}-{first + bars - 1}", "set": state, "sections": secs,
          "end": bars, "tail": 3.0}
    json.dump(t2, open(out, "w"), indent=1)


if __name__ == "__main__":
    main()
