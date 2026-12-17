#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Breakage break-bank builder and USB-MIDI flash uploader (.brkb).

Builds a 16-break 4-bit IMA ADPCM bank (22,050 Hz mono, 1 bar @ 170 BPM = 31,129 samples per break)
from Rhythm-Lab's free breakbeats archive and/or any user-supplied WAV/MP3/AIFF/FLAC files, and uploads
it directly into the FM-1's flash data windows over USB-MIDI with zero C compiler or SDK needed.

Subcommands:
  breakage_bank.py setup [--pack classic|gen2|hybrid] [--out bank.brkb] [--cache DIR] [--push]
      Interactive setup: lets you pick classic (16 1st-gen funk breaks), gen2 (16 2nd-gen jungle/DnB
      breaks), or hybrid (8 classic + 8 gen2), writes SAMPLES.md, asks permission before downloading,
      lets you replace any slot 1..16 with your own breaks, post-processes all 16, and optionally pushes.

  breakage_bank.py build SOURCE [-o bank.brkb] [--header app/breaks.h]
      Build a .brkb bank non-interactively from a JSON manifest or a directory of up to 16 audio files.

  breakage_bank.py push BANK.brkb [--port NAME]
      Upload a .brkb break bank to an FM-1 running Breakage over USB-MIDI (cmd 0x48).

  breakage_bank.py inspect BANK.brkb
      Verify CRCs and list the 16 slots inside a .brkb file.

  breakage_bank.py manifest [--pack classic|gen2|hybrid] [-o breaks_manifest.json] [--doc SAMPLES.md]
      Write a 16-slot manifest JSON and SAMPLES.md doc for editing or agent use.

  breakage_bank.py list-packs
      Print the available curated 16-slot break packs (classic, gen2, hybrid).
