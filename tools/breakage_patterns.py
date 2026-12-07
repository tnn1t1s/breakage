#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Breakage pattern banks (.patb): bass lines, break variations, pad and SFX patterns and the pads' own chords, built
from JSON and uploaded over USB-MIDI the way break banks are (app/app.c, "pattern banks"). Issue #11.

  breakage_patterns.py export [-o builtin.json]          the built-in patterns, as JSON (read from the C headers)
  breakage_patterns.py build BANK.json [-o BANK.patb]    JSON -> .patb (only what differs from the built-in patterns)
  breakage_patterns.py inspect BANK.patb
  breakage_patterns.py push BANK.patb [--port NAME]      upload (the FM-1 stopped); an empty bank restores the built-ins

BANK.json holds any of the export's sections; a pattern left out plays its built-in one. Keys are the white keys,
"1".."16":
  "chords": [{"name": "FMAJ9 OPEN", "st": [0, 7, 11, 14, 16]}, ...]   the pads' own chords (up to 16, 1..5 notes,
            semitones from the event's root; exact voicings, never re-harmonized to the bass)
  "pads":   {"3": {"name": "vapor", "events": [[step, len, root, chord, vel], ...]}}   up to 16 events on 32 16ths;
            root: semitones from F (7..11 fold down an octave, 12+ go up one); chord: a chord type's name (export's
            "chord_types") or one of "chords"
  "bass":   {"1": {"name", "sound": "808", "variants": [[[step, len, note], ...], ...], "variant_names": [...]}}
            variants[0] is the line, up to 11 more (missing ones repeat the line); note: MIDI number (29 = F1)
  "breaks": {"8": {"vars": [{"name", "order": [16 slice numbers 0..15]}, ...11]}}
  "sfx":    {"1": {"events": [[step, len, note, vel], ...]}}   (the sound stays the slot's)
"""
from __future__ import annotations

import argparse
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(HERE))
from breakage_bank import push_bank  # noqa: E402

MAGIC, VERSION, CMD = b"PATB", 1, 0x49
MAX_DATA = 4 * 4096 - 24                  # app.c PATB_MAX_DATA (the data shares the header's sector)
NAME = 16                                 # PATB_NAME: 15 characters and a NUL
N_CHORD_TYPES, MAX_CHORDS, MAX_NOTES = 12, 16, 5   # STAB_NCHORDS, STAB_NCHORDS_X, STAB_MAXN
PK_BASS, PK_KORD, PK_STAB, PK_SFXP, PK_CHRD = 1, 2, 3, 4, 5
KIND_NAME = {PK_BASS: "bass", PK_KORD: "breaks", PK_STAB: "pads", PK_SFXP: "sfx", PK_CHRD: "chords"}
HDR = struct.Struct("<4sIIIII")           # patb_hdr_t
REC = struct.Struct("<BBH16s")            # patb_rec_t


def builtin() -> dict:
    """the built-in patterns, printed by tools/patterns/dump_builtin.c from the app's own headers"""
    with tempfile.TemporaryDirectory() as d:
        exe = pathlib.Path(d) / "dump"
        subprocess.run(["cc", "-O0", "-w", f"-I{REPO / 'base' / 'include'}", "-Wl,-dead_strip", "-o", str(exe),
                        str(HERE / "patterns" / "dump_builtin.c"), str(REPO / "shared" / "stab.c"), "-lm"], check=True)
        j = json.loads(subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout)
    j["chord_types"] = [c["name"] for c in j.pop("chords")]
    j["chords"] = []
    return j


def name16(s: str) -> bytes:
    b = s.encode("ascii")
    if not 0 < len(b) < NAME:
        sys.exit(f"name {s!r}: 1 to {NAME - 1} ASCII characters")
    return b.ljust(NAME, b"\0")


def u8(v: int, lo: int = 0, hi: int = 255, what: str = "value") -> int:
    if not lo <= v <= hi:
        sys.exit(f"{what} {v} outside {lo}..{hi}")
    return v & 0xFF


def records(bank: dict, base: dict) -> list[tuple[int, int, str, bytes]]:
    """(kind, index, name, payload) for each pattern that differs from the built-in one, and every chord"""
    out = []
    types = base["chord_types"]
    chords = bank.get("chords", [])
    if len(chords) > MAX_CHORDS:
        sys.exit(f"{len(chords)} chords: at most {MAX_CHORDS}")
    chord_id = {c: i for i, c in enumerate(types)}
    for k, c in enumerate(chords):
        if not 1 <= len(c["st"]) <= MAX_NOTES:
            sys.exit(f"chord {c['name']}: 1 to {MAX_NOTES} notes")
        if c["name"] in chord_id:
            sys.exit(f"chord {c['name']}: the name is taken")
        chord_id[c["name"]] = N_CHORD_TYPES + k
        st = [u8(x & 0xFF) for x in c["st"]] + [0] * (MAX_NOTES - len(c["st"]))
        out.append((PK_CHRD, k, c["name"], bytes([len(c["st"])] + st)))

    def keys(section):
        for key, v in bank.get(section, {}).items():
            l = int(key) - 1
            if not 0 <= l < 16:
                sys.exit(f"{section} {key}: keys are 1..16")
            if v != base[section][key]:
                yield l, key, v

    for l, key, p in keys("pads"):
        ev = p["events"]
        if not 1 <= len(ev) <= 16:
            sys.exit(f"pads {key}: 1 to 16 events")
        body = bytes([len(ev)])
        for step, ln, root, chord, vel in ev:
            if chord not in chord_id:
                sys.exit(f"pads {key}: no chord {chord!r}")
            body += bytes([u8(step, 0, 31, "step"), u8(ln, 1, 32, "len"), u8(root, -24, 24, "root") & 0xFF,
                           chord_id[chord], u8(vel, 1, 127, "vel")])
        out.append((PK_STAB, l, p.get("name", base["pads"][key]["name"]), body))
    for l, key, p in keys("sfx"):
        ev = p["events"]
        if not 1 <= len(ev) <= 16:
            sys.exit(f"sfx {key}: 1 to 16 events")
        body = bytes([len(ev)]) + b"".join(bytes([u8(s, 0, 31, "step"), u8(n, 1, 32, "len"), u8(nt, -48, 48, "note") & 0xFF,
                                                  u8(v, 1, 127, "vel")]) for s, n, nt, v in ev)
        out.append((PK_SFXP, l, base["sfx"][key]["name"], body))
    for l, key, p in keys("bass"):
        var = list(p["variants"])[:12]
        var += [var[0]] * (12 - len(var))
        vn = list(p.get("variant_names", []))[:11]
        vn += ["same"] * (11 - len(vn))
        snd = base["bass_sounds"].index(p.get("sound", base["bass"][key]["sound"]))
        body = bytes([snd] + [u8(len(v), 0, 64, "notes in a variant") for v in var]) + b"".join(name16(x) for x in vn)
        body += b"".join(bytes([u8(s, 0, 31, "step"), u8(n, 1, 32, "len"), u8(nt, 0, 127, "note")]) for v in var for s, n, nt in v)
        out.append((PK_BASS, l, p.get("name", base["bass"][key]["name"]), body))
    for l, key, p in keys("breaks"):
        vs = p["vars"]
        if len(vs) != 11 or any(len(v["order"]) != 16 or not all(0 <= x <= 15 for x in v["order"]) for v in vs):
            sys.exit(f"breaks {key}: 11 variations, each 16 slices 0..15")
        body = b"".join(name16(v["name"]) + bytes(v["order"]) for v in vs)
        out.append((PK_KORD, l, f"break {key}", body))
    return out


def pack(recs) -> bytes:
    data = b""
    for kind, idx, name, body in recs:
        data += REC.pack(kind, idx, len(body), name16(name)) + body + b"\0" * (-len(body) % 4)
    if len(data) > MAX_DATA:
        sys.exit(f"bank data {len(data)} B: the flash holds {MAX_DATA} B")
    hdr = HDR.pack(MAGIC, VERSION, len(recs), len(data), zlib.crc32(data), 0)
    return HDR.pack(MAGIC, VERSION, len(recs), len(data), zlib.crc32(data), zlib.crc32(hdr)) + data


def unpack(blob: bytes) -> list[tuple[int, int, str, bytes]]:
    magic, ver, nrec, nbytes, dcrc, hcrc = HDR.unpack_from(blob)
    if magic != MAGIC or ver != VERSION:
        sys.exit("not a version-1 .patb")
    if zlib.crc32(HDR.pack(magic, ver, nrec, nbytes, dcrc, 0)) != hcrc or zlib.crc32(blob[HDR.size:]) != dcrc:
        sys.exit("CRC mismatch")
    out, o, data = [], 0, blob[HDR.size:]
    for _ in range(nrec):
        kind, idx, n, name = REC.unpack_from(data, o)
        out.append((kind, idx, name.split(b"\0")[0].decode(), data[o + REC.size:o + REC.size + n]))
        o += REC.size + n + (-n % 4)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    e = sub.add_parser("export"); e.add_argument("-o", "--out")
    b = sub.add_parser("build"); b.add_argument("bank"); b.add_argument("-o", "--out")
    i = sub.add_parser("inspect"); i.add_argument("patb")
    p = sub.add_parser("push"); p.add_argument("patb"); p.add_argument("--port")
    a = ap.parse_args()
    if a.cmd == "export":
        txt = json.dumps(builtin(), indent=1)
        (pathlib.Path(a.out).write_text(txt) if a.out else print(txt))
    elif a.cmd == "build":
        recs = records(json.loads(pathlib.Path(a.bank).read_text()), builtin())
        out = pathlib.Path(a.out or pathlib.Path(a.bank).with_suffix(".patb"))
        out.write_bytes(pack(recs))
        print(f"{out}: {len(recs)} records, {out.stat().st_size} bytes")
        for kind, idx, name, body in recs:
            print(f"  {KIND_NAME[kind]:6s} {idx + 1:2d}  {name}  ({len(body)} B)")
    elif a.cmd == "inspect":
        for kind, idx, name, body in unpack(pathlib.Path(a.patb).read_bytes()):
            print(f"  {KIND_NAME.get(kind, kind)!s:6s} {idx + 1:2d}  {name}  ({len(body)} B)")
    else:
        blob = pathlib.Path(a.patb).read_bytes()
        unpack(blob)
        push_bank(blob, CMD, MAGIC, f"pattern bank {pathlib.Path(a.patb).name}", a.port)


if __name__ == "__main__":
    main()
