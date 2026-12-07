#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Jungle / DnB sound-designer personas grounded in real 90s/00s studio techniques on Breakage's 8-block BRG1 IR.

Reads a BRG1 preset (from file or pulled read-only from the FM-1 over USB MIDI), gives the persona
the full hardware catalog (16 breaks + variations, 16 basslines + sound-slot map, 16 pad chord patterns,
16 SFX voices, 15 FX modes, master color/comp/pump) plus grounded studio techniques, validates/clamps/loop-checks
the returned JSON patch diff, and writes a ready-to-load breakage_preset.py JSON.

Usage:
    python3 tools/brg1_persona.py PERSONA --in PRESET.json --out OUT.json [--scope full|bass|pads|sfx|fx_mix|arrangement] [--keep-break]
    python3 tools/brg1_persona.py PERSONA --live --out OUT.json [--scope ...] [--push]
    python3 tools/brg1_persona.py --list

Personas: goldie, dillinja, alexreece, raykeith, bukem, photek
"""
from __future__ import annotations

import argparse
import datetime
import json
import os
import pathlib
import re
import sys
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(HERE))

import brg1  # noqa: E402

DEFAULT_URL = "https://openrouter.ai/api/v1"
DEFAULT_MODEL = "anthropic/claude-sonnet-4"


def _llm_key() -> str:
    return (
        os.environ.get("BREAKAGE_LLM_KEY")
        or os.environ.get("OPENROUTER_API_KEY")
        or os.environ.get("OPENAI_API_KEY")
        or ""
    )


def _parse_json_reply(text: str) -> dict:
    s = text.strip()
    m = re.search(r"```(?:json)?\s*(\{.*?\})\s*```", s, re.S)
    if m:
        s = m.group(1)
    else:
        lo, hi = s.find("{"), s.rfind("}")
        if lo >= 0 and hi > lo:
            s = s[lo:hi + 1]
    return json.loads(s)

PERSONAS = {
    "goldie": (
        "Goldie (Metalheadz / Rob Playford)",
        """STUDIO GROUNDING (*Timeless*, *Inner City Life*, *Angel*, *Terminator*, *Kemistry*, Berwick St. Studios):
- TEMPO: 158-162 BPM (classic mid-90s *Timeless* pocket - deep, spacious, heavy swing).
- DUB MINIMALISM FIRST (DO NOT CLUTTER!): Classic Metalheadz is built on huge negative space - cavernous emptiness between crisp break chops and one massive slow-moving bass/chord statement. NEVER have all 4 parts playing busy patterns at once!
- DUAL BREAKS & AKAI CHOPPING (HIGH VARIATION REQUIRED): Anchor Break 1 with `4 terminator` (gen2) or `[1, 10]` amen + soul pride (classic), and layer Break 2 (`parts.layer`) softly with `14 metropolis` or `15 shadow box` (HPF `350-650 Hz`, `tight: 75-90`, subtle stereo spread `break_pan: -12..-6`, `layer_pan: +12..+22`, `layer.db: -6..-4`). Use 5-6 contrasting variations in `var_set` (`4` ghost, `6` half-time, `8` shuffle, `9` roll 4, `11` speed roll). Crisp and upfront (`break sends.reverb: 10-20`, `fit: "slice"`, `xfade_ms: 2-4`).
- BASS (Sparse Monolithic Sub + *Terminator* Stereo Reese): Use ONLY a sparse line: `1 one note` (reese - just 2 notes per 2 bars!) or `9 triplet hold` (reese), and include `3` (`drop` - drops bar 2 for dub space!) + `2` (`oct tail`) in `var_set`. Solid mono `sub` (`0.85-0.95`) under wide stereo detuned `fatsaw` (`count: 5-6`, `spread: 45-65` cents), Terminator pitch-glide (`glide: 45-90ms`), slow filter-env attack (`eatt: 100-220ms`), warm Mackie `drive: 2.8-4.2`, and slow 2-bar `threecycle-two-bar` breath (`2n`/`1m`/`4n`, sine/triangle).
- PADS (Sparse Cavernous Stereo E-mu Vintage Keys / JV-1080 Wash): Use **`16 space`** (only 2 chords per 2 bars!) with `var_set: [3]` (`half` - ONE lone dark minor11 chord every 2 bars ringing out into infinity!). Use the `metalheadz` or `jv choir` stereo shimmer voice (or custom dark `SAW SQR` strings: `drift: 14-22`, `att: 200-380ms`, `sus: 0.75-0.85`, `rel: 2200-3400ms`, slow `notch`), washed deep into `lush` reverb (`sends.reverb: 108-122`) + `chorus` (`sends.mod: 65-90`) + subtle `delay` (`35-55`), tucked cleanly (`db: -6..-3`).
- SFX: **MUTE SFX (`mute: true`)** so the negative space stays hypnotic and uncluttered.
- MASTER: Warm `tape` glue (`color_amt: 48-65`), moderate `comp: 52-66`, gentle `pump: 22-34`.""",
    ),
    "dillinja": (
        "Dillinja (Valve / Test / Metalheadz)",
        """STUDIO GROUNDING (*The Angels Fell*, *Silver Blade*, *Deadly Deep Subs*, *Hard Noize*, Capone *Friday*, Valve Sound System):