"""
from __future__ import annotations

import argparse
import json
import math
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.parse
import urllib.request
import wave
import zlib

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent

BRKB_MAGIC = b"BRKB"
BRKB_VER = 1
BRKB_CMD = 0x48
BRKB_OK_ADDR = 0xC0000000
BRKB_FAIL_ADDR = 0xCF000000
BRKB_RATE = 22050
BRKB_TARGET_SAMPLES = 31129   # 1 bar @ 170.0 BPM, 22,050 Hz (<= BK_MAX 31,232)
BRKB_MAX_SAMPLES = 31232
BRKB_MAX_DATA = 42 * 4096 + 8 * 4096 + 21 * 3840   # 285,440 bytes (the last two sectors: the step edits)

# 16 classic breaks from rhythm-lab.com/breakbeats/ (free individual WAV downloads; slot 13 = Skull Snaps)
RHYTHMLAB_CATALOG = [
    {"slot": 1,  "name": "amen brother",  "artist": "The Winstons", "title": "Amen, Brother (ver.1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Winstons - Amen, Brother (ver.1).wav", "bars": 4, "bar": 1},
    {"slot": 2,  "name": "funky drummer", "artist": "James Brown", "title": "Funky Drummer (ver.1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/James Brown - Funky Drummer (ver.1).wav", "bars": 8, "bar": 1},
    {"slot": 3,  "name": "think",         "artist": "Lyn Collins", "title": "Think (part1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Lyn Collins - Think (part1).wav", "bars": 7, "bar": 1},
    {"slot": 4,  "name": "apache",        "artist": "Incredible Bongo Band", "title": "Apache (part1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Michael Viner's Incredible Bongo Band - Apache (part1).wav", "bars": 4, "bar": 1},
    {"slot": 5,  "name": "hot pants",     "artist": "Bobby Byrd", "title": "Hot Pants (Bonus Beats)",
     "url": "https://rhythm-lab.com/sstorage/53/2019/12/Bobby Byrd - Hot Pants (Bonus Beats).wav", "bars": 2, "bar": 1},
    {"slot": 6,  "name": "cold sweat",    "artist": "James Brown", "title": "Cold Sweat (ver.1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/James Brown - Cold Sweat (ver.1).wav", "bars": 4, "bar": 1},
    {"slot": 7,  "name": "give it up",    "artist": "James Brown", "title": "Give It Up, Or Turn It Loose",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/James Brown - Give It Up, Or Turn It Loose.wav", "bars": 4, "bar": 1},
    {"slot": 8,  "name": "assembly line", "artist": "Commodores", "title": "Assembly Line (part1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Commodores - Assembly Line (part1).wav", "bars": 4, "bar": 1},
    {"slot": 9,  "name": "sesame street", "artist": "Blowfly", "title": "Sesame Street Theme (ver.1)",
     "url": "https://rhythm-lab.com/sstorage/53/2025/07/Blowfly - Sesame Street Theme (ver.1).wav", "bars": 4, "bar": 1},
    {"slot": 10, "name": "soul pride",    "artist": "James Brown", "title": "Soul Pride (part1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/James Brown - Soul Pride (part1).wav", "bars": 4, "bar": 1},
    {"slot": 11, "name": "kool is back",  "artist": "Funk Inc.", "title": "Kool Is Back",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Funk Inc. - Kool Is Back.wav", "bars": 4, "bar": 1},
    {"slot": 12, "name": "worm",          "artist": "Jimmy McGriff", "title": "The Worm",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Jimmy MC - Griff The Worm.wav", "bars": 4, "bar": 1},
    {"slot": 13, "name": "skull snaps",   "artist": "Skull Snaps", "title": "It's A New Day (ver.1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Skull Snaps - Its A New Day (ver.1).wav", "bars": 2, "bar": 1},
    {"slot": 14, "name": "sneakin",       "artist": "Tom Scott & The L.A. Express", "title": "Sneakin' In The Back",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Tom Scott & The L.A. Express - Sneakin' In The Back.wav", "bars": 4, "bar": 1},
    {"slot": 15, "name": "billy joe",     "artist": "Lou Donaldson", "title": "Ode To Billy Joe",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Lou Donaldson - Ode To Billy Joe.wav", "bars": 4, "bar": 1},
    {"slot": 16, "name": "scorpio",       "artist": "Dennis Coffey", "title": "Scorpio (part1)",
     "url": "https://rhythm-lab.com/sstorage/53/2015/03/Dennis Coffey - Scorpio (part1).wav", "bars": 4, "bar": 1},
]

# 16 canonical 2nd-generation jungle/DnB breaks (resampled/layered derivatives from 1st-gen breaks)
# Keys 1-8: heavy Break 1 anchors; Keys 9-16: Break 2 top-layers & rolling steppers.
# All URLs are direct public Archive.org WAVs verified for Beat-1 alignment and exact bar counts.
_IA_JJ = "https://archive.org/download/e0fafeb1f136717ef96884b8a4111417_jungle_jungle_-_1989_to_1999_samplepack/jungle_jungle_-_1989_to_1999_samplepack.zip/Jungle Jungle - 1989 to 1999 Samplepack/Breaks/"
_IA_100 = "https://archive.org/download/e0fafeb1f136717ef96884b8a4111417_100_jungle_breaks/100_jungle_breaks.zip/100 JUNGLE BREAKS/"
_IA_JW = "https://archive.org/download/s1gblwhrecrsx3klphga/Zero-G Jungle Warfare 1, 2 & 3/"
_IA_ES = "https://archive.org/download/Ed-Solo-Classic-Remastered-Jungle-Breaks/Ed Solo - Classic Remastered Jungle Breaks/"
_IA_FM1 = "https://archive.org/download/the-future-music-cd-volume-one/"

GEN2_CATALOG = [
    {"slot": 1,  "name": "tramen",       "artist": "Dom & Roland / DJ Trace", "title": "Mutant Revisited / Tramen",
     "url": _IA_JJ + "Mutant Break.wav", "bars": 2, "bar": 1},
    {"slot": 2,  "name": "boymerang",    "artist": "Boymerang", "title": "Still / Soul Beat Runna",
     "url": _IA_JJ + "Still Break.wav", "bars": 1, "bar": 1},
    {"slot": 3,  "name": "terrorist",    "artist": "Renegade / Ray Keith", "title": "Terrorist Amen",
     "url": _IA_JJ + "Terrorist Amen.wav", "bars": 2, "bar": 1},
    {"slot": 4,  "name": "terminator",   "artist": "Rufige Kru", "title": "Terminator (JW Vol.1)",
     "url": _IA_JW + "VOL 1/Programmed Loops/Terminator 01-162.wav", "bars": 4, "bar": 1},
    {"slot": 5,  "name": "angels fell",  "artist": "Dillinja", "title": "The Angels Fell",
     "url": _IA_JJ + "Angles Break.wav", "bars": 1, "bar": 1},
    {"slot": 6,  "name": "terrain",      "artist": "Dillinja", "title": "Unexplored Terrain (AMG 160dB)",
     "url": _IA_JJ + "Terrain Break.wav", "bars": 2, "bar": 1},
    {"slot": 7,  "name": "bombscare",    "artist": "2 Bad Mice / Kariya", "title": "Bombscare",
     "url": _IA_100 + "bombscare.wav", "bars": 1, "bar": 1},
    {"slot": 8,  "name": "hurt u so",    "artist": "Jonny L / Tuff Crew", "title": "Hurt U So",
     "url": _IA_JJ + "Hurt U So Break.wav", "bars": 2, "bar": 1},
    {"slot": 9,  "name": "the flow",     "artist": "Model 500 / Zero-G", "title": "Flow (JW Vol.1)",
     "url": _IA_JW + "VOL 1/Straight Loops/Flow 162.wav", "bars": 4, "bar": 1},
    {"slot": 10, "name": "pulp fiction", "artist": "Alex Reece", "title": "Pulp Fiction / Reece",
     "url": _IA_100 + "REECE.WAV", "bars": 1, "bar": 1},
    {"slot": 11, "name": "breakbeat 6b", "artist": "Origin Unknown", "title": "Valley of the Shadows (FM1 6B)",
     "url": _IA_FM1 + "FM1 - Track 08.wav", "start_s": 16.209, "dur_s": 1.742},
    {"slot": 12, "name": "helicopter",   "artist": "Deep Blue", "title": "The Helicopter Tune",
     "url": _IA_JJ + "Heli Break.wav", "bars": 1, "bar": 1},
    {"slot": 13, "name": "samurai",      "artist": "Photek / Zero-G", "title": "Samurai / Tighten Up (JW Vol.3)",
     "url": _IA_JW + "VOL 3/Drum Loops/Samurai 165.5/Samurai 01.wav", "bars": 4, "bar": 1},
    {"slot": 14, "name": "metropolis",   "artist": "Adam F", "title": "Metropolis",
     "url": _IA_JJ + "Metropolis Break.wav", "bars": 2, "bar": 1},
    {"slot": 15, "name": "shadow box",   "artist": "Nasty Habits (Doc Scott)", "title": "Shadow Boxing",
     "url": _IA_JJ + "Box Break.wav", "bars": 2, "bar": 1},
    {"slot": 16, "name": "jungle think", "artist": "Ed Solo", "title": "Remastered 175 BPM Jungle Think",
     "url": _IA_ES + "ES_Think-1_A_175.wav", "bars": 4, "bar": 1},
]

# Hybrid dual-deck pack: Keys 1-8 = 8 classic 1st-gen funk breaks; Keys 9-16 = 8 canonical 2nd-gen jungle breaks
HYBRID_CATALOG = [
    {**RHYTHMLAB_CATALOG[0],  "slot": 1},   # amen brother
    {**RHYTHMLAB_CATALOG[1],  "slot": 2},   # funky drummer
    {**RHYTHMLAB_CATALOG[2],  "slot": 3},   # think
    {**RHYTHMLAB_CATALOG[3],  "slot": 4},   # apache
    {**RHYTHMLAB_CATALOG[4],  "slot": 5},   # hot pants
    {**RHYTHMLAB_CATALOG[5],  "slot": 6},   # cold sweat
    {**RHYTHMLAB_CATALOG[9],  "slot": 7},   # soul pride
    {**RHYTHMLAB_CATALOG[12], "slot": 8},   # skull snaps
    {**GEN2_CATALOG[0],       "slot": 9},   # tramen
    {**GEN2_CATALOG[1],       "slot": 10},  # boymerang
    {**GEN2_CATALOG[3],       "slot": 11},  # terminator
    {**GEN2_CATALOG[4],       "slot": 12},  # angels fell
    {**GEN2_CATALOG[8],       "slot": 13},  # the flow
    {**GEN2_CATALOG[9],       "slot": 14},  # pulp fiction
    {**GEN2_CATALOG[10],      "slot": 15},  # breakbeat 6b
    {**GEN2_CATALOG[12],      "slot": 16},  # samurai
]

PACKS = {
    "classic": ("Classic 1st-Gen Funk Breaks (rhythm-lab.com)", RHYTHMLAB_CATALOG),
    "gen2":    ("Gen-2 Jungle & DnB Breaks (Tramen, Boymerang, Flow, Samurai - archive.org)", GEN2_CATALOG),
    "hybrid":  ("Hybrid Dual-Deck Pack (Keys 1-8 Classic 1st-Gen + Keys 9-16 Gen-2 Jungle)", HYBRID_CATALOG),
}

# IMA ADPCM tables (identical to shared/sampbank.c and tools/make_bank.py)
STEP = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,
    4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767,
]
IDX = [-1, -1, -1, -1, 2, 4, 6, 8]


def encode_adpcm(samples: list[int]) -> bytes:
    pred, idx, nib = 0, 0, []
    for s in samples:
        step, diff, code = STEP[idx], s - pred, 0
        if diff < 0:
            code, diff = 8, -diff
        d = step >> 3
        if diff >= step:
            code |= 4; diff -= step; d += step
        if diff >= step >> 1:
            code |= 2; diff -= step >> 1; d += step >> 1
        if diff >= step >> 2:
            code |= 1; d += step >> 2
        pred = max(-32768, min(32767, pred - d if code & 8 else pred + d))
        idx = max(0, min(88, idx + IDX[code & 7]))
        nib.append(code)
    if len(nib) % 2:
        nib.append(0)
    return bytes(nib[i] | (nib[i + 1] << 4) for i in range(0, len(nib), 2))


def decode_audio_mono_pcm(path: pathlib.Path, work_rate: int = 44100) -> tuple[list[float], int]:
    """Decode any WAV/MP3/AIFF/FLAC/M4A to mono float samples [-1, 1] at work_rate."""
    if path.suffix.lower() == ".wav":
        try:
            with wave.open(str(path), "rb") as w:
                ch, sw, sr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
                if sw == 2:
                    raw = w.readframes(n)
                    ints = struct.unpack(f"<{n * ch}h", raw)
                    if ch == 1:
                        return [x / 32768.0 for x in ints], sr
                    return [sum(ints[i + c] for c in range(ch)) / (ch * 32768.0) for i in range(0, len(ints), ch)], sr
        except wave.Error:
            pass
    with tempfile.TemporaryDirectory() as tmp:
        wav = pathlib.Path(tmp) / "dec.wav"
        if shutil.which("afconvert"):
            subprocess.run(["afconvert", "-f", "WAVE", "-d", f"LEI16@{work_rate}", "-c", "1", str(path), str(wav)],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        elif shutil.which("ffmpeg"):
            subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(path), "-ac", "1", "-ar", str(work_rate),
                            "-sample_fmt", "s16", str(wav)], check=True)
        else:
            raise RuntimeError(f"cannot decode {path.name}: need macOS afconvert or ffmpeg (or 16-bit PCM WAV)")
        with wave.open(str(wav), "rb") as w:
            raw = w.readframes(w.getnframes())
            n = w.getnframes()
            sr = w.getframerate()
            ints = struct.unpack(f"<{n}h", raw)
            return [x / 32768.0 for x in ints], sr


def infer_bars(dur_s: float) -> int:
    """Infer power-of-2 bar count (1, 2, 4, 8) assuming classic break tempo 90..185 BPM (1 bar = 1.30..2.67 s)."""
    best_b, best_err = 1, 1e9
    for b in (1, 2, 4, 8):
        bar_s = dur_s / b
        # Classic breakbars cluster around 1.41s (170 BPM) to 2.40s (100 BPM); sweet spot ~1.85s (130 BPM)
        if 1.15 <= bar_s <= 2.90:
            err = abs(math.log(bar_s / 1.85))
            if err < best_err:
                best_b, best_err = b, err
    if best_err < 1e8:
        return best_b
    return max(1, min(8, int(round(dur_s / 1.85))))


def process_break(path: pathlib.Path, bars: int | None = None, bar: int = 1,
                  start_s: float | None = None, dur_s: float | None = None,
                  target_samples: int = BRKB_TARGET_SAMPLES) -> tuple[list[int], dict]:
    """Extract 1 clean bar, normalize to -1 dBFS, de-click edges, and resample to target_samples @ 22,050 Hz."""
    pcm, sr = decode_audio_mono_pcm(path)
    total_s = len(pcm) / sr
    if start_s is not None and dur_s is not None:
        i0 = max(0, int(round(start_s * sr)))
        i1 = min(len(pcm), int(round((start_s + dur_s) * sr)))
        used_bars = 1
    else:
        used_bars = bars if bars and bars >= 1 else infer_bars(total_s)
        bar_idx = max(0, min(used_bars - 1, (bar or 1) - 1))
        bar_len = len(pcm) / used_bars
        i0 = int(round(bar_idx * bar_len))
        i1 = int(round((bar_idx + 1) * bar_len))
    seg = pcm[i0:i1]
    if len(seg) < 64:
        raise ValueError(f"{path}: extracted segment too short ({len(seg)} samples)")

    # Peak normalize to -1.0 dBFS (~0.891)
    pk = max(abs(x) for x in seg) or 1.0
    gain = 0.891 / pk
    seg = [x * gain for x in seg]

    # Linear varispeed resample to exact target_samples (1 bar @ 170 BPM, 22,050 Hz)
    n_in = len(seg)
    scale = n_in / target_samples
    out_f = []
    for i in range(target_samples):
        pos = i * scale
        j = int(pos)
        frac = pos - j
        s0 = seg[j if j < n_in else n_in - 1]
        s1 = seg[j + 1 if j + 1 < n_in else n_in - 1]
        out_f.append(s0 + (s1 - s0) * frac)

    # Gentle 1.5 ms edge fade (33 samples @ 22,050 Hz) so loop wraps click-free
    fade = min(33, target_samples // 16)
    for i in range(fade):
        g = i / fade
        out_f[i] *= g
        out_f[target_samples - 1 - i] *= g

    out_i16 = [max(-32768, min(32767, int(round(x * 32767.0)))) for x in out_f]
    src_bpm = 240.0 / ((i1 - i0) / sr)
    return out_i16, {"src_dur_s": round(total_s, 3), "bars": used_bars, "bar": bar, "src_bpm": round(src_bpm, 1)}


def pack_brkb(slots: list[tuple[str, list[int]]]) -> bytes:
    """Pack 16 (name, pcm_i16) slots into a validated BRKB binary matching app/app.c."""
    if len(slots) != 16:
        raise ValueError(f"BRKB requires exactly 16 breaks (got {len(slots)})")
    payload = bytearray()
    descs = bytearray()
    for name, pcm in slots:
        ns = min(len(pcm), BRKB_MAX_SAMPLES)
        adp = encode_adpcm(pcm[:ns])
        off = len(payload)
        payload.extend(adp)
        nm = name.strip().lower()[:15].encode("ascii", "replace").ljust(16, b"\x00")
        descs.extend(struct.pack("<III16s", off, ns, len(adp), nm))
    if len(payload) > BRKB_MAX_DATA:
        raise ValueError(f"bank payload {len(payload)} B exceeds FM-1 flash window {BRKB_MAX_DATA} B")
    data_crc = zlib.crc32(payload) & 0xFFFFFFFF
    hdr_zero = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, 0) + bytes(descs)
    hdr_crc = zlib.crc32(hdr_zero) & 0xFFFFFFFF
    hdr = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, hdr_crc) + bytes(descs)
    return hdr + bytes(payload)


def pack_from_header(header_path: pathlib.Path) -> bytes:
    """Pack an existing app/breaks.h (BANK_NAME, BANK_LEN, BANK_0..15 ADPCM) losslessly into BRKB v1."""
    import re
    txt = header_path.read_text()
    names = re.findall(r'"([^"]*)"', re.search(r"BANK_NAME\[BANK_N\]\s*=\s*\{([^}]+)\}", txt).group(1))
    lens = [int(x) for x in re.search(r"BANK_LEN\[BANK_N\]\s*=\s*\{([^}]+)\}", txt).group(1).split(",")]
    if len(names) != 16 or len(lens) != 16:
        raise ValueError(f"expected 16 breaks in {header_path}")
    m_rate = re.search(r"#define\s+BANK_RATE\s+(\d+)", txt)
    if not m_rate or int(m_rate.group(1)) != BRKB_RATE:
        raise ValueError(f"{header_path}: BANK_RATE must be {BRKB_RATE} (found {m_rate.group(1) if m_rate else 'none'}); "
                         "Breakage banks are always {BRKB_RATE} Hz, so rebuild it from the loops".replace("{BRKB_RATE}", str(BRKB_RATE)))
    payload = bytearray()
    descs = bytearray()
    for k in range(16):
        m = re.search(rf"BANK_{k}\[\d+\]\s*=\s*\{{([^}}]+)\}}", txt)
        if not m:
            raise ValueError(f"missing BANK_{k} in {header_path}")
        adp = bytes(int(x) for x in re.findall(r"\d+", m.group(1)))
        off = len(payload)
        payload.extend(adp)
        nm = names[k].strip().lower()[:15].encode("ascii", "replace").ljust(16, b"\x00")
        descs.extend(struct.pack("<III16s", off, lens[k], len(adp), nm))
    if len(payload) > BRKB_MAX_DATA:
        raise ValueError(f"bank payload {len(payload)} B exceeds FM-1 flash window {BRKB_MAX_DATA} B")
    data_crc = zlib.crc32(payload) & 0xFFFFFFFF
    hdr_zero = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, 0) + bytes(descs)
    hdr_crc = zlib.crc32(hdr_zero) & 0xFFFFFFFF
    hdr = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, hdr_crc) + bytes(descs)
    return hdr + bytes(payload)


def inspect_brkb(blob: bytes) -> dict:
    hdr_sz = 28 + 16 * 28
    if len(blob) < hdr_sz:
        raise ValueError("file too short for BRKB header")
    magic, ver, count, rate, data_bytes, data_crc, hdr_crc = struct.unpack_from("<4sIIIIII", blob, 0)
    if magic != BRKB_MAGIC or ver != BRKB_VER or count != 16:
        raise ValueError(f"invalid BRKB header: magic={magic!r} ver={ver} count={count}")
    if rate != BRKB_RATE:
        raise ValueError(f"BRKB rate {rate} Hz: Breakage banks are always {BRKB_RATE} Hz; rebuild it from the loops")
    zeroed = blob[:24] + b"\x00\x00\x00\x00" + blob[28:hdr_sz]
    if (zlib.crc32(zeroed) & 0xFFFFFFFF) != hdr_crc:
        raise ValueError("BRKB header CRC mismatch")
    payload = blob[hdr_sz:]
    if len(payload) != data_bytes:
        raise ValueError(f"BRKB payload length {len(payload)} != header {data_bytes}")
    if (zlib.crc32(payload) & 0xFFFFFFFF) != data_crc:
        raise ValueError("BRKB payload CRC mismatch")
    slots = []
    for k in range(16):
        off, ns, nb, nm = struct.unpack_from("<III16s", blob, 28 + k * 28)
        slots.append({"slot": k + 1, "name": nm.split(b"\x00", 1)[0].decode("ascii", "replace"),
                      "nsamples": ns, "nbytes": nb, "off": off})
    return {"rate": rate, "data_bytes": data_bytes, "total_bytes": len(blob), "slots": slots}


def write_breaks_header(out_h: pathlib.Path, slots: list[tuple[str, list[int]]]):
    lines = ["/* generated by tools/breakage_bank.py (not in git) */",
             f"#define BANK_N {len(slots)}u", f"#define BANK_RATE {BRKB_RATE}u"]
    datas = [encode_adpcm(pcm[:BRKB_MAX_SAMPLES]) for _, pcm in slots]
    lines.append("static const char *const BANK_NAME[BANK_N] = {" + ", ".join(f'"{n[:15]}"' for n, _ in slots) + "};")
    lines.append("static const uint32_t BANK_LEN[BANK_N] = {" + ", ".join(str(min(len(p), BRKB_MAX_SAMPLES)) for _, p in slots) + "};")
    for i, d in enumerate(datas):
        lines.append(f"static const uint8_t BANK_{i}[{len(d)}] = {{")
        lines += ["    " + ",".join(map(str, d[j:j + 32])) + "," for j in range(0, len(d), 32)]
        lines.append("};")
    lines.append("static const uint8_t *const BANK_DATA[BANK_N] = {" + ", ".join(f"BANK_{i}" for i in range(len(slots))) + "};")
    out_h.write_text("\n".join(lines) + "\n")


def write_samples_doc(doc_path: pathlib.Path, entries: list[dict]):
    lines = [
        "# Breakage Break Bank Manifest",
        "",
        "Breakage holds **16 one-bar breaks** (white keys `1..16`), each post-processed to **1 bar @ 170 BPM, 22,050 Hz mono** (`31,129` samples, ~15.5 KB in 4-bit IMA ADPCM).",
        "",
        "## Replacing Slots With Your Own Breaks (Length Guidance)",
        "- **Best input:** Cleanly trimmed **1-bar, 2-bar, or 4-bar** drum loops (WAV, MP3, AIFF, FLAC) starting right on Beat 1.",
        "- **Auto-trim:** Multi-bar loops are automatically split into equal bars (`bars` = 1, 2, 4, or 8; pick which bar with `bar`), normalized to -1 dBFS, and varispeed-resampled to 1 bar @ 170 BPM so all 16 slices align with Breakage's chop variations.",
        "- **Exact custom slice:** You can also set `start_s` and `dur_s` (seconds) in the JSON manifest to extract any exact 1-bar section from a longer file.",
        "",
        "## Configured 16 Slots",
        "",
        "| Key | Name | Source | Bars | Bar |",
        "| --- | --- | --- | --- | --- |",
    ]
    for e in entries:
        src = e.get("file") or e.get("url") or "-"
        label = f"{e.get('artist', '')} - {e.get('title', '')}".strip(" -") or pathlib.Path(src).name
        lines.append(f"| {e['slot']} | `{e['name']}` | {label} (`{src}`) | {e.get('bars', 'auto')} | {e.get('bar', 1)} |")
    lines += [
        "",
        "## Notice & Attribution",
        "- **Classic 1st-Gen Pack:** Links to individual free WAV breaks curated at https://rhythm-lab.com/breakbeats/.",
        "- **Gen-2 Jungle Pack:** Links to archived jungle/DnB sample collections hosted on https://archive.org/ (Blu Mar Ten Jungle Jungle 1989-1999, Zero-G Jungle Warfare, 100 Jungle Breaks, Ed Solo Remastered, Future Music CD Vol. 1).",
        "- Classic breakbeats come from commercial recordings; confirm you are using them strictly for your own personal use.",
    ]
    doc_path.write_text("\n".join(lines) + "\n")


def download_url(url: str, dst: pathlib.Path):
    if dst.exists() and dst.stat().st_size > 1024:
        return
    dst.parent.mkdir(parents=True, exist_ok=True)
    # Encode spaces and special chars in URL path safely
    p = urllib.parse.urlsplit(url)
    safe_url = urllib.parse.urlunsplit((p.scheme, p.netloc, urllib.parse.quote(p.path, safe="/"), p.query, p.fragment))
    req = urllib.request.Request(safe_url, headers={"User-Agent": "Breakage-BankBuilder/1.0"})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read()
    dst.write_bytes(data)


def push_bank(blob: bytes, cmd: int, magic: bytes, what: str, port_name: str | None = None) -> None:
    """Upload a bank (.brkb breaks, .patb patterns) to an FM-1 running Breakage over USB-MIDI: the unit reads the
    file from the host with fm1-base's ota_read framing, then reads BRKB_OK_ADDR or BRKB_FAIL_ADDR | code."""
    file_crc = zlib.crc32(blob) & 0xFFFFFFFF
    sys.path.insert(0, str(ROOT / "base" / "tools"))
    sys.path.insert(0, str(HERE))
    import mido
    import fm1_install as I
    import fm1_backup as B
    from fm1_wire import port as find_port

    port = port_name or find_port(required=True)
    print(f"uploading {what} ({len(blob)} bytes) to {port}...")
    start_frame = B.frame(cmd, struct.pack("<III", int.from_bytes(magic, "little"), len(blob), file_crc))
    with mido.open_input(port) as inp, mido.open_output(port) as out:
        time.sleep(0.05)
        while inp.poll():
            pass
        out.send(mido.Message("sysex", data=list(start_frame[1:-1])))
        t_last = time.time()
        last_pct = -1
        while time.time() - t_last < 25.0:
            m = inp.poll()
            if m is None:
                time.sleep(0.001)
                continue
            if m.type != "sysex":
                continue
            pkt = bytes([0xF0]) + bytes(m.data) + bytes([0xF7])
            req = I.parse_request(pkt)
            if not req:
                continue
            flags, addr, n = req
            t_last = time.time()
            if addr == BRKB_OK_ADDR or (addr & 0xFF000000) == BRKB_FAIL_ADDR:
                resp = I.response(addr, b"\x00" * n, flags)
                out.send(mido.Message("sysex", data=list(resp[1:-1])))
                if addr == BRKB_OK_ADDR:
                    print(f"\rdone: {what} uploaded and active.        ")
                    return
                sys.exit(f"\nFM-1 rejected the {what} (error code {addr & 0xFF})")
            chunk = blob[addr:addr + n]
            if len(chunk) < n:
                chunk += b"\x00" * (n - len(chunk))
            resp = I.response(addr, chunk, flags)
            out.send(mido.Message("sysex", data=list(resp[1:-1])))
            pct = min(100, int((addr + n) * 100 / len(blob)))
            if pct != last_pct:
                print(f"\ruploading {pct:3d}% ({addr + n}/{len(blob)} B)", end="", flush=True)
                last_pct = pct
    sys.exit(f"\ntimeout waiting for FM-1 (is Breakage with {what} support running?)")


