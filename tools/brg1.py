#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""BRG1 canonical IR codec for Breakage: lossless binary <-> readable JSON across all 9 firmware blocks.

Mirrors app/app.c (PRE_MAGIC "BRG1", PB_*, PG_*, PP_*, F_BASS, F_PAD, F_SFX) and shared/loomfx/loomfx.h
(MS_*, FXT_*, RV_*) so tools and AI personas read/write the exact representation the FM-1 stores and loads.

CLI:
    python3 tools/brg1.py decode PRESET.json              # print readable BRG1 JSON IR
    python3 tools/brg1.py verify PRESET.json [...]        # verify lossless round-trip encode/decode
    python3 tools/brg1.py schema [SCOPE]                  # print compact parameter schema for personas
"""
from __future__ import annotations

import copy
import json
import math
import struct
import sys

PRE_MAGIC = b"BRG1"
PRE_MAX = 3840

# Top-level BRG1 block IDs (app/app.c)
PB_GLOBAL, PB_PART, PB_FX, PB_MASTER, PB_BASS, PB_LFO, PB_PAD, PB_SFX, PB_LFO2 = range(9)
# PB_LFO2 (#17): LFO 2's threecycle, as PB_LFO's (IR "lfo2"); its route, depth, CUT, REZ, preset are the global lfo2_*
# fields. A preset without them loads with LFO 2 off (depth 0). An earlier firmware passes the block over.

# PB_GLOBAL field definitions: (id, name, fmt, lo, hi, enum_list_or_None)
GLOBAL_FIELDS = [
    (0,  "bpm",            "i16", 40,    250,     None),
    (1,  "xfade_ms",       "i8",  0,     20,      None),
    (2,  "nudge_ms",       "i8",  -20,   20,      None),
    (3,  "fit",            "u8",  0,     1,       ["vari", "slice"]),
    (4,  "bars",           "u8",  0,     2,       ["1/2", "1", "2"]),
    (5,  "sfx_pitch",      "i8",  -24,   24,      None),
    (6,  "sfx_delay_mix",  "u8",  0,     127,     None),
    (7,  "sfx_reverb_mix", "u8",  0,     127,     None),
    (8,  "sfx_comp_thr",   "f32", -40.0, 0.0,     None),
    (9,  "sfx_comp_ratio", "f32", 1.0,   20.0,    None),
    (10, "sfx_comp_att",   "f32", 0.1,   200.0,   None),
    (11, "sfx_comp_rel",   "f32", 5.0,   2000.0,  None),
    (12, "delay_width",    "u8",  0,     127,     None),
    (13, "lfo_preset",     "i8",  -1,    9,       None),
    (14, "lfo_to",         "u8",  0,     5,       ["bass", "break", "brk2", "drums", "pads", "none"]),
    (15, "lfo_oct",        "f32", 0.0,   6.0,     None),
    (16, "lfo_base_hz",    "f32", 20.0,  12000.0, None),
    (17, "lfo_q",          "f32", 0.0,   12.0,    None),
    (18, "pad_preset",     "i8",  -1,    9,       None),
    (19, "bass_oct",       "i8",  -1,    1,       None),
    (20, "pad_oct",        "i8",  -2,    1,       None),
    (21, "slot_quant",     "u8",  0,     2,       ["1 bar", "2 bars", "4 bars"]),
    (22, "break_pitch_tail", "u8", 0,    1,       ["cut", "run"]),
    (23, "break_pitch_mode", "u8", 0,    1,       ["s950", "clean"]),
    (24, "layer_hpf_hz",     "f32", 60.0, 4000.0, None),
    (25, "layer_tight",      "i8",  20,   100,    None),
    (26, "layer_pitch",      "i8",  -12,  12,     None),
    (27, "layer_fit",        "u8",  0,    1,      ["vari", "slice"]),
    (28, "layer_nudge_ms",   "i8",  -20,  20,     None),
    (29, "break_hpf_hz",     "f32", 60.0, 4000.0, None),
    (30, "break_tight",      "i8",  20,   100,    None),
    (31, "break_pitch",      "i8",  -12,  12,     None),
    (32, "break_pan",        "i8",  -100, 100,    None),
    (33, "layer_pan",        "i8",  -100, 100,    None),
    (34, "layer_bars",       "u8",  0,    2,      ["1/2", "1", "2"]),
    (35, "layer_xfade_ms",   "i8",  0,    20,     None),
    (36, "delay_lowcut",     "u8",  0,    127,    None),   # the delay's low cut: 20 Hz x 2^(v x 8.64/127); 43 ~150 Hz
    (37, "sfx_delay_lowcut", "u8",  0,    127,    None),   # the SFX channel's delay, the same
    (38, "lfo2_preset",      "i8",  -1,   9,      None),   # LFO 2 (#17), as lfo_* (absent: off, to the bass)
    (39, "lfo2_to",          "u8",  0,    5,      ["bass", "break", "brk2", "drums", "pads", "none"]),
    (40, "lfo2_oct",         "f32", 0.0,  6.0,    None),
    (41, "lfo2_base_hz",     "f32", 20.0, 12000.0, None),
    (42, "lfo2_q",           "f32", 0.0,  12.0,   None),
]
LFO_GLOBALS = ("lfo_to", "lfo_oct", "lfo_base_hz", "lfo_q", "lfo_preset",
               "lfo2_to", "lfo2_oct", "lfo2_base_hz", "lfo2_q", "lfo2_preset")
# LFO 2 as the firmware starts it (and loads a preset without it)
LFO2_DEFAULT_GLOBAL = {"lfo2_preset": 0, "lfo2_to": "bass", "lfo2_oct": 0.0, "lfo2_base_hz": 400.0, "lfo2_q": 4.0}
LFO2_DEFAULT = {"lfo": "threecycle", "l": ["4n", "8n", "16n"], "h": ["sine", "sine", "sine"], "s": [8, 4, 4]}
GLOBAL_BY_ID = {f[0]: f for f in GLOBAL_FIELDS}
GLOBAL_BY_NAME = {f[1]: f for f in GLOBAL_FIELDS}

# PB_PART instances & fields
PART_NAMES = ["break", "bass", "sfx", "pads", "layer"]
PP_PSET, PP_VSET, PP_PNOW, PP_VNOW, PP_DB, PP_SEND, PP_MUTE, PP_PITCH, PP_SOUND = range(9)
# PP_SOUND (bass instance only, 16 x i8): each bass line's sound picked with PRESET, -1 = its factory BASS_LINE_SOUND.
# IR: parts.bass.line_sounds = 16 entries, a BASS_SOUND_NAMES name or None (factory). Absent in older presets.

# PB_FX instances & picks (shared/loomfx/loomfx.h)
FX_SLOTS = ["delay", "reverb", "mod", "sfx_delay"]
FX_PICKS = [
    "chorus", "delay", "lofi", "phaser",
    "plate", "room", "studio S", "studio M", "studio L", "hall",
    "half echo", "space echo", "chaos echo", "one echo", "lush",
]

# PB_MASTER fields (MS_*, shared/loomfx/loomfx.h)
MASTER_FIELDS = [
    "eq_lo", "eq_mid", "eq_hi", "rsv3",
    "color_type", "color_amt", "color_tone", "color_mix",
    "perc", "mel", "comp", "pump",
    "pump_by", "pump_rel", "pump_acc", "level",
    "sc_hpf", "snare", "split", "soften",          # the DUCK page (issues #12-15)
]
MASTER_COLOR = ["off", "tape", "sampler"]
PUMP_BY_BEAT = 9  # PB_METRO (BEAT>ALL)
PUMP_BY_HITS, PUMP_BY_SPLIT = 2, 3  # HITS>BASS, SPLIT>BASS (#13, #14); kick>bass 0, kick>all 1
PUMP_BY_OK = (0, 1, PUMP_BY_HITS, PUMP_BY_SPLIT, PUMP_BY_BEAT)

# Bank names (app/*.h)
BREAK_NAMES = [
    "amen brother", "funky drummer", "think", "apache", "hot pants", "cold sweat", "give it up", "assembly line",
    "sesame street", "soul pride", "kool is back", "worm", "tighten up", "sneakin", "billy joe", "scorpio",
]
BASS_LINE_NAMES = [
    "one note", "foghorn", "quarters", "quarter long", "eighths", "jump up", "wobble", "fake triplet",
    "triplet hold", "dotted 8ths", "minimal", "minimal 2", "neuro", "2-step", "roller", "roller up",
]
BASS_LINE_SOUND = [1, 2, 0, 0, 3, 4, 5, 0, 1, 0, 6, 0, 7, 7, 1, 4]
BASS_SOUND_NAMES = ["808", "reese", "foghorn", "fm", "womp", "wobble", "sub", "neuro"]
PAD_PAT_NAMES = [
    "dub offbeat", "i - bVII", "i - iv", "dorian IV", "fourths", "min9 maj9", "push", "on the snare",
    "descend", "3-3-2", "two step", "sus", "dotted", "rave", "min 6/9", "space",
]
PAD_SOUND_NAMES = [
    "dub stab", "analog", "rave", "deep pad", "glass", "hollow",
    "velvet pad", "omni piano", "dark keys", "jv choir",
]
SFX_NAMES = [
    "wheel up", "dub siren", "wail", "yelp", "laser", "pew", "riser", "bomb drop",
    "air horn", "alarm", "bleeps", "rewind", "vinyl", "gunshot", "ufo", "sonar",
]
LFO_PRESET_NAMES = [
    "speed up", "speed up 2", "slow riser", "faster still", "slow down",
    "wub to trip", "triplet roll", "neuro switch", "end fill", "half-time",
]

# Synth enums
BASS_OSC = ["sine", "saw", "square", "fatsaw", "fatsquare", "fmsine", "fmsquare"]
BASS_FTYPE = ["lp", "bp"]
BASS_LFO = ["off", "2m", "1m", "2n", "4n", "8n", "8t", "16n", "16t", "32n", "threecycle", "threecycle-two-bar",
            "threecycle-4-bar", "threecycle-8-bar", "threecycle-16-bar", "threecycle-32-bar", "4m", "8m"]
THREE_SPANS = {"threecycle-two-bar": 32, "threecycle-4-bar": 64, "threecycle-8-bar": 128, "threecycle-16-bar": 256,
               "threecycle-32-bar": 512}   # (the stages stretched to fill this many 16ths)
BASS_RATES = ["2m", "1m", "2n", "4n", "8n", "8t", "16n", "16t", "32n", "4m", "8m"]   # (4m, 8m: stage rates only)
BASS_WAVES = ["sine", "triangle", "square", "sawup", "sawdown", "flat"]
PERIOD_16THS = {"8m": 128.0, "4m": 64.0, "2m": 32.0, "1m": 16.0, "2n": 8.0, "4n": 4.0, "8n": 2.0, "8t": 4.0 / 3.0, "16n": 1.0, "16t": 2.0 / 3.0, "32n": 0.5}

STAB_WAVES = ["SAW SAW", "SAW SQR", "SQR SAW", "SQR SQR", "SAW SIN", "SIN SQR"]
STAB_LWAVES = ["SINE", "TRI", "SAW UP", "SAW DN", "SQUARE", "RANDOM"]
STAB_LRATES = ["4 BAR", "2 BAR", "1 BAR", "1/2", "1/4", "1/8 D", "1/4 T", "1/8", "1/8 T", "1/16"]
STAB_LSYNC = ["BAR", "CHORD"]
JFX_WAVES = ["SQR LO-HI", "SINE", "TRI", "SAW UP", "SAW DN", "RANDOM"]

# Struct field tables in exact F_BASS / F_PAD / F_SFX order (app/app.c)
# (field_idx, name, kind, lo, hi, enum_list)
F_BASS = [
    (0,  "osc",    "u8",  0,     6,      BASS_OSC),
    (1,  "count",  "u8",  1,     8,      None),
    (2,  "spread", "f32", 0.0,   100.0,  None),
    (3,  "harm",   "f32", 0.5,   4.0,    None),
    (4,  "index",  "f32", 0.0,   10.0,   None),
    (5,  "ienv",   "f32", 0.0,   10.0,   None),
    (6,  "idec",   "f32", 5.0,   600.0,  None),
    (7,  "pamt",   "f32", -12.0, 24.0,   None),
    (8,  "pdec",   "f32", 2.0,   300.0,  None),
    (9,  "glide",  "f32", 0.0,   500.0,  None),
    (10, "sub",    "f32", 0.0,   1.0,    None),
    (11, "hp",     "f32", 20.0,  400.0,  None),
    (12, "ftype",  "u8",  0,     1,      BASS_FTYPE),
    (13, "cut",    "f32", 40.0,  9000.0, None),
    (14, "q",      "f32", 0.5,   12.0,   None),
    (15, "eamt",   "f32", -2000.0, 4000.0, None),
    (16, "eatt",   "f32", 1.0,   600.0,  None),
    (17, "edec",   "f32", 5.0,   1500.0, None),
    (18, "esus",   "f32", 0.0,   1.0,    None),
    (19, "lfo",    "u8",  0,     15,     BASS_LFO),   # off, a rate, threecycle, a threecycle span (not 4m/8m)
    (20, "ldepth", "f32", 0.0,   4000.0, None),
    (21, "l",      "u8x3", 1,    17,     BASS_LFO),   # BASS_2M(1)..BASS_32N(9), BASS_4M(16), BASS_8M(17)
    (22, "h",      "u8x3", 0,    5,      BASS_WAVES),
    (23, "s",      "u8x3", 1,    128,    None),
    (24, "drive",  "f32", 1.0,   10.0,   None),
    (25, "att",    "f32", 1.0,   100.0,  None),
    (26, "rel",    "f32", 2.0,   2000.0, None),
    (27, "gap",    "f32", 0.0,   40.0,   None),
    (28, "level",  "f32", -24.0, 6.0,    None),
]
F_PAD = [
    (0,  "waves",  "u8",  0,     5,       STAB_WAVES),
    (1,  "sync",   "f32", 1.0,   8.0,     None),
    (2,  "sub",    "f32", 0.0,   1.0,     None),
    (3,  "drift",  "f32", 0.0,   40.0,    None),
    (4,  "cut",    "f32", 60.0,  12000.0, None),
    (5,  "q",      "f32", 0.5,   12.0,    None),
    (6,  "env",    "f32", 0.0,   6.0,     None),
    (7,  "fdec",   "f32", 10.0,  3000.0,  None),
    (8,  "att",    "f32", 1.0,   2000.0,  None),
    (9,  "dec",    "f32", 20.0,  4000.0,  None),
    (10, "sus",    "f32", 0.0,   1.0,     None),
    (11, "rel",    "f32", 20.0,  4000.0,  None),
    (12, "notch",  "f32", 0.0,   8000.0,  None),
    (13, "ndepth", "f32", 0.0,   3.0,     None),
    (14, "nrate",  "f32", 0.1,   12.0,    None),
    (15, "veldev", "f32", 0.0,   1.0,     None),
    (16, "drive",  "f32", 1.0,   10.0,    None),
    (17, "level",  "f32", -24.0, 6.0,     None),
    (18, "ldepth", "f32", 0.0,   6.0,     None),
    (19, "lwave",  "u8",  0,     5,       STAB_LWAVES),
    (20, "lrate",  "u8",  0,     9,       STAB_LRATES),
    (21, "lsync",  "u8",  0,     1,       STAB_LSYNC),
]
F_SFX = [
    (0,  "shape",   "f32", 0.0,   2.0,    None),
    (1,  "tune",    "f32", -24.0, 48.0,   None),
    (2,  "noise",   "f32", 0.0,   1.0,    None),
    (3,  "crackle", "f32", 0.0,   1.0,    None),
    (4,  "wave",    "u8",  0,     5,      JFX_WAVES),
    (5,  "rate",    "f32", 0.1,   30.0,   None),
    (6,  "depth",   "f32", 0.0,   24.0,   None),
    (7,  "sweep",   "f32", -48.0, 48.0,   None),
    (8,  "cut",     "f32", 60.0,  9000.0, None),
    (9,  "q",       "f32", 0.5,   10.0,   None),
    (10, "drive",   "f32", 1.0,   10.0,   None),
    (11, "tilt",    "f32", -1.0,  1.0,    None),
    (12, "att",     "f32", 0.5,   2000.0, None),
    (13, "rel",     "f32", 10.0,  4000.0, None),
    (14, "fenv",    "f32", 0.0,   6.0,    None),
    (15, "fdec",    "f32", 10.0,  3000.0, None),
]


def fnv1a(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def _decode_val(kind, raw, enum):
    if kind == "u8":
        v = raw[0]
        return enum[v] if enum and 0 <= v < len(enum) else v
    if kind == "i8":
        v = struct.unpack("<b", raw)[0]
        return enum[v] if enum and 0 <= v < len(enum) else v
    if kind == "i16":
        return struct.unpack("<h", raw)[0]
    if kind == "f32":
        v = struct.unpack("<f", raw)[0]
        return round(v, 5)
    if kind == "u8x3":
        vals = list(raw[:3])
        return [enum[v] if enum and 0 <= v < len(enum) else v for v in vals]
    raise ValueError(f"unknown kind {kind}")


def _encode_val(kind, val, lo, hi, enum):
    def to_int(x):
        if isinstance(x, str) and enum:
            low = x.strip().lower()
            for idx, name in enumerate(enum):
                if name.lower() == low:
                    return idx
            # legacy aliases from Tone.js bass simulator
            alias = {"sawtooth": "saw", "fatsawtooth": "fatsaw", "lowpass": "lp", "bandpass": "bp", "tri": "triangle"}
            if low in alias and alias[low] in enum:
                return enum.index(alias[low])
            raise ValueError(f"invalid enum {x!r}, expected one of {enum}")
        return int(round(float(x)))

    if kind == "u8":
        iv = max(int(lo), min(int(hi), to_int(val)))
        return struct.pack("<B", iv)
    if kind == "i8":
        iv = max(int(lo), min(int(hi), to_int(val)))
        return struct.pack("<b", iv)
    if kind == "i16":
        iv = max(int(lo), min(int(hi), to_int(val)))
        return struct.pack("<h", iv)
    if kind == "f32":
        fv = float(val)
        if not math.isfinite(fv):
            raise ValueError(f"non-finite float {val!r}")
        fv = max(float(lo), min(float(hi), fv))
        return struct.pack("<f", fv)
    if kind == "u8x3":
        if not isinstance(val, (list, tuple)) or len(val) != 3:
            raise ValueError(f"expected 3-element list, got {val!r}")
        return bytes(max(int(lo), min(int(hi), to_int(x))) for x in val)
    raise ValueError(f"unknown kind {kind}")


def mask_to_keys(mask: int, count: int) -> list:
    return [k + 1 for k in range(count) if (mask >> k) & 1]


def keys_to_mask(keys, count: int) -> int:
    if isinstance(keys, int):
        return keys & ((1 << count) - 1)
    m = 0
    for k in keys:
        ik = int(k)
        if 1 <= ik <= count:
            m |= 1 << (ik - 1)
    return m


def decode(blob: bytes) -> dict:
    """Decode a BRG1 binary preset blob into the canonical JSON IR."""
    if len(blob) < 12 or blob[:4] != PRE_MAGIC:
        raise ValueError("not a BRG1 blob")
    size, checksum = struct.unpack_from("<II", blob, 4)
    if size != len(blob):
        raise ValueError(f"BRG1 size mismatch: header {size}, actual {len(blob)}")
    if fnv1a(blob[12:]) != checksum:
        raise ValueError("BRG1 checksum mismatch")

    ir = {
        "format": "BRG1",
        "global": {},
        "parts": {p: {} for p in PART_NAMES},
        "fx": {s: {} for s in FX_SLOTS},
        "master": {},
        "bass": {},
        "lfo": {},
        "lfo2": {},
        "pad": {},
        "sfx": {},
    }

    i = 12
    while i + 4 <= size:
        blk, inst, f, ln = blob[i], blob[i + 1], blob[i + 2], blob[i + 3]
        if i + 4 + ln > size:
            break
        raw = blob[i + 4:i + 4 + ln]
        i += 4 + ln

        if blk == PB_GLOBAL and f in GLOBAL_BY_ID:
            _, name, kind, _, _, enum = GLOBAL_BY_ID[f]
            ir["global"][name] = _decode_val(kind, raw, enum)
        elif blk == PB_PART and inst < len(PART_NAMES):
            pt = ir["parts"][PART_NAMES[inst]]
            if f == PP_PSET and ln == 2:
                pt["pat_set"] = mask_to_keys(struct.unpack("<H", raw)[0], 16)
            elif f == PP_VSET and ln == 2:
                pt["var_set"] = mask_to_keys(struct.unpack("<H", raw)[0], 11)
            elif f == PP_PNOW and ln == 1:
                pt["pat_now"] = struct.unpack("<b", raw)[0] + 1  # 1-based key index (0 = none)
            elif f == PP_VNOW and ln == 1:
                pt["var_now"] = struct.unpack("<b", raw)[0]      # 0 = original, 1..11 = variation
            elif f == PP_DB and ln == 1:
                pt["db"] = struct.unpack("<b", raw)[0]
            elif f == PP_SEND and ln == 3:
                pt["sends"] = {"delay": raw[0], "reverb": raw[1], "mod": raw[2]}
            elif f == PP_MUTE and ln == 1:
                pt["mute"] = bool(raw[0])
            elif f == PP_PITCH and ln == 34 and inst == 0:
                vals = list(struct.unpack("<34b", raw))
                pt["pitch_steps"] = [vals[:16], vals[16:32]]
                pt["pitch_bars"] = vals[32:34]
            elif f == PP_SOUND and ln == 16 and inst == 1:
                pt["line_sounds"] = [BASS_SOUND_NAMES[x] if 0 <= x < len(BASS_SOUND_NAMES) else None
                                     for x in struct.unpack("<16b", raw)]
        elif blk == PB_FX and inst < len(FX_SLOTS):
            fx = ir["fx"][FX_SLOTS[inst]]
            if f == 0 and ln == 1:
                fx["pick"] = FX_PICKS[raw[0]] if raw[0] < len(FX_PICKS) else raw[0]
            elif f == 1 and ln == 4:
                fx["knobs"] = list(raw)
        elif blk == PB_MASTER and f < len(MASTER_FIELDS) and ln == 1:
            name = MASTER_FIELDS[f]
            if name == "color_type" and raw[0] < len(MASTER_COLOR):
                ir["master"][name] = MASTER_COLOR[raw[0]]
            else:
                ir["master"][name] = raw[0]
        elif blk == PB_BASS and inst < len(BASS_SOUND_NAMES) and f < len(F_BASS):
            sname = BASS_SOUND_NAMES[inst]
            _, fname, kind, _, _, enum = F_BASS[f]
            ir["bass"].setdefault(sname, {})[fname] = _decode_val(kind, raw, enum)
        elif blk in (PB_LFO, PB_LFO2) and f < len(F_BASS):
            _, fname, kind, _, _, enum = F_BASS[f]
            if fname in ("lfo", "l", "h", "s"):
                ir["lfo" if blk == PB_LFO else "lfo2"][fname] = _decode_val(kind, raw, enum)
        elif blk == PB_PAD and f < len(F_PAD):
            _, fname, kind, _, _, enum = F_PAD[f]
            ir["pad"][fname] = _decode_val(kind, raw, enum)
        elif blk == PB_SFX and inst < len(SFX_NAMES) and f < len(F_SFX):
            sname = SFX_NAMES[inst]
            _, fname, kind, _, _, enum = F_SFX[f]
            ir["sfx"].setdefault(sname, {})[fname] = _decode_val(kind, raw, enum)

    return ir


def encode(ir: dict) -> bytes:
    """Encode a canonical BRG1 JSON IR back into a validated, checksummed BRG1 binary blob."""
    out = bytearray(12)

    def emit(blk: int, inst: int, f: int, payload: bytes):
        if len(out) + 4 + len(payload) > PRE_MAX:
            raise ValueError("BRG1 preset exceeds 4096-byte flash limit")
        out.extend((blk, inst, f, len(payload)))
        out.extend(payload)

    # 1. PB_GLOBAL
    g = ir.get("global") or {}
    for fid, name, kind, lo, hi, enum in GLOBAL_FIELDS:
        if name in g:
            emit(PB_GLOBAL, 0, fid, _encode_val(kind, g[name], lo, hi, enum))

    # 2. PB_PART
    parts = ir.get("parts") or {}
    for pidx, pname in enumerate(PART_NAMES):
        pt = parts.get(pname) or {}
        if "pat_set" in pt:
            emit(PB_PART, pidx, PP_PSET, struct.pack("<H", keys_to_mask(pt["pat_set"], 16)))
        if "var_set" in pt:
            emit(PB_PART, pidx, PP_VSET, struct.pack("<H", keys_to_mask(pt["var_set"], 11)))
        if "pat_now" in pt:
            emit(PB_PART, pidx, PP_PNOW, struct.pack("<b", max(-1, min(15, int(pt["pat_now"]) - 1))))
        if "var_now" in pt:
            emit(PB_PART, pidx, PP_VNOW, struct.pack("<b", max(0, min(11, int(pt["var_now"])))))
        if "db" in pt:
            emit(PB_PART, pidx, PP_DB, struct.pack("<b", max(-31, min(6, int(pt["db"])))))
        if "sends" in pt:
            s = pt["sends"]
            sd = bytes(max(0, min(127, int(s.get(k, 0)))) for k in ("delay", "reverb", "mod"))
            emit(PB_PART, pidx, PP_SEND, sd)
        if "mute" in pt:
            emit(PB_PART, pidx, PP_MUTE, struct.pack("<B", 1 if pt["mute"] else 0))
        if pidx == 0 and ("pitch_steps" in pt or "pitch_bars" in pt):
            st = pt.get("pitch_steps") or [[0] * 16, [0] * 16]
            br = pt.get("pitch_bars") or [0, 0]
            flat = [max(-12, min(12, int(x))) for x in (list(st[0][:16]) + [0] * 16)[:16]]
            flat += [max(-12, min(12, int(x))) for x in (list(st[1][:16]) + [0] * 16)[:16]]
            flat += [max(-12, min(12, int(x))) for x in (list(br[:2]) + [0, 0])[:2]]
            emit(PB_PART, pidx, PP_PITCH, struct.pack("<34b", *flat))   # zeros too: a flat lane clears the last one
        if pidx == 1 and pt.get("line_sounds"):
            def snd_idx(x):
                if isinstance(x, str) and x in BASS_SOUND_NAMES:
                    return BASS_SOUND_NAMES.index(x)
                if isinstance(x, int) and 0 <= x < len(BASS_SOUND_NAMES):
                    return x
                return -1
            ov = [snd_idx(x) for x in (list(pt["line_sounds"][:16]) + [None] * 16)[:16]]
            if any(x >= 0 for x in ov):
                emit(PB_PART, pidx, PP_SOUND, struct.pack("<16b", *ov))

    # 3. PB_FX
    fxs = ir.get("fx") or {}
    for fidx, sname in enumerate(FX_SLOTS):
        fx = fxs.get(sname) or {}
        if "pick" in fx:
            pv = fx["pick"]
            if isinstance(pv, str):
                pv = FX_PICKS.index(pv)
            emit(PB_FX, fidx, 0, struct.pack("<B", max(0, min(len(FX_PICKS) - 1, int(pv)))))
        if "knobs" in fx:
            kn = bytes(max(0, min(127, int(x))) for x in fx["knobs"][:4])
            emit(PB_FX, fidx, 1, kn)

    # 4. PB_MASTER
    mst = ir.get("master") or {}
    for midx, mname in enumerate(MASTER_FIELDS):
        if mname in mst:
            mv = mst[mname]
            if mname == "color_type" and isinstance(mv, str):
                mv = MASTER_COLOR.index(mv)
            if mname == "pump_by":
                if isinstance(mv, str):
                    mv = {"kick": 0, "kick>bass": 0, "kick_bass": 0, "kick>all": 1, "kick_all": 1,
                          "hits": PUMP_BY_HITS, "hits>bass": PUMP_BY_HITS, "split": PUMP_BY_SPLIT,
                          "split>bass": PUMP_BY_SPLIT, "beat": PUMP_BY_BEAT,
                          "beat>all": PUMP_BY_BEAT}.get(mv.strip().lower(), PUMP_BY_BEAT)
                mv = int(mv) if int(mv) in PUMP_BY_OK else PUMP_BY_BEAT
            emit(PB_MASTER, 0, midx, struct.pack("<B", max(0, min(127, int(mv)))))

    # 5. PB_BASS (sparse overrides per sound)
    bass_map = ir.get("bass") or {}
    for sidx, sname in enumerate(BASS_SOUND_NAMES):
        sd = bass_map.get(sname)
        if not sd:
            continue
        for fid, fname, kind, lo, hi, enum in F_BASS:
            if fname in sd:
                emit(PB_BASS, sidx, fid, _encode_val(kind, sd[fname], lo, hi, enum))

    # 6. PB_LFO, PB_LFO2 (LFO 1 and LFO 2's threecycles: only lfo/l/h/s are used by the firmware)
    for blk, key in ((PB_LFO, "lfo"), (PB_LFO2, "lfo2")):
        lfo = ir.get(key) or {}
        for fid, fname, kind, lo, hi, enum in F_BASS:
            if fname in ("lfo", "l", "h", "s") and fname in lfo:
                emit(blk, 0, fid, _encode_val(kind, lfo[fname], lo, hi, enum))

    # 7. PB_PAD
    pad = ir.get("pad") or {}
    for fid, fname, kind, lo, hi, enum in F_PAD:
        if fname in pad:
            emit(PB_PAD, 0, fid, _encode_val(kind, pad[fname], lo, hi, enum))

    # 8. PB_SFX (sparse overrides per SFX)
    sfx_map = ir.get("sfx") or {}
    for sidx, sname in enumerate(SFX_NAMES):
        sd = sfx_map.get(sname)
        if not sd:
            continue
        for fid, fname, kind, lo, hi, enum in F_SFX:
            if fname in sd:
                emit(PB_SFX, sidx, fid, _encode_val(kind, sd[fname], lo, hi, enum))

    size = len(out)
    out[0:4] = PRE_MAGIC
    struct.pack_into("<II", out, 4, size, fnv1a(bytes(out[12:])))
    return bytes(out)


def three_check(obj: dict) -> dict | None:
    """Validate threecycle loop-lock rule (whole cycles per stage; sum divides 32 for 'threecycle')."""
    mode = obj.get("lfo")
    if mode != "threecycle" and mode not in THREE_SPANS:
        return None
    l_rates = obj.get("l") or ["4n", "8n", "16n"]
    h_shapes = obj.get("h") or ["sine", "sine", "sine"]
    s_lens = [int(x) for x in (obj.get("s") or [8, 4, 4])]
    if sum(s_lens) <= 0:
        return {"stages": [], "total": 0, "problems": ["stage lengths sum to 0"]}
    if mode in THREE_SPANS:
        n = THREE_SPANS[mode]
        f = n / sum(s_lens)
        a = max(1, int(s_lens[0] * f + 0.5))
        b = max(1, min(n - a - 1, int(s_lens[1] * f + 0.5)))
        played = [a, b, n - a - b]
    else:
        played = s_lens
    stages, problems = [], []
    for k in range(3):
        rate = l_rates[k]
        if rate not in PERIOD_16THS:   # (a span name in l[] is invalid too)
            problems.append(f"stage {k + 1} invalid rate {rate!r}")
            continue
        cyc = played[k] / PERIOD_16THS[rate]
        stages.append({"stage": k + 1, "rate": rate, "shape": h_shapes[k], "set": s_lens[k], "played": played[k], "cycles": round(cyc, 3)})
        if abs(cyc - round(cyc)) > 1e-6 or round(cyc) < 1:
            problems.append(f"stage {k + 1} plays {played[k]} 16ths of {rate} = {cyc:.3g} cycles (must be whole >= 1)")
    if mode == "threecycle" and 32 % sum(played):
        problems.append(f"stage lengths sum to {sum(played)} 16ths, which does not divide 32")
    return {"stages": stages, "total": sum(played), "problems": problems}


def summarize_context(ir: dict) -> dict:
    """Human-readable musical summary attached alongside the BRG1 IR for LLM personas."""
    parts = ir.get("parts") or {}
    g = ir.get("global") or {}

    def names_for(keys, table):
        return [table[k - 1] for k in (keys or []) if 1 <= k <= len(table)]

    b_now = (parts.get("bass") or {}).get("pat_now", 1)
    b_snd_idx = BASS_LINE_SOUND[b_now - 1] if 1 <= b_now <= len(BASS_LINE_SOUND) else 0
    b_ov = ((parts.get("bass") or {}).get("line_sounds") or [None] * 16)
    if 1 <= b_now <= len(b_ov) and b_ov[b_now - 1] in BASS_SOUND_NAMES:
        b_snd_idx = BASS_SOUND_NAMES.index(b_ov[b_now - 1])
    pp = g.get("pad_preset", -1)
    pad_snd = PAD_SOUND_NAMES[pp] if isinstance(pp, int) and 0 <= pp < len(PAD_SOUND_NAMES) else "custom"
    return {
        "bpm": g.get("bpm"),
        "break_active": names_for((parts.get("break") or {}).get("pat_set"), BREAK_NAMES),
        "layer_active": names_for((parts.get("layer") or {}).get("pat_set"), BREAK_NAMES),
        "bass_active": names_for((parts.get("bass") or {}).get("pat_set"), BASS_LINE_NAMES),
        "bass_current_sound": BASS_SOUND_NAMES[b_snd_idx],
        "pad_active": names_for((parts.get("pads") or {}).get("pat_set"), PAD_PAT_NAMES),
        "pad_sound": pad_snd,
        "sfx_active": names_for((parts.get("sfx") or {}).get("pat_set"), SFX_NAMES),
        "lfo_route": "none (off)" if g.get("lfo_to") == "none" else f"{g.get('lfo_to', 'bass')} ({g.get('lfo_oct', 0):.1f} oct)",
        "lfo2_route": "none (off)" if g.get("lfo2_to") == "none" else f"{g.get('lfo2_to', 'bass')} ({g.get('lfo2_oct', 0):.1f} oct)",
    }


def schema_for_scope(scope: str = "full") -> dict:
    """Compact parameter schema describing what a persona is allowed to edit for a given scope."""
    def tbl_schema(tbl):
        out = {}
        for _, name, kind, lo, hi, enum in tbl:
            if kind == "u8x3":
                out[name] = {"type": "list[3]", "options": enum[1:10] if name == "l" else enum} if enum else {"type": "list[3]", "min": lo, "max": hi}
            elif enum:
                out[name] = {"options": enum}
            else:
                out[name] = {"min": lo, "max": hi}
        return out

    all_s = {
        "bass": {"note": "keyed by bass sound name (e.g. '808', 'reese', 'neuro'); lfo/ldepth/l/h/s are kept in the format "
                         "but no longer play (#17): move the bass with lfo / lfo2 routed to bass",
                 "fields": {k: v for k, v in tbl_schema(F_BASS).items() if k not in ("lfo", "ldepth", "l", "h", "s")}},
        "lfo": {
            "note": "two global threecycle LFOs, lfo (LFO 1: global.lfo_*) and lfo2 (LFO 2: global.lfo2_*), each multiplies the "
                    "bass cutoff by octaves OR moves the pads' cutoff OR filters a break; both may route to one place, their octaves "
                    "add; set global.lfo_preset / lfo2_preset = -1 when editing stages",
            "global_fields": {k: {"options": e} if e else {"min": lo, "max": hi}
                              for _, k, _, lo, hi, e in GLOBAL_FIELDS if k in LFO_GLOBALS},
            "stage_fields": {k: tbl_schema(F_BASS)[k] for k in ("lfo", "l", "h", "s")},
        },
        "pad": {"note": "dub chord stab synth (F_PAD); set global.pad_preset=-1 when editing", "fields": tbl_schema(F_PAD)},
        "sfx": {"note": "keyed by SFX name (e.g. 'wheel up', 'dub siren')", "fields": tbl_schema(F_SFX)},
        "fx_mix": {
            "parts_mix": {"db": {"min": -31, "max": 6}, "mute": {"type": "bool"}, "sends": {"delay/reverb/mod": "0..127"}},
            "fx": {"slots": FX_SLOTS, "pick": FX_PICKS, "knobs": "list[4] of 0..127"},
            "master": {"fields": MASTER_FIELDS, "color_type": MASTER_COLOR, "range": "0..127 (eq 64=flat)"},
            "global_fx": {k: {"min": lo, "max": hi} for _, k, _, lo, hi, _ in GLOBAL_FIELDS
                          if k in ("delay_width", "delay_lowcut", "sfx_delay_lowcut", "sfx_pitch", "sfx_delay_mix", "sfx_reverb_mix", "sfx_comp_thr", "sfx_comp_ratio")},
        },
        "arrangement": {
            "parts": {
                "break": {"pat_set": "list of 1..16 (Break 1)", "var_set": "list of 1..11"},
                "layer": {"pat_set": "list of 1..16 (Break 2 top-layer, [] for rest)", "var_set": "list of 1..11"},
                "bass":  {"pat_set": "list of 1..16", "var_set": "list of 1..11"},
                "pads":  {"pat_set": "list of 1..16", "var_set": "list of 1..11"},
                "sfx":   {"pat_set": "list of 1..16", "var_set": "list of 1..11"},
            },
            "break_shaping": {
                k: {"options": e} if e else {"min": lo, "max": hi}
                for _, k, _, lo, hi, e in GLOBAL_FIELDS
                if k in (
                    "bpm", "fit", "bars", "xfade_ms", "nudge_ms",
                    "break_hpf_hz", "break_tight", "break_pitch", "break_pan",
                    "layer_hpf_hz", "layer_tight", "layer_pitch", "layer_fit",
                    "layer_nudge_ms", "layer_pan", "layer_bars", "layer_xfade_ms",
                )
            },
            "octaves": {"bass_oct": [-1, 1], "pad_oct": [-2, 1]},
        },
    }
    if scope == "full":
        return all_s
    if scope in all_s:
        return {scope: all_s[scope]}
    raise ValueError(f"unknown scope {scope!r}; choose from full, {', '.join(all_s)}")


def apply_patch(ir: dict, patch: dict, scope: str = "full") -> tuple[dict, list[str]]:
    """Merge a partial persona patch dict into a BRG1 IR copy, enforcing scope and exact firmware bounds."""
    out = copy.deepcopy(ir)
    changes = []

    allowed_blocks = {
        "bass": {"bass", "lfo", "lfo2", "global"},
        "pads": {"pad", "global"},
        "sfx": {"sfx", "global"},
        "fx_mix": {"fx", "master", "parts", "global"},
        "arrangement": {"parts", "global"},
        "full": {"global", "parts", "fx", "master", "bass", "lfo", "lfo2", "pad", "sfx"},
    }[scope]

    def allowed_global_key(k):
        if scope == "full":
            return k in GLOBAL_BY_NAME
        if scope == "bass":
            return k in LFO_GLOBALS + ("bass_oct",)
        if scope == "pads":
            return k in ("pad_preset", "pad_oct")
        if scope == "sfx":
            return k in ("sfx_pitch", "sfx_delay_mix", "sfx_reverb_mix", "sfx_comp_thr", "sfx_comp_ratio", "sfx_comp_att", "sfx_comp_rel")
        if scope == "fx_mix":
            return k in ("delay_width", "delay_lowcut", "sfx_delay_lowcut", "sfx_delay_mix", "sfx_reverb_mix", "sfx_comp_thr", "sfx_comp_ratio")
        if scope == "arrangement":
            return k in (
                "bpm", "bass_oct", "pad_oct", "fit", "bars", "xfade_ms", "nudge_ms",
                "break_hpf_hz", "break_tight", "break_pitch", "break_pan",
                "layer_hpf_hz", "layer_tight", "layer_pitch", "layer_fit",
                "layer_nudge_ms", "layer_pan", "layer_bars", "layer_xfade_ms",
            )
        return False

    if "global" in allowed_blocks and isinstance(patch.get("global"), dict):
        for k, v in patch["global"].items():
            if allowed_global_key(k):
                out["global"][k] = v
                changes.append(f"global.{k}")

    if "bass" in allowed_blocks and isinstance(patch.get("bass"), dict):
        valid_f = {f[1] for f in F_BASS}
        for sname, fields in patch["bass"].items():
            if sname in BASS_SOUND_NAMES and isinstance(fields, dict):
                dst = out["bass"].setdefault(sname, {})
                for k, v in fields.items():
                    if k in valid_f:
                        dst[k] = v
                        changes.append(f"bass.{sname}.{k}")

    for key in ("lfo", "lfo2"):
        if key in allowed_blocks and isinstance(patch.get(key), dict):
            for k, v in patch[key].items():
                if k in ("lfo", "l", "h", "s"):
                    out.setdefault(key, {})[k] = v
                    changes.append(f"{key}.{k}")
            if any(k in patch[key] for k in ("l", "h", "s")) and f"{key}_preset" not in (patch.get("global") or {}):
                out["global"][f"{key}_preset"] = -1

    if "pad" in allowed_blocks and isinstance(patch.get("pad"), dict):
        valid_f = {f[1] for f in F_PAD}
        for k, v in patch["pad"].items():
            if k in valid_f:
                out["pad"][k] = v
                changes.append(f"pad.{k}")
        if patch["pad"] and "pad_preset" not in (patch.get("global") or {}):
            out["global"]["pad_preset"] = -1

    if "sfx" in allowed_blocks and isinstance(patch.get("sfx"), dict):
        valid_f = {f[1] for f in F_SFX}
        for sname, fields in patch["sfx"].items():
            if sname in SFX_NAMES and isinstance(fields, dict):
                dst = out["sfx"].setdefault(sname, {})
                for k, v in fields.items():
                    if k in valid_f:
                        dst[k] = v
                        changes.append(f"sfx.{sname}.{k}")

    if "fx" in allowed_blocks and isinstance(patch.get("fx"), dict):
        for slot, fields in patch["fx"].items():
            if slot in FX_SLOTS and isinstance(fields, dict):
                dst = out["fx"].setdefault(slot, {})
                if "pick" in fields:
                    dst["pick"] = fields["pick"]
                    changes.append(f"fx.{slot}.pick")
                if "knobs" in fields and isinstance(fields["knobs"], list) and len(fields["knobs"]) == 4:
                    dst["knobs"] = [max(0, min(127, int(x))) for x in fields["knobs"]]
                    changes.append(f"fx.{slot}.knobs")

    if "master" in allowed_blocks and isinstance(patch.get("master"), dict):
        for k, v in patch["master"].items():
            if k in MASTER_FIELDS:
                out["master"][k] = v
                changes.append(f"master.{k}")

    if "parts" in allowed_blocks and isinstance(patch.get("parts"), dict):
        mix_keys = {"db", "mute", "sends"}
        arr_keys = {"pat_set", "var_set", "pat_now", "var_now"}
        ok_keys = (mix_keys | arr_keys) if scope == "full" else (mix_keys if scope == "fx_mix" else arr_keys)
        for pname, fields in patch["parts"].items():
            if pname in PART_NAMES and isinstance(fields, dict):
                dst = out["parts"].setdefault(pname, {})
                for k, v in fields.items():
                    if k in ok_keys:
                        dst[k] = v
                        changes.append(f"parts.{pname}.{k}")

    # Normalize & clamp by running encode -> decode round-trip!
    blob = encode(out)
    return decode(blob), changes


def load_preset_blob(path: str) -> bytes:
    if path.endswith(".bin"):
        return open(path, "rb").read()
    j = json.load(open(path))
    if "blob" in j:
        return bytes.fromhex(j["blob"])
    return encode(j)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    cmd = sys.argv[1]
    if cmd == "decode" and len(sys.argv) == 3:
        ir = decode(load_preset_blob(sys.argv[2]))
        print(json.dumps({"summary": summarize_context(ir), "ir": ir}, indent=2))
    elif cmd == "verify" and len(sys.argv) >= 3:
        for p in sys.argv[2:]:
            orig = load_preset_blob(p)
            ir = decode(orig)
            reenc = encode(ir)
            ir2 = decode(reenc)
            same_bytes = (orig == reenc)
            same_ir = (ir == ir2)
            print(f"{p}: {len(orig)}B -> {len(reenc)}B  exact_bytes={same_bytes}  exact_ir={same_ir}  summary={summarize_context(ir)}")
            if not same_ir:
                sys.exit(1)
    elif cmd == "schema":
        scope = sys.argv[2] if len(sys.argv) > 2 else "full"
        print(json.dumps(schema_for_scope(scope), indent=2))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
