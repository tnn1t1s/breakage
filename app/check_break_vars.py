#!/usr/bin/env python3
"""Checks app/break_vars.json, the 11 variations of each of the 16 breaks (stdlib only).

  check_break_vars.py [break_vars.json]

A variation's order[i] is the slice played at 16th i. The rules, from each break's slice map
(K kick, X kick+snare, k soft kick, S backbeat snare, g ghost, h hat, . nothing):
  - 16 breaks, 11 variations each, each order 16 ints in 0..15
  - names lowercase, at most 12 characters, unique within the break
  - no order equals the original 0..15, and no two orders of a break are the same
  - the one never drops: order[0] is a K or X slice (or 0 itself, when the break has no kick on the one)
  - every backbeat (each S in the map) still plays a snare (S or X) unless the name says it moves it
    (two-step, half-time, straight)
  - keys 1-4 are small moves: they change at most 4 of the 16 positions
Prints each variation's jumps (places where the order is not a run: the app fades there)."""
import json
import pathlib
import sys

MOVES_SNARE = ("two-step", "half", "straight")
TOKENS = set("KXkSgh.")


def check(path):
    data = json.loads(pathlib.Path(path).read_text())
    errs, lines = [], []
    breaks = data.get("breaks", [])
    if len(breaks) != 16:
        errs.append(f"{len(breaks)} breaks, not 16")
    for b in breaks:
        name, m = b["name"], b["slices"].split()
        if len(m) != 16 or not set(m) <= TOKENS:
            errs.append(f"{name}: slice map {b['slices']!r} is not 16 tokens of {''.join(sorted(TOKENS))}")
            continue
        vs = b["vars"]
        if len(vs) != 11:
            errs.append(f"{name}: {len(vs)} variations, not 11")
        seen, names = set(), set()
        lines.append(f"{name:14s} {b['slices']}")
        for k, v in enumerate(vs, 1):
            o, nm, e = v["order"], v["name"], []
            if not (isinstance(o, list) and len(o) == 16 and all(isinstance(x, int) and 0 <= x <= 15 for x in o)):
                errs.append(f"{name} {k} {nm}: order is not 16 ints in 0..15")
                continue
            if len(nm) > 12 or nm != nm.lower() or not nm.strip():
                e.append("name longer than 12, empty or not lowercase")
            if nm in names:
                e.append("name used twice")
            if o == list(range(16)):
                e.append("the original order")
            if tuple(o) in seen:
                e.append("the same as another variation")
            if not (m[o[0]] in "KX" or (m[0] not in "KX" and o[0] == 0)):
                e.append(f"the one drops: position 0 plays slice {o[0]} ({m[o[0]]})")
            if not any(w in nm for w in MOVES_SNARE):
                lost = [p for p, t in enumerate(m) if t == "S" and m[o[p]] not in "SX"]
                if lost:
                    e.append(f"backbeat lost at {lost}")
            changed = sum(a != i for i, a in enumerate(o))
            if k <= 4 and changed > 4:
                e.append(f"key {k} changes {changed} positions (a small move changes 4 or fewer)")
            if not v.get("why"):
                e.append("no why")
            jumps = sum(o[(i + 1) % 16] != (o[i] + 1) % 16 for i in range(16))
            errs += [f"{name} {k} {nm}: {x}" for x in e]
            seen.add(tuple(o)); names.add(nm)
            lines.append(f"  {k:2d} {nm:12s} {' '.join(f'{x:2d}' for x in o)}   changed {changed:2d}  jumps {jumps:2d}"
                         + ("  FAIL" if e else ""))
    return errs, lines


if __name__ == "__main__":
    p = sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parent / "break_vars.json"
    errs, lines = check(p)
    print("\n".join(lines))
    print(f"\n{len(errs)} problem(s)" + (":" if errs else ", all rules hold"))
    for e in errs:
        print("  " + e)
    sys.exit(1 if errs else 0)