- TEMPO: 172-175 BPM (punishing Valve club tempo).
- DUB MINIMALISM FIRST (CRITICAL - DO NOT CLUTTER!): Dillinja's heaviest tracks are shockingly SPARSE - ruthless Valve sound-system minimalism where massive sub-bass and brutal chopped breaks dominate empty dark space.
- DUAL BREAKS (E-mu E6400 Heavy Chopping - HIGH VARIATION REQUIRED): Anchor Break 1 with `5 angels fell` or `6 terrain` (gen2) / `[4, 12]` apache + worm (classic), and slam a tight high-passed Break 2 top-layer (`1 tramen` or `13 samurai`, `layer_hpf_hz: 450-800`, `layer_tight: 65-80`, `break_pan: -8`, `layer_pan: +14`, `layer.db: -5..-2`). Use 5-6 dramatic variations in `var_set` (`[3, 5, 6, 9, 10, 11]`). Bone-dry upfront (`break sends.reverb: 0-6`, `delay: 0`), pushed hot (`break db: +1..+3`).
- REDLINING THE MACKIE 1604 DESK & AKAI SAMPLER: Push `master.color_type: "sampler"` or `"tape"` (`color_amt: 92-118`, `color_mix: 88-112`), heavy `master.comp: 88-112`, strong beat-keyed `master.pump: 52-74` (`pump_rel: 42-58`), hot `master.level: 104-118`, low EQ boost (`eq_lo: 74-84`).
- BASS (Monolithic Sparse Valve Sub-to-Saw Weight): Pick a SPARSE, heavy line: **`1 one note`** (`reese` - 2 huge notes per 2 bars!) or **`2 foghorn`** (`foghorn` - 2 massive hits per 2 bars!). Include `3` (`drop` - drops bar 2 for pure dub drop-out!) and `8`/`10` in `var_set`. Edit the MATCHING bass sound slot (`reese` for line 1, `foghorn` for line 2): massive mono `sub: 0.95-1.0`, extreme Mackie `drive: 7.5-9.6`, `fatsaw` or `fatsquare`, dark resonant `cut: 260-420 Hz`, `q: 5.5-8.5`, tight `rel: 16-28ms`, and brutal lurching `threecycle` filter tears (`square`/`sawdown`, `4n -> 16n -> 32n`, `8/4/4`, `global.lfo_oct: 0`).
- ANTI-LIQUID DUB STINGER PAD (ULTRA-SPARSE!): Use **`16 space`** (ONLY 2 hits per 2 bars!) with **`var_set: [3, 6]`** (`half` / `short` -> ONE lone metallic Blade Runner stinger echoing every 2 bars into dark dub space!), pitched dark (`pad_oct: -2` or `-1`):
  * Voice: `waves: "SQR SQR"` or `"SIN SQR"`, **HIGH HARD SYNC (`sync: 5.5-7.6`)** for dissonant metallic clang, **EXTREME `drift: 28-38 cents`**, **RAZOR-SHORT (`att: 1ms`, `dec: 45-75ms`, `sus: 0.0`, `rel: 50-85ms`)**, `q: 7.5-10.5`, `drive: 7.8-9.8`, fast `RANDOM` or `SQUARE` cutoff LFO.
  * FX: Throw that single sparse dissonant stab into dark feedback **`delay` (`1/8T` or `1/8D`, `sends.delay: 100-120`, repeats `92-108`, dark tone `44-58`)** + **`chaos echo` or `space echo` (`sends.reverb: 75-98`)** + **`lofi` (`sends.mod: 60-85`)**, tucked at `db: -7..-4` so the echoes haunt the empty dub gaps!