def push_brkb(bank_path: pathlib.Path, port_name: str | None = None):
    """Upload a .brkb file to an FM-1 running Breakage over USB-MIDI."""
    blob = bank_path.read_bytes()
    info = inspect_brkb(blob)
    push_bank(blob, BRKB_CMD, BRKB_MAGIC, f"break bank {bank_path.name}", port_name)
    for s in info["slots"]:
        print(f"  {s['slot']:2d}. {s['name']:15s} ({s['nsamples']} samples, {s['nbytes']} B)")


def build_from_entries(entries: list[dict], cache_dir: pathlib.Path, out_path: pathlib.Path,
                       header_path: pathlib.Path | None = None, allow_download: bool = False):
    slots: list[tuple[str, list[int]]] = []
    for e in entries:
        name = e["name"]
        if e.get("file"):
            src = pathlib.Path(e["file"]).expanduser()
            if not src.exists():
                sys.exit(f"slot {e['slot']} ({name}): file not found: {src}")
        elif e.get("url"):
            if not allow_download:
                sys.exit(f"slot {e['slot']} ({name}): URL requires --allow-download after user approval")
            fname = f"{e['slot']:02d}_{name.replace(' ', '_')}.wav"
            src = cache_dir / fname
            print(f"  [{e['slot']:2d}/16] fetching {name} ({e.get('artist', '')})...")
            download_url(e["url"], src)
            time.sleep(0.15)
        else:
            sys.exit(f"slot {e['slot']} ({name}): missing 'file' or 'url'")
        tgt = round(BRKB_RATE * 240.0 / e["bpm"]) if e.get("bpm") else BRKB_TARGET_SAMPLES   # stored at its record's tempo
        if tgt > BRKB_MAX_SAMPLES:
            sys.exit(f"slot {e['slot']} ({name}): one bar at {e['bpm']} BPM is {tgt} samples, more than {BRKB_MAX_SAMPLES}")
        pcm, meta = process_break(src, bars=e.get("bars"), bar=e.get("bar", 1),
                                  start_s=e.get("start_s"), dur_s=e.get("dur_s"), target_samples=tgt)
        print(f"  [{e['slot']:2d}/16] {name:15s} <- {src.name} ({meta['src_dur_s']}s, {meta['bars']} bar(s) ~{meta['src_bpm']} BPM -> 1 bar @ {e.get('bpm', 170)} BPM)")
        slots.append((name, pcm))
    blob = pack_brkb(slots)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)
    print(f"wrote {out_path} ({len(blob)} bytes, {len(blob) // 1024} KB / 286 KB max)")
    if header_path:
        write_breaks_header(header_path, slots)
        print(f"wrote {header_path}")


def cmd_setup(args):
    cache_dir = pathlib.Path(args.cache).expanduser()
    out_path = pathlib.Path(args.out).expanduser()
    doc_path = pathlib.Path(args.doc).expanduser()

    pack_key = args.pack
    if not pack_key:
        print("\nChoose a Breakage 16-slot break pack:")
        print("  1. classic - 16 classic 1st-gen funk breaks (Amen, Think, Funky Drummer, Apache...)")
        print("  2. gen2    - 16 canonical 2nd-gen jungle/DnB breaks (Tramen, Boymerang, Flow, Samurai...)")
        print("  3. hybrid  - 8 classic 1st-gen (keys 1-8) + 8 gen2 jungle breaks (keys 9-16)")
        choice = input("Pack [1/2/3, default 1]: ").strip().lower()
        pack_key = {"1": "classic", "classic": "classic", "2": "gen2", "gen2": "gen2", "3": "hybrid", "hybrid": "hybrid"}.get(choice, "classic")

    pack_label, catalog = PACKS[pack_key]
    entries = [dict(e) for e in catalog]

    write_samples_doc(doc_path, entries)
    print(f"\nWrote break catalog and length guide to: {doc_path}\n")
    print(f"Breakage 16-Slot Pack '{pack_key}' ({pack_label}):")
    for e in entries:
        print(f"  {e['slot']:2d}. {e['name']:15s}  ({e['artist']} - {e['title']})")
    print()
    print("Length guidance for your own breaks:")
    print("  Use cleanly trimmed 1-bar, 2-bar, or 4-bar loops (WAV/MP3/AIFF/FLAC) starting on Beat 1.")
    print("  Breakage automatically extracts 1 bar, normalizes to -1 dBFS, and resamples to 170 BPM.")
    print()

    ans = input(f"Would you like to download these free '{pack_key}' breaks for your own personal use? [y/N]: ").strip().lower()
    use_dl = ans in ("y", "yes")
    if not use_dl:
        folder = input("Enter a folder containing your own break files (up to 16 WAV/MP3 files): ").strip()
        if not folder:
            sys.exit("cancelled: no breaks selected")
        d = pathlib.Path(folder).expanduser()
        files = sorted(p for p in d.iterdir() if p.suffix.lower() in (".wav", ".mp3", ".aiff", ".aif", ".flac", ".m4a"))
        if not files:
            sys.exit(f"no audio files found in {d}")
        entries = []
        for i in range(16):
            f = files[i % len(files)]
            entries.append({"slot": i + 1, "name": f.stem.replace("_", " ").replace("-", " ")[:15], "file": str(f)})
    else:
        print("\nOptional: replace any slot(s) with your own break file (press Enter when done).")
        while True:
            pick = input("Slot number to replace (1-16, or Enter to continue): ").strip()
            if not pick:
                break
            try:
                idx = int(pick) - 1
                assert 0 <= idx < 16
            except (ValueError, AssertionError):
                print("  enter a number from 1 to 16")
                continue
            fp = input(f"  Path to audio file for slot {idx + 1}: ").strip().strip("'\"")
            if not fp:
                continue
            p = pathlib.Path(fp).expanduser()
            if not p.exists():
                print(f"  file not found: {p}")
                continue
            nm = input(f"  Display name [{p.stem[:15]}]: ").strip() or p.stem[:15]
            bs = input("  Total bars in file (1, 2, 4, 8, or Enter for auto): ").strip()
            bi = input("  Which bar to extract [1]: ").strip()
            entries[idx] = {
                "slot": idx + 1,
                "name": nm[:15],
                "file": str(p),
                "bars": int(bs) if bs.isdigit() else None,
                "bar": int(bi) if bi.isdigit() else 1,
            }
            print(f"  slot {idx + 1} updated -> {nm} ({p.name})")

    write_samples_doc(doc_path, entries)
    print("\nProcessing 16 breaks...")
    build_from_entries(entries, cache_dir / pack_key, out_path,
                       header_path=pathlib.Path(args.header) if args.header else None,
                       allow_download=use_dl)
    if args.push:
        push_brkb(out_path, port_name=args.port)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_setup = sub.add_parser("setup", help="interactive break-bank builder + optional USB upload")
    p_setup.add_argument("--pack", choices=tuple(PACKS.keys()), help="curated break pack (classic, gen2, or hybrid)")
    p_setup.add_argument("-o", "--out", default="work/breakage.brkb", help="output .brkb path")
    p_setup.add_argument("--cache", default="work/breaks_cache", help="local download cache folder")
    p_setup.add_argument("--doc", default="work/SAMPLES.md", help="manifest doc path shown to user")
    p_setup.add_argument("--header", help="also write C header (e.g. app/breaks.h)")
    p_setup.add_argument("--push", action="store_true", help="upload resulting .brkb to FM-1 over USB-MIDI")
    p_setup.add_argument("--port", help="MIDI port name override")

    p_build = sub.add_parser("build", help="non-interactive build from JSON manifest or folder of audio files")
    p_build.add_argument("source", help="JSON manifest path or directory of WAV/MP3 files")
    p_build.add_argument("-o", "--out", default="work/breakage.brkb", help="output .brkb path")
    p_build.add_argument("--cache", default="work/breaks_cache", help="local download cache folder")
    p_build.add_argument("--header", help="also write C header (e.g. app/breaks.h)")
    p_build.add_argument("--allow-download", action="store_true", help="allow downloading URLs in manifest (after user approval)")

    p_push = sub.add_parser("push", help="upload a .brkb break bank to FM-1 over USB-MIDI")
    p_push.add_argument("bank", help="path to .brkb file")
    p_push.add_argument("--port", help="MIDI port name override")

    p_ins = sub.add_parser("inspect", help="verify CRCs and list slots in a .brkb file")
    p_ins.add_argument("bank", help="path to .brkb file")

    p_man = sub.add_parser("manifest", help="write a curated 16-slot manifest JSON and SAMPLES.md")
    p_man.add_argument("--pack", choices=tuple(PACKS.keys()), default="classic", help="curated pack: classic, gen2, or hybrid")
    p_man.add_argument("-o", "--out", default="work/breaks_manifest.json", help="output JSON manifest")
    p_man.add_argument("--doc", default="work/SAMPLES.md", help="output SAMPLES.md doc")

    sub.add_parser("list-packs", help="list available curated 16-slot break packs (classic, gen2, hybrid)")

    p_hdr = sub.add_parser("from-header", help="pack an existing app/breaks.h losslessly into .brkb")
    p_hdr.add_argument("header", help="path to breaks.h")
    p_hdr.add_argument("-o", "--out", default="work/classic16.brkb", help="output .brkb path")

    p_pat = sub.add_parser("patch", help="replace specific slot(s) in an existing .brkb without re-encoding untouched slots")
    p_pat.add_argument("base", help="input .brkb file")
    p_pat.add_argument("-o", "--out", required=True, help="output .brkb file")
    p_pat.add_argument("--slot", action="append", required=True,
                       help="SLOT:NAME:FILE[:BARS[:BAR]] or SLOT:NAME:FILE@START_S:DUR_S (1-based SLOT)")

    args = ap.parse_args()
    if args.cmd == "setup":
        cmd_setup(args)
    elif args.cmd == "build":
        src = pathlib.Path(args.source).expanduser()
        if src.is_dir():
            files = sorted(p for p in src.iterdir() if p.suffix.lower() in (".wav", ".mp3", ".aiff", ".aif", ".flac", ".m4a"))
            if not files:
                sys.exit(f"no audio files found in {src}")
            entries = [{"slot": i + 1, "name": files[i % len(files)].stem.replace("_", " ").replace("-", " ")[:15],
                        "file": str(files[i % len(files)])} for i in range(16)]
        else:
            entries = json.loads(src.read_text())
        build_from_entries(entries, pathlib.Path(args.cache).expanduser(), pathlib.Path(args.out).expanduser(),
                           header_path=pathlib.Path(args.header) if args.header else None,
                           allow_download=args.allow_download)
    elif args.cmd == "push":
        push_brkb(pathlib.Path(args.bank).expanduser(), port_name=args.port)
    elif args.cmd == "inspect":
        info = inspect_brkb(pathlib.Path(args.bank).expanduser().read_bytes())
        print(f"BRKB v1 OK: {info['total_bytes']} bytes ({info['data_bytes']} B payload, {info['rate']} Hz)")
        for s in info["slots"]:
            print(f"  {s['slot']:2d}. {s['name']:15s}  {s['nsamples']} samples  ({s['nbytes']} B @ +{s['off']})")
    elif args.cmd == "manifest":
        _, catalog = PACKS[args.pack]
        out = pathlib.Path(args.out).expanduser()
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(catalog, indent=2) + "\n")
        write_samples_doc(pathlib.Path(args.doc).expanduser(), catalog)
        print(f"wrote {out} and {args.doc} (pack: {args.pack})")
    elif args.cmd == "list-packs":
        for key, (label, catalog) in PACKS.items():
            print(f"\n[{key}] {label}")
            for e in catalog:
                print(f"  {e['slot']:2d}. {e['name']:15s}  ({e['artist']} - {e['title']})")
    elif args.cmd == "from-header":
        blob = pack_from_header(pathlib.Path(args.header).expanduser())
        out = pathlib.Path(args.out).expanduser()
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(blob)
        print(f"wrote {out} ({len(blob)} bytes, lossless from {args.header})")
    elif args.cmd == "patch":
        base_blob = pathlib.Path(args.base).expanduser().read_bytes()
        info = inspect_brkb(base_blob)
        hdr_sz = 28 + 16 * 28
        base_payload = base_blob[hdr_sz:]
        # Keep existing raw ADPCM bytes for all 16 slots by default
        raw_slots = []
        for s in info["slots"]:
            adp = base_payload[s["off"]:s["off"] + s["nbytes"]]
            raw_slots.append([s["name"], s["nsamples"], adp])
        for spec in args.slot:
            parts = spec.split(":", 2)
            if len(parts) != 3:
                sys.exit(f"bad --slot spec {spec!r}")
            idx = int(parts[0]) - 1
            if not (0 <= idx < 16):
                sys.exit(f"slot must be 1..16 (got {parts[0]})")
            name = parts[1].strip().lower()[:15]
            fspec = parts[2]
            start_s = dur_s = None
            bars = None
            bar = 1
            if "@" in fspec:
                fpath_s, span = fspec.rsplit("@", 1)
                a, b = span.split(":", 1)
                start_s, dur_s = float(a), float(b)
            else:
                fpath_s = fspec
                if ":" in fpath_s and not pathlib.Path(fpath_s).exists():
                    fp_parts = fpath_s.rsplit(":", 2)
                    if len(fp_parts) == 3 and fp_parts[1].isdigit() and fp_parts[2].isdigit():
                        fpath_s, bars, bar = fp_parts[0], int(fp_parts[1]), int(fp_parts[2])
                    else:
                        fp_parts = fpath_s.rsplit(":", 1)
                        if len(fp_parts) == 2 and fp_parts[1].isdigit():
                            fpath_s, bars = fp_parts[0], int(fp_parts[1])
            pcm, meta = process_break(pathlib.Path(fpath_s).expanduser(), bars=bars, bar=bar,
                                      start_s=start_s, dur_s=dur_s)
            ns = min(len(pcm), BRKB_MAX_SAMPLES)
            adp = encode_adpcm(pcm[:ns])
            old_name = raw_slots[idx][0]
            raw_slots[idx] = [name, ns, adp]
            print(f"  slot {idx + 1:2d}: {old_name:15s} -> {name:15s}  ({meta['src_bpm']} BPM -> 170 BPM, {len(adp)} B)")
        payload = bytearray()
        descs = bytearray()
        for nm_s, ns, adp in raw_slots:
            off = len(payload)
            payload.extend(adp)
            nm = nm_s.strip().lower()[:15].encode("ascii", "replace").ljust(16, b"\x00")
            descs.extend(struct.pack("<III16s", off, ns, len(adp), nm))
        if len(payload) > BRKB_MAX_DATA:
            sys.exit(f"bank payload {len(payload)} B exceeds FM-1 flash window {BRKB_MAX_DATA} B")
        data_crc = zlib.crc32(payload) & 0xFFFFFFFF
        hdr_zero = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, 0) + bytes(descs)
        hdr_crc = zlib.crc32(hdr_zero) & 0xFFFFFFFF
        hdr = struct.pack("<4sIIIIII", BRKB_MAGIC, BRKB_VER, 16, BRKB_RATE, len(payload), data_crc, hdr_crc) + bytes(descs)
        out = pathlib.Path(args.out).expanduser()
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(hdr + bytes(payload))
        print(f"wrote {out} ({len(hdr) + len(payload)} bytes)")


if __name__ == "__main__":
    main()