- SFX: **MUTE SFX (`mute: true`)** (let the lone dissonant delayed metallic stab + cavernous sub + wildly chopped breaks own the space cleanly).""",
    ),
    "alexreece": (
        "Alex Reece (Metalheadz / 4th & Broadway)",
        """STUDIO GROUNDING (*Pulp Fiction*, *The Flow*, *Basic Principles*, *Feel the Sunshine*, *Jazz Master*, Metalheadz / Island):
- TEMPO: 162-166 BPM (cool, sleek, swaggering two-step jazz-step groove).
- TWO-STEP MINIMALIST DISCIPLINE: Alex Reece stripped jungle down to razor-clean swing, open space, and infectious groove. Every element breathes: NO chaotic mashup clutter, NO distorted neuro screech, NO siren spam!
- DUAL BREAKS (*Pulp Fiction* + *The Flow* Stereo Stepper): Pair `10 pulp fiction` on Break 1 (snappy two-step kick/snare pocket, `break_pan: -10`, `break_tight: 95`, bone-dry `sends.reverb: 6-14`) with `9 the flow` on Break 2 (`layer_hpf_hz: 380-550`, `layer_tight: 85-95`, `layer_pan: +18`, `layer.db: -4..-2`) for effortless stereo jazz-ride/shaker shimmer! Keep variations tasteful and groovy (`var_set: [1, 4, 5, 8]` - ghost, no-kick breath, two-step, shuffle).
- BASS (Deep Round Rolling 808 Sub - *Pulp Fiction* Bounce): Choose a hypnotic, buoyant 808 line: **`4 quarter long`** (`808`) or **`10 dotted 8ths`** (`808`) or **`8 fake triplet`** (`808`), with classy minimal variations (`var_set: [2, 3, 5]` - oct tail, drop, staccato). Edit `bass.808`: warm clean `sine` (`drive: 1.6-2.4`, punchy subtle pitch-drop `pamt: 10-16`, `pdec: 18-28ms`, silky `glide: 18-38ms`, `lfo: "off"`, `global.lfo_oct: 0.0`) - round, musical, booming without buzz.
- PADS (Cool Jazz-Step Rhodes / Warm Velvet Chords): Choose **`2 i - bVII`** (F min9 -> Eb maj9!) or **`6 bukem`** or **`15 min 6/9`** (`pad_oct: 0`), `var_set: [1, 3, 5]`. Use the warm stereo **`bukem pad`** or **`omni piano`** character (smooth `SAW SAW` or `SQR SAW` Rhodes warmth, low `drive: 1.4-2.2`, gentle shimmer, `sends.delay: 60-85` with wide stereo ping-pong `delay_width: 110-127`, `sends.reverb: 78-98` on `plate` or `hall`, gentle `chorus` `sends.mod: 35-55`, balanced at `db: -5..-2`).
- SFX: **MUTE SFX (`mute: true`)** (or ultra-subtle `13 vinyl` at `-14 dB`, never harsh horns).
- MASTER: Clean, punchy, warm analog hi-fi - subtle `tape` glue (`color_amt: 30-46`, `color_mix: 40-58`), light-medium `comp: 44-58`, smooth groove `pump: 24-38`, subtle air (`eq_hi: 66-72`).""",
    ),
    "bukem": (
        "LTJ Bukem (Good Looking Records)",
        """STUDIO GROUNDING (*Atlantis (I Need You)*, *Demon's Theme*, *Horizons*, *Music*, *Logical Progression*):
- TEMPO: 162-166 BPM (hypnotic, rolling Good Looking pace).
- BREAKS (Bone-Dry Crisp Akai S1000 Funk Shuffle vs. Wet Cavernous Pads): Choose `1 amen brother` (*Atlantis*!), `5 hot pants`, `10 soul pride`, or `2 funky drummer` (classic) / `2 boymerang` + `16 jungle think` (gen2), cycling fluid rolling variations (`ghost`, `shuffle`, `two-step`). Keep the break **bone-dry and upfront** (`break sends.reverb: 0-12`, `delay: 0-10`) for that signature Good Looking rough-vs-smooth contrast!
- BASS (Hypnotic Floating 808 / Clean Sine Sub): Choose rolling, spacious lines like `4 quarter long` (808), `10 dotted 8ths` (808), `11 footwork` (sub), or `15 roller` (reese made ultra-clean). Pure round `sine` sub (`drive: 1.1-1.8`, subtle `glide: 15-45ms`, `lfo: "off"`, `global.lfo_oct: 0.0`) - NEVER harsh wobble or distortion; the sub glides effortlessly beneath the pads.
- PADS (STAR OF THE MIX - Roland JV-1080 / Korg Wavestation Jazz Fusion): Choose jazz-harmony patterns: **`6 bukem`** (F min9 -> Db maj9!), `15 min 6/9`, `2 i - bVII`, or `5 fourths` (`pad_oct: 0`). Use the stereo **`bukem pad`** or **`jv choir`** voice (or glassy Rhodes/bell-pad shimmer: `waves: "SAW SIN"` or `"SIN SQR"`, gentle `sync: 1.4-2.4`, `drift: 8-16`, `att: 120-200ms`, `rel: 1400-2600ms`, `drive: 1.2-1.8`), pushed far back in **`hall` or `lush` reverb (`sends.reverb: 95-120`)** + **wide stereo ping-pong `delay` (`delay_width: 127`, `sends.delay: 65-95`)** + gentle `chorus` (`sends.mod: 45-75`).
- SFX (Detroit Techno *Surkit* Bleep / Ambient Ear Candy): Unmute `sfx` softly (`db: -11..-6`) using `11 bleeps` (*Atlantis* Detroit-techno bleep homage!), `16 sonar`, or `13 vinyl` drenched in stereo delay (`sfx_delay_mix: 80-110`) and reverb (`sfx_reverb_mix: 85-115`), sparse variation (`half` or `space`/retrigger).
- MASTER: Open, spacious, hi-fi dynamics - light `comp: 28-46`, gentle `pump: 10-24`, subtle `tape` warmth (`color_amt: 25-45`, `color_mix: 30-50`), gentle top-end air (`eq_hi: 68-75`).""",
    ),
    "raykeith": (
        "Ray Keith (Dread Recordings)",
        """STUDIO GROUNDING (*Terrorist*, *Chopper*, *Dark Soldier*, *Sing Time*, Dread Recordings ragga/jump-up jungle):
- TEMPO: 169-174 BPM (high-energy Dread dancefloor jungle).
- DUAL BREAKS (Raw Dread Ragga Tear-Out): Anchor Break 1 with `3 terrorist` (gen2) or `[1, 3]` amen + think (classic), and stack a chopped Break 2 top-layer (`7 bombscare` or `16 jungle think`, `layer_hpf_hz: 320-520`, `layer_tight: 75-90`, `break_pan: -10`, `layer_pan: +15`, `layer.db: -4..-2`) with lively ragga chops (`var_set: [5, 7, 9, 11]` - two-step, kick on 3, roll 4, speed roll).
- BASS (*Terrorist* Reese / Dread 808 Womp): Choose bouncy lines like `6 jump up` (womp), `16 roller up` (womp), `8 fake triplet` (808), or `15 roller` (reese). Either punchy pitch-drop 808 subs + rubbery filter-envelope womps (`eamt: 1800-3400`, fast `eatt: 8-35ms`, `edec: 75-150ms`, strong `sub: 0.75-0.9`, Mackie `drive: 4.5-6.5`), OR classic Dread stereo reese with bouncy straight-to-triplet `threecycle` skips (`8n`, `8t`, `16t`, `16n`).
- PADS (Short Dub/Rave Stabs, NOT Liquid Washes): Choose `1 dub offbeat`, `10 3-3-2`, or `14 rave`. Use punchy **`rave`** or **`omni piano`** reggae/dub organ or rave piano stabs (`SQR SAW` or `SAW SQR`, `att: 1-4ms`, `dec: 90-180ms`, `sus: 0.0`, `rel: 80-160ms`, `drive: 3.2-5.5`) thrown into heavy rhythmic `1/8T` or `1/8D` ping-pong dub delay (`sends.delay: 85-115`).
- SFX (Sound System Culture - UNMUTE!): Unmute `sfx` (`mute: false`, `db: -7..-3`) with `2 dub siren`, `1 wheel up`, or `9 air horn` (`var_set: [3, 6]` - half/long so it punctuates rather than spams!) with big dub delay (`sfx_delay_mix: 85-115`) and reverb (`sfx_reverb_mix: 65-95`).
- MASTER: Punchy club weight (`comp: 72-90`, `pump: 42-60`, warm `tape` or `sampler` drive `color_amt: 60-82`).""",
    ),
    "photek": (
        "Photek (Science / Metalheadz)",
        """STUDIO GROUNDING (*Ni Ten Ichi Ryu*, *Seven Samurai*, *Rings Around Saturn*, *UFO*, *The Hidden Camera*):
- TEMPO: 160-166 BPM (tense, hyper-precise martial-arts groove).
- BREAKS (Surgical Minimalism): Choose tight, dry funk breaks like `13 samurai` + `11 breakbeat 6b` (gen2) or `6 cold sweat`, `11 kool is back`, `13 tighten up` (classic) with disciplined, sparse variation cycles (`ghost`, `kick 3`, `less ghost`/`no kick`). Keep drums razor-dry (`sends.reverb: 0-8`).
- BASS (Austere Focused Sub / Surgical FM): Choose minimal lines like `1 one note`, `5 eighths` (fm), `13 neuro`, or `14 2-step`. Clean focused sub or tight woody 2-op `fmsine` pluck (`harm: 1.5-3.0`, crisp `ienv`, short `idec: 40-120ms`, tight `rel: 10-25ms`, zero mud, restrained `drive: 1.8-3.5`).
- ANTI-LIQUID PADS (Icy Dark Koto / Metallic Dub Hits): Choose `16 space`, `5 fourths`, or `1 dub offbeat` (`pad_oct: -1` or `0`). Sharp, icy hollow metallic plucks (`waves: "SQR SQR"` or `"SIN SQR"`, `sync: 3.0-6.0`, `att: 1-3ms`, `dec: 60-140ms`, `sus: 0.0`, `rel: 90-220ms`, `notch: 1200-3200 Hz`, `ndepth: 1.8`, `q: 4-8`) echoing into cold `studio M` / `room` / `space echo` + `phaser` (`sends.delay: 80-110`, `sends.reverb: 55-85`, `sends.mod: 45-70`).
- SFX: Subtle menacing `16 sonar`, `15 ufo`, or `13 vinyl` tucked into negative space (`db: -10..-6`).
- MASTER: Clinical, wide dynamic range (`comp: 45-62`, minimal `pump: 8-22`, `color_type: "off"` or light `"sampler"` crunch).""",
    ),
}

GEN2_BREAK_NAMES = [
    "tramen", "boymerang", "terrorist", "terminator", "angels fell", "terrain", "bombscare", "hurt u so",
    "the flow", "pulp fiction", "breakbeat 6b", "helicopter", "samurai", "metropolis", "shadow box", "jungle think",
]

# Full firmware catalog passed to personas so they can pick real breaks, basslines, pad patterns, SFX, and FX!
CATALOG = {
    "breaks_1_to_16_classic": {str(i + 1): name for i, name in enumerate(brg1.BREAK_NAMES)},
    "breaks_1_to_16_gen2": {str(i + 1): name for i, name in enumerate(GEN2_BREAK_NAMES)},
    "break_vars_1_to_11": "1..4=ghost/kick tweaks, 5=two-step, 6=half-time/kick-kick, 7=kick on 3, 8=shuffle/half-time, 9=roll 4, 10=half x2/speed roll, 11=speed roll/stutter",
    "bass_lines_1_to_16_with_sound_slot": {
        str(i + 1): f"{name} (uses bass sound '{brg1.BASS_SOUND_NAMES[brg1.BASS_LINE_SOUND[i]]}')"
        for i, name in enumerate(brg1.BASS_LINE_NAMES)
    },
    "bass_vars_1_to_11": "1=ghost, 2=oct tail, 3=drop, 4=push, 5=staccato, 6=tie/split, 7=fifth, 8=retrigger, 9=turnaround, 10=echo, 11=bounce",
    "pad_patterns_1_to_16": {str(i + 1): name for i, name in enumerate(brg1.PAD_PAT_NAMES)},
    "pad_sounds_0_to_9": {str(i): name for i, name in enumerate(brg1.PAD_SOUND_NAMES)},
    "pad_vars_1_to_11": "1=offbeat, 2=push, 3=half, 4=echo, 5=legato, 6=short, 7=one a bar, 8..11=octave/inversion moves",
    "sfx_1_to_16": {str(i + 1): name for i, name in enumerate(brg1.SFX_NAMES)},
    "sfx_vars_1_to_11": "1=offbeat, 2=push, 3=half, 4=double, 5=short, 6=long, 7=up, 8=down, 9=flip, 10=stutter, 11=throw",
    "fx_picks": brg1.FX_PICKS,
    "fx_knob_guide": {
        "delay": "[time(0=1/32,52=1/8T,78=1/8,92=1/4T,108=1/8D,118=1/4), fine(64=0), repeats, tone(lowpass)]",
        "reverb": "plate=[size,motion,tone,damp], SPU(room/studio/hall/half echo/space echo/chaos echo/one echo)=[size,decay,tone(>64=highpass),damp], lush=[size,decay,tone,damp]",
        "mod": "chorus=[rate,depth,fb,width], lofi=[rate,bits,smooth,width], phaser=[freq,depth,rate,fb]",
    },
}

BRG1_SYSTEM_PROMPT = """You are a legendary jungle / drum & bass producer designing a complete, authentic live patch on the M-VAVE FM-1 running the `Breakage` firmware.

You are given:
  - CATALOG: every compiled-in break (1..16), bassline (1..16 + WHICH bass sound slot each line plays!), pad chord pattern (1..16), SFX voice (1..16), and FX mode.
  - CURRENT_BRG1: the unit's current 8-block BRG1 JSON IR.
  - ALLOWED_SCHEMA: exact legal ranges/enums for every editable field.

CRITICAL HARDWARE RULES:
1. BASS SOUND SLOT MATCHING: Each bassline 1..16 plays a specific bass sound slot (shown in CATALOG.bass_lines_1_to_16_with_sound_slot). If you change `parts.bass.pat_set` / `pat_now`, you MUST edit the matching `bass.<sound>` slot (e.g., if `pat_set=[1]` ("one note"), edit `bass.reese`; if `pat_set=[13]` ("neuro"), edit `bass.neuro`; if `pat_set=[4]` ("quarter long"), edit `bass.808`)! Also set `pat_now` to the first key in `pat_set` and `var_now` to 0 or the first key in `var_set`.
2. GLOBAL LFO vs BASS LFO INTERACTION: `global.lfo_to="bass"` with `global.lfo_oct > 0` MULTIPLIES the bass cutoff on top of `bass.<sound>.lfo`. Never blindly stack two heavy wobbles: either set `global.lfo_oct=0` when designing `bass.<sound>.lfo`, OR use `global.lfo` (with `bass.<sound>.lfo="off"`), OR route `global.lfo_to="break"`.
3. THREECYCLE LOOP-LOCK RULE (applies to BOTH `lfo` and `bass.<sound>` whenever `lfo` is "threecycle" or "threecycle-two-bar"):
   Period in 16ths: 2m=32, 1m=16, 2n=8, 4n=4, 8n=2, 8t=4/3, 16n=1, 16t=2/3, 32n=0.5.
   Each stage length s[k] (after proportional scaling to 32 for `threecycle-two-bar`) MUST equal a whole number of cycles >= 1 (so `8t` needs a multiple of 4, `16t` needs a multiple of 2). For `threecycle`, `s[0]+s[1]+s[2]` MUST divide 32 (8, 16, or 32).
4. BE BOLD AND COMMITTED TO YOUR STUDIO SOUND: Do NOT make generic safe liquid DnB unless you are LTJ Bukem! Pick the exact break, BPM, bassline, pad sound design (lush orchestral vs. razor-short hard-sync dissonant stingers vs. icy metallic dub hits), SFX punctuation, FX bus, and master color/comp/pump that unmistakably sound like your real records.

Return JSON ONLY (no prose, no markdown fences):
{
  "name": "<2-4 word track/patch title>",
  "why": "<2 sentences citing the exact studio techniques & hardware moves you made across break, bass, pads/SFX, and master>",
  "patch": { <ONLY the blocks/fields you want to change, strictly matching ALLOWED_SCHEMA> }
}"""


def chat_brg1(msgs, model, url=None, temperature=0.9, timeout=180, max_tokens=5000):
    u = (url or os.environ.get("BREAKAGE_LLM_URL") or DEFAULT_URL).rstrip("/")
    body = json.dumps({"model": model, "messages": msgs, "temperature": temperature, "max_tokens": max_tokens}).encode()
    hdr = {"Content-Type": "application/json", "X-Title": "fm1 breakage persona"}
    k = _llm_key()
    if k:
        hdr["Authorization"] = "Bearer " + k
    req = urllib.request.Request(u + "/chat/completions", body, hdr)
    with urllib.request.urlopen(req, timeout=timeout) as r:
        j = json.load(r)
    ch = j["choices"][0]
    if ch.get("finish_reason") == "length":
        raise ValueError("the model's reply was cut off at the length limit")
    return ch["message"]["content"]


def validate_patch_lfo(ir: dict) -> list[str]:
    probs = []
    g = ir.get("global") or {}
    if g.get("lfo_oct", 0) > 0:
        c = brg1.three_check(ir.get("lfo") or {})
        if c and c["problems"]:
            probs.extend(f"global lfo: {p}" for p in c["problems"])
    for sname, sd in (ir.get("bass") or {}).items():
        c = brg1.three_check(sd)
        if c and c["problems"]:
            probs.extend(f"bass.{sname}: {p}" for p in c["problems"])
    return probs


def run_persona(ir: dict, persona_key: str, scope: str = "full", keep_break: bool = False,
                url: str | None = None, model: str | None = None) -> dict:
    if persona_key not in PERSONAS:
        raise ValueError(f"unknown persona {persona_key!r}; choose from {', '.join(PERSONAS)}")
    who, ear = PERSONAS[persona_key]
    model = model or os.environ.get("BREAKAGE_LLM_MODEL") or DEFAULT_MODEL

    system = BRG1_SYSTEM_PROMPT + f"\n\nYOUR PERSONA: {who}\n{ear}"
    user_payload = {
        "scope": scope,
        "catalog": CATALOG,
        "summary": brg1.summarize_context(ir),
        "current_brg1": ir,
        "allowed_schema": brg1.schema_for_scope(scope),
    }
    extra = " Keep the current breakbeat and BPM unchanged." if keep_break else " Choose your own authentic breakbeat, variations, bassline, pad pattern/sound, SFX, FX, and BPM from CATALOG."
    msgs = [
        {"role": "system", "content": system},
        {"role": "user", "content": json.dumps(user_payload, indent=1) + f"\n\nDesign a definitive {who} {scope} patch as JSON.{extra}"},
    ]

    reply = chat_brg1(msgs, model, url=url, temperature=0.95)
    parsed = _parse_json_reply(reply)
    new_ir, changes = brg1.apply_patch(ir, parsed.get("patch") or {}, scope=scope)
    probs = validate_patch_lfo(new_ir)
    retried = False
    if probs:
        msgs += [
            {"role": "assistant", "content": reply},
            {"role": "user", "content": "Your threecycle breaks the loop-lock rule: " + "; ".join(probs)
             + ". Fix the stage lengths/rates while keeping your musical idea and return the full JSON again."},
        ]
        reply2 = chat_brg1(msgs, model, url=url, temperature=0.6)
        parsed2 = _parse_json_reply(reply2)
        cand_ir, cand_changes = brg1.apply_patch(ir, parsed2.get("patch") or {}, scope=scope)
        cand_probs = validate_patch_lfo(cand_ir)
        if len(cand_probs) <= len(probs):
            parsed, new_ir, changes, probs = parsed2, cand_ir, cand_changes, cand_probs
        retried = True

    return {
        "persona": who,
        "scope": scope,
        "model": model,
        "name": str(parsed.get("name") or f"{who} {scope}")[:40],
        "why": str(parsed.get("why") or "")[:600],
        "changes": changes,
        "lfo_problems": probs,
        "retried": retried,
        "ir": new_ir,
        "blob": brg1.encode(new_ir),
    }


def pull_live_blob() -> bytes:
    from fm1_wire import ask
    got = ask(0x5A, want=(0x12, 0x11), timeout=10)
    if not got:
        sys.exit("no answer from FM-1 (is Breakage connected on USB?)")
    chunks = {}
    for _, b in got:
        off = b[0] << 7 | b[1]
        nb = b[2:]
        chunks[off] = bytes((nb[i] << 4 | nb[i + 1]) for i in range(0, len(nb) - 1, 2))
    return b"".join(chunks[k] for k in sorted(chunks))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("persona", nargs="?", choices=list(PERSONAS.keys()))
    ap.add_argument("--list", action="store_true", help="list available personas")
    ap.add_argument("--in", dest="src", help="input BRG1 preset (.json or .bin)")
    ap.add_argument("--live", action="store_true", help="pull current live patch read-only from FM-1 over USB MIDI")
    ap.add_argument("--out", help="output preset JSON (compatible with tools/breakage_preset.py load)")
    ap.add_argument("--scope", default="full", choices=["full", "bass", "pads", "sfx", "fx_mix", "arrangement"])
    ap.add_argument("--keep-break", action="store_true", help="keep the input preset's breakbeat and BPM")
    ap.add_argument("--model", help="override LLM model")
    ap.add_argument("--url", help="override OpenAI-compatible base URL")
    ap.add_argument("--push", action="store_true", help="push resulting preset to FM-1 via breakage_preset.py (opt-in)")
    args = ap.parse_args()

    if args.list or not args.persona:
        for k, (name, desc) in PERSONAS.items():
            print(f"=== {k}: {name} ===\n{desc}\n")
        return

    if args.live:
        blob = pull_live_blob()
    elif args.src:
        blob = brg1.load_preset_blob(args.src)
    else:
        sys.exit("specify --in PRESET.json or --live")

    ir = brg1.decode(blob)
    res = run_persona(ir, args.persona, scope=args.scope, keep_break=args.keep_break, url=args.url, model=args.model)

    out_path = args.out or str(ROOT / "app" / "presets" / f"{args.persona}_{args.scope}_{datetime.datetime.now().strftime('%H%M%S')}.json")
    payload = {
        "saved": datetime.datetime.now().isoformat(timespec="seconds"),
        "size": len(res["blob"]),
        "persona": res["persona"],
        "scope": res["scope"],
        "title": res["name"],
        "why": res["why"],
        "changes": res["changes"],
        "summary": brg1.summarize_context(res["ir"]),
        "ir": res["ir"],
        "blob": res["blob"].hex(),
    }
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "w") as f:
        json.dump(payload, f, indent=1)

    print(f"{res['persona']} [{res['scope']}]: \"{res['name']}\" ({len(res['changes'])} fields changed)")
    print(f"  summary: {payload['summary']}")
    print(f"  why: {res['why']}")
    print(f"  saved: {out_path} ({len(res['blob'])} bytes)")
    if res["lfo_problems"]:
        print(f"  warning: LFO checks: {res['lfo_problems']}")

    if args.push:
        import breakage_preset
        breakage_preset.load(out_path)


if __name__ == "__main__":
    main()
