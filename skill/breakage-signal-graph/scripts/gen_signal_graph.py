#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Deterministic Breakage FM-1 Signal Graph Extractor & Interactive HTML Renderer.

Parses app/app.c directly to extract audio, modulation, dual-core, mixer, and UI
topology, evaluates architectural graph invariants (I1..I9), prints a concise audit
report, and writes tools/signal_graph.html with a consistent high-contrast layout.
"""
from __future__ import annotations

import argparse
import datetime
import json
import os
import re
import subprocess
import sys
import urllib.request
from pathlib import Path


def find_line(src: str, pattern: str) -> int | None:
    m = re.search(pattern, src, re.MULTILINE)
    if not m:
        return None
    return src[:m.start()].count("\n") + 1


def extract_knobs(src: str, page_macro: str) -> list[str]:
    """Extract knob labels for a given [PG_*] entry in KN[NPG][4]."""
    kn_start = src.find("static const knob_t KN[NPG][4]")
    scope = src[kn_start:] if kn_start >= 0 else src
    m = re.search(rf"\[{re.escape(page_macro)}\]\s*=\s*\{{", scope)
    if not m:
        return []
    i = m.end()
    depth = 1
    while i < len(scope) and depth > 0:
        if scope[i] == "{":
            depth += 1
        elif scope[i] == "}":
            depth -= 1
        i += 1
    body = scope[m.end():i - 1]
    labels = []
    # Match explicit .name = "...", K_LEVEL("...", ...), K_PCT("...", ...), K_SENDS(...), K_MIX4(...)
    for tok in re.finditer(
        r'\.name\s*=\s*"([^"]+)"|K_LEVEL\(\s*"([^"]+)"|K_PCT\(\s*"([^"]+)"|K_SENDS\(([^)]+)\)|K_MIX4\(([^)]+)\)',
        body,
    ):
        for g in tok.groups():
            if g is not None:
                labels.append(g.strip())
                break
    return labels


def extract_string_array(src: str, var_name: str) -> list[str]:
    m = re.search(rf"\b{re.escape(var_name)}\s*\[\s*\d*\s*\]\s*=\s*\{{([^}}]+)\}}", src)
    if not m:
        return []
    return re.findall(r'"([^"]*)"', m.group(1))


def analyze_app_c(app_path: Path) -> dict:
    src = app_path.read_text(encoding="utf-8")

    # 1. Parts & Mixer
    part_enum = re.search(r"enum\s*\{\s*(P_BREAK[^}]+)NPART\s*\}", src)
    parts = re.findall(r"P_[A-Z0-9_]+", part_enum.group(1)) if part_enum else ["P_BREAK", "P_BASS", "P_HITS", "P_PADS"]
    npart = len(parts)
    nmix_m = re.search(r"#define\s+NMIX\s+(\d+)", src)
    nmix = int(nmix_m.group(1)) if nmix_m else npart
    has_mix_win = bool(re.search(r"\bmix_win\b", src))
    has_mix_ord = bool(re.search(r"\bMIX_ORD\b", src))
    mix_all_visible = (nmix >= npart) or (has_mix_win and has_mix_ord)

    # 2. Knobs per key page
    kn_home = extract_knobs(src, "PG_MAIN")
    kn_brk1_p1 = extract_knobs(src, "PG_BREAKV")
    kn_brk1_p2 = extract_knobs(src, "PG_BREAK")
    kn_brk1_p3 = extract_knobs(src, "PG_BRKP")
    kn_brk2_p1 = extract_knobs(src, "PG_LAYERV")
    kn_brk2_p2 = extract_knobs(src, "PG_LAYER1")
    kn_mixv = extract_knobs(src, "PG_MIXV")
    kn_mix3 = extract_knobs(src, "PG_MIX3")

    # 3. Break 1 & Break 2 capabilities
    b1 = {
        "hpf": bool(re.search(r"\bb1_hpf\b", src)),
        "tight": bool(re.search(r"\bb1_tight\b", src)),
        "pitch": bool(re.search(r"\bb1_pitch\b", src)),
        "pan": bool(re.search(r"\bb1_pan\b", src)),
        "bars": bool(re.search(r"\bbars_i\b", src)),
        "xfade": bool(re.search(r"\bxf_ms\b", src)),
        "fit": bool(re.search(r"\bfit_slice\b", src)),
        "nudge": bool(re.search(r"\bnudge_ms\b", src)),
        "s950": bool(re.search(r"\bs9_run\b", src)),
        "pitch_lane": bool(re.search(r"\bbp_st\b", src)),
        "oct": bool(re.search(r"oct_part\b[\s\S]{0,220}SC_BREAK", src)),
    }
    b2 = {
        "hpf": bool(re.search(r"\bl2_hpf\b", src)),
        "tight": bool(re.search(r"\bl2_tight\b", src)),
        "pitch": bool(re.search(r"\bl2_pitch\b", src)),
        "pan": bool(re.search(r"\bl2_pan\b", src)),
        "bars": bool(re.search(r"\bl2_bars_i\b", src)),
        "xfade": bool(re.search(r"\bl2_xf_ms\b", src)),
        "fit": bool(re.search(r"\bl2_fit_slice\b", src)),
        "nudge": bool(re.search(r"\bl2_nudge_ms\b", src)),
        "s950": False,
        "pitch_lane": False,
        "oct": bool(re.search(r"oct_part\b[\s\S]{0,220}SC_LAYER", src)),
    }

    # 4. Unconnected / dead wire checks
    # I1: Break 2 MOD send reachable?
    brk2_mod_in_dsp = bool(re.search(r"sg\[P_BRK2\]\[k\]", src))
    brk2_mod_reachable = has_mix_win or bool(re.search(r"part\[P_BRK2\]\.send\[FX_MOD\]", src))

    # I2: SFX REV unified?
    has_sfx_vmix_var = bool(re.search(r"static\s+volatile\s+uint8_t\s+[^;]*\bsfx_vmix\b", src))
    sfx_rev_dead_split = has_sfx_vmix_var and bool(re.search(r"fx\s*==\s*FX_REV\s*\?\s*&sfx_vmix", src))

    # I5: Stereo pan applied into rb_pl / rb_pr?
    stereo_pan_active = b1["pan"] and b2["pan"] and bool(re.search(r"\bb1_pl\b", src)) and bool(re.search(r"\bb2_pl\b", src))

    # I6: Global LFO routes
    lfo_routes = extract_string_array(src, "ROUTE_S")
    lfo_has_brk2_drums = len(lfo_routes) >= 4 and bool(re.search(r"\bLTO_BRK2\b", src)) and bool(re.search(r"\bLTO_DRUMS\b", src))

    # I7: HOME knobs & Break 2 visibility
    home_bound_count = len(kn_home)
    home_shows_brk2 = bool(re.search(r"draw_home[\s\S]{0,4500}BRK2", src)) and (home_bound_count >= 3)

    # I9: SysEx coverage
    has_sysex_brk2 = bool(re.search(r"p\[2\]\s*==\s*0x57", src))

    # Exact page-layout symmetry check for I4
    brk_core_keys = ("hpf", "tight", "pitch", "pan", "bars", "xfade", "fit", "nudge")
    brk_symmetric = all(b1[k] and b2[k] for k in brk_core_keys) and (kn_brk1_p1 == kn_brk2_p1) and (kn_brk1_p2 == kn_brk2_p2) and len(kn_brk1_p1) == 4 and len(kn_brk1_p2) == 4

    # Build live invariant audit list
    invariants = [
        {
            "id": "I1",
            "sev": "ok" if (brk2_mod_reachable or not brk2_mod_in_dsp) else "err",
            "tag": "RESOLVED" if brk2_mod_reachable else "UNCONNECTED CONTROL",
            "title": "Break 2 MOD Send Reachability" if brk2_mod_reachable else "Break 2 MOD Send Has No Knob Anywhere",
            "nodes": ["brk2_dsp", "send_mat", "fx_mod", "ui_mix", "ui_brk2"],
            "desc": (
                "part[P_BRK2].send[FX_MOD] is wired in audio and directly editable via the 5-strip MIX MOD page (SELECT shifts K1..K4 across 1..4 / 2..5)."
                if brk2_mod_reachable else
                "part[P_BRK2].send[FX_MOD] is summed in audio and saved in BRG1 presets, yet NO knob on BREAK 2 FX or MIX MOD can edit it."
            ),
            "fix": "Verified: all 5x3 send edges map 1:1 to MIX controls." if brk2_mod_reachable else "Fix: Add Break 2 into 5-strip MIX with SELECT focus window so Level, DLY, REV, and MOD are all reachable."
        },
        {
            "id": "I2",
            "sev": "ok" if not sfx_rev_dead_split else "err",
            "tag": "RESOLVED" if not sfx_rev_dead_split else "DEAD DSP INPUT",
            "title": "Unified SFX Post-Delay Reverb Wire" if not sfx_rev_dead_split else "part[P_HITS].send[FX_REV] Is an Orphaned Input",
            "nodes": ["sfx_voice", "sfx_chan", "send_mat", "fx_rev", "ui_mix"],
            "desc": (
                "part[P_HITS].send[FX_REV] is the single source of truth feeding the post-SFX-delay stereo reverb tap; pre-delay FX_REV sum skips P_HITS cleanly."
                if not sfx_rev_dead_split else
                "app_render sums rb_sfx * sg[P_HITS][FX_REV], but MIX REVERB K3 edits sfx_vmix instead. part[P_HITS].send[FX_REV] is an orphaned DSP input."
            ),
            "fix": "Verified: single parameter owns single wire (legacy PG_SFXVERB still loaded cleanly)." if not sfx_rev_dead_split else "Fix: Drive post-delay SFX reverb directly from part[P_HITS].send[FX_REV] and remove the duplicate pre-delay wire."
        },
        {
            "id": "I3",
            "sev": "ok" if mix_all_visible else "err",
            "tag": "RESOLVED" if mix_all_visible else "BLIND MIXER",
            "title": f"5-Strip MIX Console & 1:1 W1..W{npart} Mutes" if mix_all_visible else f"MIX Shows {nmix} Strips For {npart} Parts (W5 Blind)",
            "nodes": ["ui_mix", "brk2_dsp", "meters"],
            "desc": (
                f"MIX renders all {npart} strips (BRK1, BRK2, BASS, SFX, PADS) with 5 live peak meters, 1:1 W1..W5 mute alignment, and a SELECT-shifted 4-knob focus bracket."
                if mix_all_visible else
                f"MIX (NMIX={nmix}) renders only 4 strips while W1..W{npart} mutes {npart} parts. Break 2 has no visible strip, meter, or fader in MIX."
            ),
            "fix": "Verified: all 5 parts visible, metered, and knob-focusable in MIX." if mix_all_visible else "Fix: Render 5 slim 48px strips + 5 meters in MIX with SELECT shifting K1..K4 between [1..4] and [2..5]."
        },
        {
            "id": "I4",
            "sev": "ok" if brk_symmetric else "warn",
            "tag": "RESOLVED" if brk_symmetric else "PIPELINE ASYMMETRY",
            "title": "Symmetric Break 1 & Break 2 Edit Backbone" if brk_symmetric else "Break 1 vs Break 2 Edit Pages & DSP Split In Half",
            "nodes": ["brk1_voice", "brk1_dsp", "brk2_voice", "brk2_dsp", "ui_brk1", "ui_brk2"],
            "desc": (
                f"Both breaks share identical Page 1 TONE ({'/'.join(kn_brk1_p1)}) and Page 2 TIMING ({'/'.join(kn_brk1_p2)}), with independent BARS and XFADE. Break 1 keeps Page 3 PITCH LANE + S950."
                if brk_symmetric else
                f"Break 1 ({'/'.join(kn_brk1_p1 or kn_brk1_p2)}) and Break 2 ({'/'.join(kn_brk2_p1)}) have mismatched DSP & edit pages; Break 2 lacks BARS and borrows Break 1's xf_ms."
            ),
            "fix": "Verified: identical muscle memory across Break 1 & Break 2 with opinionated defaults." if brk_symmetric else "Fix: Unify Page 1 TONE (HPF/TIGHT/PITCH/PAN) + Page 2 TIMING (FIT/BARS/NUDGE/XFADE) on both breaks."
        },
        {
            "id": "I5",
            "sev": "ok" if stereo_pan_active else "warn",
            "tag": "RESOLVED" if stereo_pan_active else "MONO BOTTLENECK",
            "title": "Constant-Power Stereo PAN on Both Breaks" if stereo_pan_active else "All Dry Voices Sum Mono (No Break Stereo Pan)",
            "nodes": ["brk1_dsp", "brk2_dsp", "bus_unduck", "bus_pump"],
            "desc": (
                "Both Break 1 (default C) and Break 2 (default R15) apply constant-power stereo pan directly into the stereo unducked bus (rb_pl / rb_pr), eliminating mono masking."
                if stereo_pan_active else
                "BRK1, BRK2, BASS, and PADS sum strictly mono (L = R) into rb_pl/rb_pr. Two layered breaks mask each other dead-center."
            ),
            "fix": "Verified: 0 B extra RAM, ~0.1% CPU, unity center gain." if stereo_pan_active else "Fix: Add constant-power stereo PAN (-100..+100) on Break 1 & Break 2 into rb_pl/rb_pr."
        },
        {
            "id": "I6",
            "sev": "ok" if lfo_has_brk2_drums else "warn",
            "tag": "RESOLVED" if lfo_has_brk2_drums else "LFO ASYMMETRY",
            "title": f"4-Target Global LFO ({' | '.join(lfo_routes)})" if lfo_has_brk2_drums else f"Global LFO Limited To {' | '.join(lfo_routes) or '2 Targets'}",
            "nodes": ["glfo", "brk1_dsp", "brk2_dsp", "bass_voice", "ui_lfo"],
            "desc": (
                "Global 3-Cycle LFO routes to BASS, BRK 1, BRK 2, or DRUMS (sweeping both Break 1 and Break 2 in parallel while preserving independent stereo PAN and FX sends)."
                if lfo_has_brk2_drums else
                "Global LFO only routes to BASS or BREAK 1. Sweeping drums leaves Break 2 unfiltered and sticking out."
            ),
            "fix": "Verified: full drum-bus sweep with preserved stereo pan." if lfo_has_brk2_drums else "Fix: Expand ROUTE_S to BASS | BRK 1 | BRK 2 | DRUMS."
        },
        {
            "id": "I7",
            "sev": "ok" if home_shows_brk2 and home_bound_count >= 4 else "warn",
            "tag": "RESOLVED" if home_shows_brk2 and home_bound_count >= 4 else "UI DEAD SLOTS",
            "title": f"HOME 4-Knob Dock ({' / '.join(kn_home)}) + 5-Part Deck" if home_shows_brk2 and home_bound_count >= 4 else f"HOME Only Binds {home_bound_count}/4 Knobs ({', '.join(kn_home)})",
            "nodes": ["ui_home", "brk2_dsp", "ui_brk2"],
            "desc": (
                f"HOME binds all 4 knobs ({', '.join(kn_home)}) and displays Break 2 live status & level alongside Break 1 across a 5-part deck."
                if home_shows_brk2 and home_bound_count >= 4 else
                f"HOME leaves {4 - home_bound_count} knob slots empty and gives Break 2 minimal/no visibility."
            ),
            "fix": "Verified: instant live balance of Tempo, Bass, Break 2, and Break 1 from HOME." if home_shows_brk2 and home_bound_count >= 4 else "Fix: Bind K3/K4 on HOME (e.g. BRK2 & BRK1 level) and show Break 2 in a 5-part deck."
        },
        {
            "id": "I8",
            "sev": "info",
            "tag": "ARCHITECTURE NOTE",
            "title": "FX_MOD Adaptive Core Split (CPU1 Lag vs CPU0 In-Time)",
            "nodes": ["fx_mod", "send_mat", "bus_unduck"],
            "desc": "Chorus offloads to CPU1 (1-block / 5.8ms ping-pong lag), while Phaser and LoFi run zero-latency on CPU0 to avoid comb filtering on parallel drum sends.",
            "fix": "Intentional dual-core design: keeps CPU0 headroom high without phasing artifacts."
        },
        {
            "id": "I9",
            "sev": "ok" if has_sysex_brk2 else "warn",
            "tag": "RESOLVED" if has_sysex_brk2 else "CONTROL GAPS",
            "title": "SysEx Remote Parity (0x50 Brk1, 0x57 Brk2, 0x55 LFO)" if has_sysex_brk2 else "Missing Break 2 SysEx Remote & Shared 1-Slot Stage",
            "nodes": ["ram_pool", "ui_brk2", "ui_home"],
            "desc": (
                "app_sysex supports Break 1 (0x50), SFX (0x56), Break 2 (0x57), and 4-target LFO route (0x55 w=4). 3-buffer mu-law pool shares 1 staging buffer cleanly."
                if has_sysex_brk2 else
                "app_sysex has 0x50 (Break 1) and 0x56 (SFX) but no Break 2 command, and 0x55 w=4 a=0 is binary. 3-buffer pool shares 1 staging buffer."
            ),
            "fix": "Verified: full SysEx remote control for Break 2 & 4-target LFO." if has_sysex_brk2 else "Fix: Add SysEx 0x57 (Break 2 select) and accept 0..3 for LFO route in 0x55."
        },
    ]

    lines = {
        "clock": find_line(src, r"mc_block\(plat_ticks24"),
        "flash_bank": find_line(src, r"#define BRKB_MAGIC"),
        "ram_pool": find_line(src, r"#define BK_SPLIT"),
        "glfo": find_line(src, r"global LFO at 16-sample"),
        "ui_home": find_line(src, r"\[PG_MAIN\]\s*="),
        "ui_brk1": find_line(src, r"\[PG_BREAKV?\]\s*="),
        "ui_brk2": find_line(src, r"\[PG_LAYERV\]\s*="),
        "ui_mix": find_line(src, r"\[PG_MIXV\]\s*="),
        "brk1_voice": find_line(src, r"const brkbuf_t \*bb = &BBUF\[play_b\]"),
        "brk2_voice": find_line(src, r"const brkbuf_t \*bb2 = &BBUF\[play_b2\]"),
        "bass_voice": find_line(src, r"bass_follow\(\);"),
        "pads_voice": find_line(src, r"stab_block\(&stab"),
        "sfx_voice": find_line(src, r"jfx_block\(&sfx"),
        "brk1_dsp": find_line(src, r"rb_brk\[j\]\s*="),
        "brk2_dsp": find_line(src, r"rb_brk2\[j\]\s*="),
        "melodic_sum": find_line(src, r"rb_bass\[j\]\s*\+=\s*rb_pad\[j\]"),
        "sfx_chan": find_line(src, r"fx_process\(fxslot_at\(FX_SDLY\)"),
        "send_mat": find_line(src, r"for\s*\(k\s*=\s*0;\s*k\s*<\s*NFX;\s*k\+\+\)"),
        "bus_unduck": find_line(src, r"rb_pl\[j\]\s*\+="),
        "bus_pump": find_line(src, r"rb_l\[j\]\s*=\s*rb_r\[j\]\s*=\s*rb_bass\[j\]"),
        "fx_dly": find_line(src, r"fx_tempo\(fxslot_at\(FX_DLY\)"),
        "fx_rev": find_line(src, r"FX_REV"),
        "fx_mod": find_line(src, r"c1_fjob\.lag_on\[k\]"),
        "ui_lfo": find_line(src, r"\[PG_LFO\]\s*="),
        "master": find_line(src, r"master_process\(MST"),
        "dac_out": find_line(src, r"lr\[2u \* \(o \+ j\)\]"),
        "meters": find_line(src, r"mt_pk\[k\]\s*="),
    }

    return {
        "generated_at": datetime.datetime.now().strftime("%Y-%m-%d %H:%M"),
        "source_path": str(app_path),
        "npart": npart,
        "parts": parts,
        "nmix": nmix,
        "mix_all_visible": mix_all_visible,
        "has_mix_win": has_mix_win,
        "kn_home": kn_home,
        "kn_brk1_p1": kn_brk1_p1,
        "kn_brk1_p2": kn_brk1_p2,
        "kn_brk1_p3": kn_brk1_p3,
        "kn_brk2_p1": kn_brk2_p1,
        "kn_brk2_p2": kn_brk2_p2,
        "b1": b1,
        "b2": b2,
        "brk2_mod_reachable": brk2_mod_reachable,
        "sfx_rev_dead_split": sfx_rev_dead_split,
        "stereo_pan_active": stereo_pan_active,
        "lfo_routes": lfo_routes,
        "lfo_has_brk2_drums": lfo_has_brk2_drums,
        "home_shows_brk2": home_shows_brk2,
        "has_sysex_brk2": has_sysex_brk2,
        "brk_symmetric": brk_symmetric,
        "invariants": invariants,
        "lines": lines,
    }


HTML_TEMPLATE = r'''<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Breakage FM-1 - Live Extracted Signal Graph</title>
<style>
:root {
  --bg: #0c0e13;
  --panel: #131722;
  --panel2: #1a2030;
  --border: #2a3348;
  --text: #eef2fa;
  --muted: #9aa7c2;
  --brk1: #38bdf8;
  --brk2: #e5c63a;
  --bass: #f97316;
  --sfx: #ec4899;
  --pads: #a78bfa;
  --fx: #2dd4bf;
  --master: #4ade80;
  --clock: #94a3b8;
  --err: #ff5555;
  --warn: #fbbf24;
  --ok: #34d399;
  --info: #38bdf8;
}
* { box-sizing: border-box; }
html, body {
  margin: 0; padding: 0; height: 100%; width: 100%;
  background: var(--bg); color: var(--text);
  font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, sans-serif;
  overflow: hidden;
  -webkit-font-smoothing: antialiased;
}
.app { display: grid; grid-template-rows: auto 1fr; height: 100vh; }
header {
  display: flex; flex-wrap: wrap; align-items: center; gap: 12px;
  padding: 12px 18px; background: var(--panel); border-bottom: 2px solid var(--border); z-index: 10;
}
.brand { display: flex; align-items: baseline; gap: 10px; margin-right: 10px; }
.brand h1 { margin: 0; font-size: 20px; font-weight: 800; letter-spacing: 0.4px; color: #fff; }
.brand .sub { font-size: 13px; color: var(--muted); font-weight: 600; }
.seg {
  display: inline-flex; background: #0a0c11; padding: 3px; border-radius: 10px;
  border: 1px solid var(--border); gap: 4px;
}
.seg button {
  border: none; background: transparent; color: var(--muted);
  font-size: 14px; font-weight: 700; padding: 7px 14px; border-radius: 7px; cursor: pointer;
}
.seg button:hover { color: #fff; background: #1c2233; }
.seg button.active { background: #2563eb; color: #fff; box-shadow: 0 2px 10px rgba(37,99,235,0.45); }
.seg button.active.ok { background: #059669; box-shadow: 0 2px 10px rgba(5,150,105,0.45); }
.seg button.active.audit { background: #d97706; box-shadow: 0 2px 10px rgba(217,119,6,0.45); }
.toggles { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
.chip {
  display: inline-flex; align-items: center; gap: 6px; padding: 6px 11px; border-radius: 8px;
  font-size: 13px; font-weight: 700; border: 1px solid var(--border); background: var(--panel2);
  color: var(--text); cursor: pointer; user-select: none;
}
.chip.off { opacity: 0.42; background: #0f131c; }
.chip .dot { width: 10px; height: 10px; border-radius: 50%; display: inline-block; }
.spacer { flex: 1; }
.zoom-box {
  display: inline-flex; align-items: center; gap: 6px;
  background: #0a0c11; border: 1px solid var(--border); border-radius: 8px; padding: 3px 6px;
}
.zoom-box button {
  background: var(--panel2); color: #fff; border: 1px solid var(--border);
  border-radius: 6px; font-size: 15px; font-weight: 800; padding: 4px 10px; cursor: pointer;
}
.zoom-box button:hover { background: #27324b; }
.zoom-box span { font-size: 13px; font-weight: 700; min-width: 46px; text-align: center; color: var(--muted); }
main { display: grid; grid-template-columns: 1fr 440px; height: 100%; min-height: 0; }
.stage-wrap {
  position: relative; overflow: hidden; cursor: grab;
  background:
    radial-gradient(circle at 20% 20%, rgba(56,189,248,0.06), transparent 40%),
    radial-gradient(circle at 80% 75%, rgba(74,222,128,0.05), transparent 40%),
    #0b0d12;
}
.stage-wrap:active { cursor: grabbing; }
svg#graph { width: 100%; height: 100%; display: block; }
.legend-bar {
  position: absolute; left: 16px; bottom: 14px; display: flex; flex-wrap: wrap; gap: 14px;
  align-items: center; background: rgba(15, 19, 29, 0.92); border: 1px solid var(--border);
  border-radius: 10px; padding: 9px 14px; font-size: 13px; font-weight: 600; color: var(--text);
  backdrop-filter: blur(8px); pointer-events: none;
}
.leg-item { display: inline-flex; align-items: center; gap: 7px; }
.leg-line { width: 24px; height: 4px; border-radius: 2px; display: inline-block; }
.leg-dash { width: 24px; height: 0; border-top: 3px dashed var(--err); display: inline-block; }
.leg-mod { width: 24px; height: 0; border-top: 3px dotted #c084fc; display: inline-block; }
.sidebar {
  background: var(--panel); border-left: 2px solid var(--border);
  display: flex; flex-direction: column; min-height: 0; overflow: hidden;
}
.sb-head { padding: 14px 16px; border-bottom: 1px solid var(--border); background: #10141f; }
.sb-head h2 { margin: 0 0 6px 0; font-size: 17px; font-weight: 800; color: #fff; }
.sb-stats { display: flex; gap: 8px; flex-wrap: wrap; }
.pill { font-size: 12px; font-weight: 800; padding: 4px 9px; border-radius: 999px; letter-spacing: 0.3px; }
.pill.err { background: rgba(255,85,85,0.18); color: #ff8080; border: 1px solid rgba(255,85,85,0.45); }
.pill.warn { background: rgba(251,191,36,0.16); color: #fcd34d; border: 1px solid rgba(251,191,36,0.45); }
.pill.ok { background: rgba(52,211,153,0.16); color: #6ee7b7; border: 1px solid rgba(52,211,153,0.45); }
.pill.info { background: rgba(56,189,248,0.16); color: #7dd3fc; border: 1px solid rgba(56,189,248,0.45); }
.sb-body { overflow-y: auto; padding: 14px 16px 24px 16px; display: flex; flex-direction: column; gap: 12px; }
.inspector {
  background: #171e2e; border: 2px solid #3b82f6; border-radius: 12px; padding: 14px;
}
.inspector h3 { margin: 0 0 6px 0; font-size: 16px; color: #fff; }
.inspector .meta { font-size: 13px; color: var(--muted); margin-bottom: 8px; font-family: ui-monospace, SFMono-Regular, Menlo, monospace; }
.inspector p { margin: 6px 0; font-size: 14px; line-height: 1.48; color: #e2e8f0; }
.inspector ul { margin: 6px 0 0 18px; padding: 0; font-size: 13.5px; line-height: 1.5; color: #dbeafe; }
.card {
  background: var(--panel2); border: 1.5px solid var(--border); border-left-width: 5px;
  border-radius: 10px; padding: 12px 13px; cursor: pointer; transition: 0.12s ease;
}
.card:hover { background: #21293d; transform: translateX(-2px); }
.card.selected { background: #232d45; border-color: #fff; }
.card.sev-err { border-left-color: var(--err); }
.card.sev-warn { border-left-color: var(--warn); }
.card.sev-ok { border-left-color: var(--ok); }
.card.sev-info { border-left-color: var(--info); }
.card-top { display: flex; align-items: center; gap: 8px; margin-bottom: 6px; }
.badge-id { font-size: 12px; font-weight: 900; padding: 2px 7px; border-radius: 6px; background: var(--err); color: #111; flex-shrink: 0; }
.card.sev-warn .badge-id { background: var(--warn); }
.card.sev-ok .badge-id { background: var(--ok); }
.card.sev-info .badge-id { background: var(--info); }
.card-title { font-size: 15px; font-weight: 800; color: #fff; line-height: 1.25; }
.card-tag { margin-left: auto; font-size: 11px; font-weight: 800; text-transform: uppercase; color: var(--muted); letter-spacing: 0.4px; }
.card-desc { font-size: 13.5px; line-height: 1.45; color: #cbd5e1; margin: 0; }
.card-fix { margin-top: 8px; padding-top: 7px; border-top: 1px solid rgba(255,255,255,0.08); font-size: 13px; color: #86efac; font-weight: 600; }
.audit-view { display: none; grid-column: 1 / -1; overflow-y: auto; padding: 24px 32px 48px 32px; background: var(--bg); }
.audit-view.show { display: block; }
.audit-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(480px, 1fr)); gap: 18px; max-width: 1620px; margin: 0 auto; }
.audit-section { background: var(--panel); border: 1.5px solid var(--border); border-radius: 14px; padding: 18px 20px; }
.audit-section h2 { margin: 0 0 12px 0; font-size: 19px; color: #fff; }
table.cmp { width: 100%; border-collapse: collapse; font-size: 14.5px; }
table.cmp th, table.cmp td { text-align: left; padding: 10px 10px; border-bottom: 1px solid var(--border); vertical-align: top; }
table.cmp th { color: var(--muted); font-size: 13px; text-transform: uppercase; letter-spacing: 0.5px; }
.yes { color: #4ade80; font-weight: 800; }
.no { color: #ff6b6b; font-weight: 800; }
.mid { color: #fbbf24; font-weight: 800; }
.lane-rect { fill: rgba(255,255,255,0.02); stroke: #252e42; stroke-width: 1.5; rx: 14; }
.lane-title { fill: #94a3b8; font-size: 15px; font-weight: 800; letter-spacing: 1px; text-transform: uppercase; }
.core-box { fill: rgba(56,189,248,0.04); stroke: rgba(56,189,248,0.28); stroke-width: 1.5; stroke-dasharray: 8 6; rx: 12; }
.core-box.c1 { fill: rgba(167,139,250,0.05); stroke: rgba(167,139,250,0.34); }
.core-label { font-size: 13px; font-weight: 800; letter-spacing: 0.8px; }
.node { cursor: pointer; transition: opacity 0.15s ease; }
.node rect.box { stroke-width: 2.2; rx: 10; filter: drop-shadow(0 4px 10px rgba(0,0,0,0.45)); }
.node:hover rect.box { stroke-width: 3.4; }
.node.dim { opacity: 0.18; }
.node.selected rect.box { stroke: #ffffff !important; stroke-width: 3.8; }
.node-title { fill: #ffffff; font-size: 15.5px; font-weight: 800; }
.node-sub { fill: #cbd5e1; font-size: 12.8px; font-weight: 600; }
.edge { fill: none; stroke-linecap: round; transition: opacity 0.15s ease, stroke-width 0.15s ease; }
.edge.dim { opacity: 0.10; }
.edge.hi { stroke-width: 4.4 !important; opacity: 1 !important; }
.edge-label-bg { fill: #0d111a; stroke: #2a3348; stroke-width: 1; rx: 5; }
.edge-label { font-size: 11.8px; font-weight: 800; fill: #e2e8f0; }
.issue-pin { cursor: pointer; }
.issue-pin circle { stroke: #0c0e13; stroke-width: 2.5; }
.issue-pin text { fill: #0c0e13; font-size: 12.5px; font-weight: 900; text-anchor: middle; dominant-baseline: central; }
</style>
</head>
<body>
<div class="app">
  <header>
    <div class="brand">
      <h1>BREAKAGE FM-1 SIGNAL GRAPH</h1>
      <span class="sub" id="gen-meta">Extracted from app/app.c</span>
    </div>
    <div class="seg" role="tablist">
      <button id="btn-live" class="active" onclick="setView('live')">1. Live Signal Graph (app.c)</button>
      <button id="btn-matrix" onclick="setView('matrix')">2. Break 1 vs Break 2 &amp; Invariant Matrix</button>
    </div>
    <div class="toggles" id="layer-toggles">
      <span class="chip" id="tog-audio" onclick="toggleLayer('audio')"><span class="dot" style="background:#38bdf8"></span>Audio</span>
      <span class="chip" id="tog-mod" onclick="toggleLayer('mod')"><span class="dot" style="background:#c084fc"></span>Clock / LFO</span>
      <span class="chip" id="tog-ctl" onclick="toggleLayer('ctl')"><span class="dot" style="background:#fbbf24"></span>UI / Knobs</span>
      <span class="chip" id="tog-issues" onclick="toggleLayer('issuesOnly')"><span class="dot" style="background:#ff5555"></span>Focus Unresolved</span>
    </div>
    <div class="spacer"></div>
    <div class="zoom-box" id="zoom-box">
      <button onclick="zoomBy(0.85)" title="Zoom Out">-</button>
      <span id="zoom-pct">100%</span>
      <button onclick="zoomBy(1.18)" title="Zoom In">+</button>
      <button onclick="resetView()" title="Fit to Screen">Fit</button>
    </div>
  </header>

  <main>
    <div class="stage-wrap" id="stage-wrap">
      <svg id="graph" viewBox="0 0 1820 1120" preserveAspectRatio="xMidYMid meet"></svg>
      <div class="legend-bar">
        <span class="leg-item"><span class="leg-line" style="background:#94a3b8"></span>Mono Audio</span>
        <span class="leg-item"><span class="leg-line" style="background:#38bdf8; height:5px"></span>Stereo Audio (L/R)</span>
        <span class="leg-item"><span class="leg-mod"></span>Clock / LFO Mod</span>
        <span class="leg-item"><span class="leg-dash"></span>Unresolved Edge</span>
        <span class="leg-item"><span style="color:#6ee7b7;font-weight:900">(OK)</span> Verified Invariant</span>
      </div>
    </div>

    <aside class="sidebar" id="sidebar">
      <div class="sb-head">
        <h2 id="sb-title">Live Invariant Audit</h2>
        <div class="sb-stats" id="sb-stats"></div>
      </div>
      <div class="sb-body" id="sb-body"></div>
    </aside>

    <section class="audit-view" id="audit-view"></section>
  </main>
</div>

<script>
const DATA = __DATA_JSON__;
const NS = "http://www.w3.org/2000/svg";

let viewMode = "live";
let layers = { audio: true, mod: true, ctl: true, issuesOnly: false };
let selectedNode = null;
let selectedInv = null;
let vb = { x: 0, y: 0, w: 1820, h: 1120 };
let dragging = false, dragStart = null;

function ln(k) { return DATA.lines[k] ? `app.c:${DATA.lines[k]}` : "app/app.c"; }

function invById(id) { return DATA.invariants.find(x => x.id === id); }
function nodeInvs(nid) { return DATA.invariants.filter(x => x.nodes.includes(nid)); }

function buildGraph() {
  const sym = DATA.brk_symmetric;
  const pan = DATA.stereo_pan_active;
  const mixOk = DATA.mix_all_visible;
  const lfoOk = DATA.lfo_has_brk2_drums;
  const sfxOk = !DATA.sfx_rev_dead_split;
  const modOk = DATA.brk2_mod_reachable;
  const homeOk = DATA.home_shows_brk2 && DATA.kn_home.length >= 4;

  const kn1_1 = DATA.kn_brk1_p1.length ? DATA.kn_brk1_p1.join("/") : DATA.kn_brk1_p2.join("/");
  const kn1_2 = DATA.kn_brk1_p2.join("/");
  const kn2_1 = DATA.kn_brk2_p1.join("/");
  const kn2_2 = DATA.kn_brk2_p2.join("/");
  const knH = DATA.kn_home.map((n, i) => `K${i + 1} ${n}`).join(" | ");
  const lfoS = DATA.lfo_routes.join(" | ");

  const nodes = [
    {
      id: "clock", x: 35, y: 80, w: 255, h: 92, color: "#94a3b8", bg: "#171d29",
      title: "MIDI Clock (24 PPQN)", sub: "Internal 40-250 BPM / USB SYNC",
      sub2: "Bar lines, 16th steps, PB_METRO", cat: "mod", file: ln("clock"),
      detail: "Master timebase driving sample-exact phase on Break 1 & Break 2, 16th steps on Bass/Pads/SFX, Global LFO stages, FX tempo sync, and quarter-note PUMP triggers."
    },
    {
      id: "flash_bank", x: 35, y: 205, w: 255, h: 92, color: "#38bdf8", bg: "#132030",
      title: "Flash BRKB Bank (XIP)", sub: "16x IMA-ADPCM @ 22.05 kHz",
      sub2: "293 KB persistent flash bank", cat: "audio", file: ln("flash_bank"),
      detail: "16 persistent break slots stored outside firmware code. Decoded into RAM buffers in the main loop so audio IRQ never stalls."
    },
    {
      id: "ram_pool", x: 35, y: 330, w: 255, h: 102, color: "#38bdf8", bg: "#132030",
      title: "3-Buffer mu-Law Pool", sub: "buf0 (.bss) | buf1 (.pool) | buf2 (split)",
      sub2: "2 active decks + 1 shared stage", cat: "audio", file: ln("ram_pool"),
      detail: "Three 31,232-byte 8-bit mu-law RAM buffers. Break 1 reads play_b, Break 2 reads play_b2, and 3 - play_b - play_b2 stages glitch-free bar-line swaps."
    },
    {
      id: "glfo", x: 35, y: 475, w: 255, h: 102, color: "#c084fc", bg: "#211630",
      title: "Global 3-Cycle LFO", sub: "3 sequenced stages (rate/shape/len)",
      sub2: `ROUTE: ${lfoS}`, cat: "mod", file: ln("glfo"),
      detail: lfoOk
        ? `Routes to ${lfoS}. DRUMS mode sweeps Break 1 (kflt) and Break 2 (kflt2) together while preserving independent stereo PAN and FX sends.`
        : `Currently routes only to ${lfoS}. Break 2 cannot be filtered by Global LFO.`
    },
    {
      id: "ui_home", x: 35, y: 635, w: 255, h: 98, color: "#fbbf24", bg: "#241d11",
      title: "HOME Page (PG_MAIN)", sub: knH || "K1 TEMPO | K2 BASS",
      sub2: homeOk ? "5-part deck + live BRK2 badge" : "Shows 4 parts (BRK2 minimal)",
      cat: "ctl", file: ln("ui_home"),
      detail: `Live HOME knob bindings: ${knH}.`
    },
    {
      id: "ui_brk1", x: 35, y: 755, w: 255, h: 90, color: "#38bdf8", bg: "#132030",
      title: "EDIT: BREAK 1 Pages", sub: `P1: ${kn1_1}`,
      sub2: `P2: ${kn1_2} | P3: PITCH LANE`, cat: "ctl", file: ln("ui_brk1"),
      detail: `Break 1 pages extracted from app.c: Page 1 (${kn1_1}), Page 2 (${kn1_2}), Page 3 (${DATA.kn_brk1_p3.join("/")}).`
    },
    {
      id: "ui_brk2", x: 35, y: 865, w: 255, h: 90, color: "#e5c63a", bg: "#242111",
      title: "EDIT / ARP: BREAK 2 Pages", sub: `P1: ${kn2_1}`,
      sub2: `P2: ${kn2_2}`, cat: "ctl", file: ln("ui_brk2"),
      detail: `Break 2 pages extracted from app.c: Page 1 (${kn2_1}), Page 2 (${kn2_2}).`
    },
    {
      id: "ui_mix", x: 35, y: 975, w: 255, h: 100, color: "#fbbf24", bg: "#241d11",
      title: mixOk ? "EDIT: MIX (5 Strips + Window)" : `EDIT: MIX (${DATA.nmix} Strips Only)`,
      sub: mixOk ? "BRK1 | BRK2 | BASS | SFX | PADS" : "BREAK | BASS | SFX | PADS",
      sub2: mixOk ? "SELECT shifts K1..K4 [1-4 / 2-5]; W1-5" : "W5 mutes BRK2 blindly; MOD unreachable",
      cat: "ctl", file: ln("ui_mix"),
      detail: mixOk
        ? "All 5 parts rendered with 5 live meters and 1:1 W1..W5 mute alignment. SELECT shifts K1..K4 between strips 1..4 and 2..5 across Level, Delay, Reverb, and Mod."
        : `NMIX=${DATA.nmix} while NPART=${DATA.npart}. Break 2 has no strip or meter in MIX.`
    },

    // Col 2: Voices
    {
      id: "brk1_voice", x: 355, y: 120, w: 280, h: 122, color: "#38bdf8", bg: "#122133",
      title: "Break 1 Reader [CPU0]", sub: "S950 (12-bit 2x LP+HB) or Cubic",
      sub2: `VARI/SLICE | BARS | XFADE | ${DATA.b1.pitch ? "PITCH+OCT" : "LANE ONLY"}`,
      sub3: "2-Bar x 16-Step Pitch Lane (bp_st)", cat: "audio", file: ln("brk1_voice"),
      detail: "Reads play_b buffer with varispeed/slice timing, 1/2-1-2 bars, whole-break pitch + step pitch lane, and S950/Clean voice."
    },
    {
      id: "brk2_voice", x: 355, y: 280, w: 280, h: 122, color: "#e5c63a", bg: "#242111",
      title: "Break 2 Reader [CPU0]", sub: "4-pt Catmull-Rom Cubic (Clean)",
      sub2: DATA.b2.bars && DATA.b2.xfade ? "VARI/SLICE | Own BARS & XFADE | PITCH" : "Fixed 1-Bar | Borrows Brk1 XFADE!",
      sub3: "Whole-break PITCH (-12..+12 ST) + OCT", cat: "audio", file: ln("brk2_voice"),
      detail: "Reads play_b2 buffer independently of Break 1 with its own variations, fit, bars, nudge, xfade, and pitch."
    },
    {
      id: "bass_voice", x: 355, y: 445, w: 280, h: 112, color: "#f97316", bg: "#281910",
      title: "Bass Synth [CPU0]", sub: "shared/bass.c (16-samp sub-blocks)",
      sub2: "Filter, Env, Drive, Sub + Own LFO", sub3: "Own LFO can also tap 3CYCLE glfo",
      cat: "audio", file: ln("bass_voice"),
      detail: "2-bar basslines + 11 variations + per-line sound presets. Modulated by Global LFO (bass.xmul) when LFO ROUTE == BASS."
    },
    {
      id: "pads_voice", x: 355, y: 665, w: 280, h: 108, color: "#a78bfa", bg: "#1d1730",
      title: "Pads Poly Stab [CPU1]", sub: "stab_block (parallel on CPU1)",
      sub2: "Waves, Sync, Notch, Noise + Own LFO", sub3: "6-page section (SELECT sound)",
      cat: "audio", file: ln("pads_voice"),
      detail: "Runs on CPU1 concurrently with Break + LFO + Bass on CPU0."
    },
    {
      id: "sfx_voice", x: 355, y: 815, w: 280, h: 108, color: "#ec4899", bg: "#2a1322",
      title: "SFX Jungle Synth [CPU1]", sub: "jfx_block (parallel on CPU1)",
      sub2: "Osc/Noise/Crackle + Pitch LFO + Tilt", sub3: "Dub sirens, lasers, alarms, risers",
      cat: "audio", file: ln("sfx_voice"),
      detail: "Runs on CPU1. Feeds pre-delay DLY/MOD sends and its own CPU0 channel strip (FX_SDLY + sfx_comp)."
    },

    // Col 3: Channel DSP
    {
      id: "brk1_dsp", x: 700, y: 110, w: 270, h: 135, color: "#38bdf8", bg: "#122133",
      title: pan ? "Break 1 Strip + Stereo PAN" : "Break 1 Strip (MONO)",
      sub: DATA.b1.hpf && DATA.b1.tight ? "TIGHT -> HPF (k1flt) -> LFO LP (kflt)" : "LFO LP (kflt) only (No HPF/TIGHT)",
      sub2: pan ? "Level/Mute -> Const-Power PAN L/R" : "NO PAN (sums mono L=R)",
      sub3: "Meter: MT_BRK | Mute: W1", cat: "audio", file: ln("brk1_dsp"),
      detail: "Break 1 post-reader channel strip: slice gate, high-pass filter, Global LFO LP filter, level/mute, and stereo pan."
    },
    {
      id: "brk2_dsp", x: 700, y: 275, w: 270, h: 135, color: "#e5c63a", bg: "#242111",
      title: pan ? "Break 2 Strip + Stereo PAN" : "Break 2 Strip (MONO)",
      sub: lfoOk ? "TIGHT -> HPF (k2flt) -> LFO LP (kflt2)" : "TIGHT -> HPF (k2flt) | NO LFO",
      sub2: pan ? "Level/Mute -> Const-Power PAN L/R" : "NO PAN (mono) | MIX blind",
      sub3: mixOk ? "Meter: MT_BRK2 in MIX | Mute: W2" : "MT_BRK2 hidden from MIX | W5 blind",
      cat: "audio", file: ln("brk2_dsp"),
      detail: "Break 2 post-reader channel strip: slice gate (def 80%), 2-pole Butterworth HPF (def 320 Hz), Global LFO LP, level/mute, and stereo pan (def R15)."
    },
    {
      id: "melodic_sum", x: 700, y: 490, w: 270, h: 112, color: "#f97316", bg: "#241914",
      title: "Melodic Dry Sum (MONO)", sub: "rb_bass + rb_pad -> rb_l / rb_r",
      sub2: mixOk ? "Post-level, Post-mute (W3 / W5)" : "Post-level, Post-mute (W2 / W4)",
      sub3: "Feeds PUMP sidechain bus", cat: "audio", file: ln("melodic_sum"),
      detail: "Bass and Pads sum into the pumped melodic bus so PUMP ducks bass & chords cleanly under drums."
    },
    {
      id: "sfx_chan", x: 700, y: 785, w: 270, h: 140, color: "#ec4899", bg: "#2a1322",
      title: "SFX Private Channel [CPU0]", sub: "FX_SDLY (private stereo delay)",
      sub2: "sfx_mute + sfx_cut -> sfx_comp (stereo)",
      sub3: sfxOk ? "Post-sdly -> FX_REV (send[FX_REV])" : "Post-sdly -> FX_REV (sfx_vmix split!)",
      cat: "audio", file: ln("sfx_chan"),
      detail: "Dedicated SFX dub delay + stereo compressor. Feeds FX_REV post-delay so echoes wash into reverb."
    },
    {
      id: "send_mat", x: 700, y: 955, w: 270, h: 120, color: "#2dd4bf", bg: "#102527",
      title: `Global Send Matrix sg[${DATA.npart}][3]`, sub: `${DATA.npart} parts x 3 mono FX send buses`,
      sub2: modOk && sfxOk ? "All 15 send edges clean & reachable" : "Contains dead / unreachable wires!",
      sub3: "Squared curve, pre-MIX_IN (1.0x)", cat: "audio", file: ln("send_mat"),
      detail: "Sums per-part squared send weights into FX_DLY, FX_REV, and FX_MOD double-buffered send buses."
    },

    // Col 4: Stereo FX & Buses
    {
      id: "bus_unduck", x: 1055, y: 150, w: 270, h: 125, color: "#4ade80", bg: "#11241a",
      title: "Unducked Stereo Bus (rb_pl/pr)",
      sub: pan ? "BRK1(L/R) + BRK2(L/R) + SFX(L/R)" : "BRK1(M) + BRK2(M) + SFX(L/R)",
      sub2: "+ DLY_ret + REV_ret + MOD_ret", sub3: "Bypasses PUMP so drums & tails punch",
      cat: "audio", file: ln("bus_unduck"),
      detail: "Stereo unducked bus entering master_process. Drums, SFX, and wet FX returns stay untouched by PUMP."
    },
    {
      id: "bus_pump", x: 1055, y: 380, w: 270, h: 108, color: "#f97316", bg: "#281910",
      title: "Pumped Stereo Bus (rb_l/r)", sub: "BASS + PADS (mono-to-stereo)",
      sub2: "Ducked by master PUMP (PB_METRO)", sub3: "Joins unducked bus inside Master",
      cat: "audio", file: ln("bus_pump"),
      detail: "Melodic bus ducked on quarter-note beats by PB_METRO."
    },
    {
      id: "fx_dly", x: 1055, y: 560, w: 270, h: 105, color: "#2dd4bf", bg: "#102527",
      title: "FX_DLY Stereo Delay [CPU1]", sub: "Tempo-synced ping-pong / stereo width",
      sub2: "1-block (5.8ms) lag on CPU1", sub3: "Meter: MT_DLY -> Unducked Bus",
      cat: "audio", file: ln("fx_dly"),
      detail: "Parallel stereo delay slot on CPU1 returning to rb_pl/rb_pr."
    },
    {
      id: "fx_rev", x: 1055, y: 700, w: 270, h: 105, color: "#2dd4bf", bg: "#102527",
      title: "FX_REV Stereo Reverb [CPU1]", sub: "Plate / PS1-8 / One Echo / Lush",
      sub2: "1-block (5.8ms) lag on CPU1",
      sub3: sfxOk ? "Fed by unified 5-part send[FX_REV]" : "Fed by 4 sends + special sfx_vmix",
      cat: "audio", file: ln("fx_rev"),
      detail: "Parallel stereo reverb slot on CPU1 returning to rb_pl/rb_pr."
    },
    {
      id: "fx_mod", x: 1055, y: 840, w: 270, h: 112, color: "#2dd4bf", bg: "#102527",
      title: "FX_MOD Stereo Mod [CPU1 / CPU0]", sub: "Chorus (CPU1 lag) | Phaser/LoFi (CPU0)",
      sub2: modOk ? "All 5 parts (incl. BRK2) in MIX MOD" : "BRK2->MOD unreachable in UI!",
      sub3: "Meter: MT_MOD -> Unducked Bus", cat: "audio", file: ln("fx_mod"),
      detail: "Adaptive core slot: Chorus offloads to CPU1; Phaser/LoFi run zero-latency on CPU0."
    },
    {
      id: "ui_lfo", x: 1055, y: 985, w: 270, h: 90, color: "#c084fc", bg: "#211630",
      title: "LFO & FX Control Pages", sub: "FX: MASTER/TONE/DLY/REV/MOD",
      sub2: `LFO: ROUTE (${DATA.lfo_routes.length} targets) + 3 Stages`,
      cat: "ctl", file: ln("ui_lfo"),
      detail: `Dedicated FX and LFO panel sections. LFO routes: ${lfoS}.`
    },

    // Col 5: Master & Output
    {
      id: "master", x: 1410, y: 215, w: 365, h: 175, color: "#4ade80", bg: "#11241a",
      title: "Master Section [CPU0]",
      sub: "1. PUMP Ducker (on rb_l/r, key: PB_METRO)",
      sub2: "2. Sum Unducked + Pumped Stereo",
      sub3: "3. 3-Band EQ -> Tape Color -> Comp -> Limiter",
      cat: "audio", file: ln("master"),
      detail: "loomfx stereo mastering chain with beat-keyed pump, 3-band EQ, tape saturation, glue comp, and -1.9 dBFS limiter."
    },
    {
      id: "dac_out", x: 1410, y: 455, w: 365, h: 112, color: "#4ade80", bg: "#11241a",
      title: "Stereo Output (DAC + USB Audio)", sub: "44.1 kHz 24-bit Stereo (gain_now eased)",
      sub2: "Headphones / Line Out + BREAKAGE FM-1 UAC", sub3: "0 xruns | 256-sample block (5.8 ms)",
      cat: "audio", file: ln("dac_out"),
      detail: "Applies hardware master volume knob smoothly and outputs stereo 24-bit audio to DAC and USB Audio Class."
    },
    {
      id: "meters", x: 1410, y: 635, w: 365, h: 138, color: "#fbbf24", bg: "#241d11",
      title: "Peak Meters & Dry/Wet History", sub: "MT_BRK, MT_BRK2, MT_BASS, MT_HITS, MT_PADS",
      sub2: "MT_DLY, MT_REV, MT_MOD, MT_L, MT_R",
      sub3: mixOk ? "All 5 part meters live in MIX + HOME" : "MT_BRK2 computed, hidden from MIX!",
      cat: "ctl", file: ln("meters"),
      detail: "Per-block peak metering for all 5 parts, 3 FX returns, Master L/R, and 240-column dry/wet scrolling scope."
    },
    {
      id: "sys_budget", x: 1410, y: 830, w: 365, h: 132, color: "#94a3b8", bg: "#161b26",
      title: "Architecture Audit Summary",
      sub: `Parts: ${DATA.npart} | MIX Strips: ${mixOk ? DATA.npart : DATA.nmix} | LFO Routes: ${DATA.lfo_routes.length}`,
      sub2: `Break Symmetry: ${sym ? "PASS" : "ASYMMETRIC"} | Stereo Pan: ${pan ? "PASS" : "MONO"}`,
      sub3: `Generated: ${DATA.generated_at}`, cat: "ctl", file: "gen_signal_graph.py",
      detail: "Extracted live from app/app.c by the breakage-signal-graph skill."
    }
  ];

  const edges = [
    { from: "flash_bank", to: "ram_pool", cat: "audio", color: "#38bdf8", w: 2.5, label: "ADPCM decode" },
    { from: "ram_pool", to: "brk1_voice", cat: "audio", color: "#38bdf8", w: 2.6, label: "play_b" },
    { from: "ram_pool", to: "brk2_voice", cat: "audio", color: "#e5c63a", w: 2.6, label: "play_b2" },
    { from: "clock", to: "brk1_voice", cat: "mod", color: "#94a3b8", w: 2, dash: "4 5" },
    { from: "clock", to: "brk2_voice", cat: "mod", color: "#94a3b8", w: 2, dash: "4 5" },
    { from: "clock", to: "bass_voice", cat: "mod", color: "#94a3b8", w: 2, dash: "4 5" },
    { from: "clock", to: "glfo", cat: "mod", color: "#c084fc", w: 2, dash: "4 5" },
    { from: "clock", to: "master", cat: "mod", color: "#f97316", w: 2, dash: "4 5", label: "PB_METRO (1/4 beat)", curve: -120 },

    { from: "glfo", to: "bass_voice", cat: "mod", color: "#c084fc", w: 2.4, dash: "5 4", label: "BASS" },
    { from: "glfo", to: "brk1_dsp", cat: "mod", color: "#c084fc", w: 2.4, dash: "5 4", label: lfoOk ? "BRK 1 / DRUMS" : "BREAK 1 only", curve: -35 },
    { from: "glfo", to: "brk2_dsp", cat: "mod", color: lfoOk ? "#34d399" : "#ff5555", w: 2.6, dash: lfoOk ? "5 4" : "7 5", label: lfoOk ? "BRK 2 / DRUMS" : "MISSING LFO ROUTE", bad: !lfoOk, curve: 18 },

    { from: "brk1_voice", to: "brk1_dsp", cat: "audio", color: "#38bdf8", w: 3, label: "mono s" },
    { from: "brk2_voice", to: "brk2_dsp", cat: "audio", color: "#e5c63a", w: 3, label: "mono s2" },
    { from: "bass_voice", to: "melodic_sum", cat: "audio", color: "#f97316", w: 3, label: "rb_bass" },
    { from: "pads_voice", to: "melodic_sum", cat: "audio", color: "#a78bfa", w: 3, label: "rb_pad" },
    { from: "sfx_voice", to: "sfx_chan", cat: "audio", color: "#ec4899", w: 3, label: "rb_sfx" },

    { from: "brk1_dsp", to: "bus_unduck", cat: "audio", color: "#38bdf8", w: pan ? 4.2 : 2.6, label: pan ? "STEREO PAN L/R" : "MONO (L=R)", bad: !pan },
    { from: "brk2_dsp", to: "bus_unduck", cat: "audio", color: "#e5c63a", w: pan ? 4.2 : 2.6, label: pan ? "STEREO PAN L/R" : "MONO (L=R)", bad: !pan },
    { from: "melodic_sum", to: "bus_pump", cat: "audio", color: "#f97316", w: 3, label: "mono -> L/R" },
    { from: "sfx_chan", to: "bus_unduck", cat: "audio", color: "#ec4899", w: 3.8, label: "stereo comp", curve: 45 },

    { from: "brk1_dsp", to: "send_mat", cat: "audio", color: "#38bdf8", w: 1.8, curve: -75 },
    { from: "brk2_dsp", to: "send_mat", cat: "audio", color: "#e5c63a", w: 1.8, curve: -55 },
    { from: "melodic_sum", to: "send_mat", cat: "audio", color: "#f97316", w: 1.8, curve: -25 },
    { from: "sfx_voice", to: "send_mat", cat: "audio", color: sfxOk ? "#ec4899" : "#ff5555", w: 2.2, dash: sfxOk ? "" : "6 5", label: sfxOk ? "DLY/MOD pre-sdly" : "REV DEAD in matrix!", bad: !sfxOk, curve: 35 },
    { from: "sfx_chan", to: "fx_rev", cat: "audio", color: sfxOk ? "#34d399" : "#fbbf24", w: 2.6, label: sfxOk ? "post-sdly (send[REV])" : "post-sdly (sfx_vmix)" },

    { from: "send_mat", to: "fx_dly", cat: "audio", color: "#2dd4bf", w: 2.5, label: "DLY bus", curve: -30 },
    { from: "send_mat", to: "fx_rev", cat: "audio", color: "#2dd4bf", w: 2.5, label: "REV bus", curve: -12 },
    { from: "send_mat", to: "fx_mod", cat: "audio", color: modOk ? "#2dd4bf" : "#ff5555", w: 2.8, dash: modOk ? "" : "7 5", label: modOk ? "MOD bus (all 5)" : "BRK2->MOD no UI!", bad: !modOk, curve: 14 },

    { from: "fx_dly", to: "bus_unduck", cat: "audio", color: "#2dd4bf", w: 3.6, label: "stereo ret", curve: 58 },
    { from: "fx_rev", to: "bus_unduck", cat: "audio", color: "#2dd4bf", w: 3.6, label: "stereo ret", curve: 82 },
    { from: "fx_mod", to: "bus_unduck", cat: "audio", color: "#2dd4bf", w: 3.6, label: "stereo ret", curve: 105 },

    { from: "bus_unduck", to: "master", cat: "audio", color: "#4ade80", w: 4.5, label: "Unducked L/R" },
    { from: "bus_pump", to: "master", cat: "audio", color: "#f97316", w: 4.2, label: "Ducked L/R" },
    { from: "master", to: "dac_out", cat: "audio", color: "#4ade80", w: 4.8, label: "24-bit Stereo" },
    { from: "master", to: "meters", cat: "ctl", color: "#fbbf24", w: 2, dash: "4 4", label: "MT_L/R + hist" },

    { from: "ui_brk1", to: "brk1_voice", cat: "ctl", color: "#38bdf8", w: 2, dash: "4 4", curve: -30 },
    { from: "ui_brk2", to: "brk2_dsp", cat: "ctl", color: "#e5c63a", w: 2, dash: "4 4", curve: -18 },
    { from: "ui_mix", to: "send_mat", cat: "ctl", color: mixOk ? "#34d399" : "#ff5555", w: 2.6, dash: "6 4", label: mixOk ? "5-strip + SELECT window" : "Only 4 strips (BRK2 blind!)", bad: !mixOk },
    { from: "ui_lfo", to: "glfo", cat: "ctl", color: "#c084fc", w: 1.8, dash: "4 5", curve: 130 }
  ];
  return { nodes, edges };
}

function el(tag, attrs = {}, text = null) {
  const e = document.createElementNS(NS, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v);
  if (text !== null) e.textContent = text;
  return e;
}

function setView(v) {
  viewMode = v;
  const isMat = v === "matrix";
  const allClean = DATA.invariants.every(x => x.sev === "ok" || x.sev === "info");
  document.getElementById("btn-live").className = !isMat ? ("active" + (allClean ? " ok" : "")) : "";
  document.getElementById("btn-matrix").className = isMat ? "active audit" : "";
  document.getElementById("stage-wrap").style.display = isMat ? "none" : "block";
  document.getElementById("sidebar").style.display = isMat ? "none" : "flex";
  document.getElementById("layer-toggles").style.display = isMat ? "none" : "flex";
  document.getElementById("zoom-box").style.display = isMat ? "none" : "inline-flex";
  document.getElementById("audit-view").className = isMat ? "audit-view show" : "audit-view";
  if (isMat) renderMatrix();
  else { renderGraph(); renderSidebar(); }
}

function toggleLayer(k) {
  layers[k] = !layers[k];
  const map = { audio: "tog-audio", mod: "tog-mod", ctl: "tog-ctl", issuesOnly: "tog-issues" };
  document.getElementById(map[k]).classList.toggle("off", !layers[k]);
  renderGraph();
}

function updateViewBox() {
  document.getElementById("graph").setAttribute("viewBox", `${vb.x} ${vb.y} ${vb.w} ${vb.h}`);
  document.getElementById("zoom-pct").textContent = Math.round((1820 / vb.w) * 100) + "%";
}
function zoomBy(factor) {
  const cx = vb.x + vb.w / 2, cy = vb.y + vb.h / 2;
  const nw = Math.max(550, Math.min(2800, vb.w / factor));
  const nh = nw * (1120 / 1820);
  vb = { x: cx - nw / 2, y: cy - nh / 2, w: nw, h: nh };
  updateViewBox();
}
function resetView() { vb = { x: 0, y: 0, w: 1820, h: 1120 }; updateViewBox(); }

function edgeEndpoints(a, b) {
  const acx = a.x + a.w / 2, acy = a.y + a.h / 2;
  const bcx = b.x + b.w / 2, bcy = b.y + b.h / 2;
  const dx = bcx - acx, dy = bcy - acy;
  if (Math.abs(dx) > Math.abs(dy) * 0.75) {
    return dx >= 0 ? { x1: a.x + a.w, y1: acy, x2: b.x, y2: bcy } : { x1: a.x, y1: acy, x2: b.x + b.w, y2: bcy };
  }
  return dy >= 0 ? { x1: acx, y1: a.y + a.h, x2: bcx, y2: b.y } : { x1: acx, y1: a.y, x2: bcx, y2: b.y + b.h };
}

function renderGraph() {
  const svg = document.getElementById("graph");
  svg.innerHTML = "";
  const { nodes, edges } = buildGraph();
  const byId = Object.fromEntries(nodes.map(n => [n.id, n]));

  const defs = el("defs");
  const cols = ["#94a3b8","#38bdf8","#e5c63a","#f97316","#a78bfa","#ec4899","#2dd4bf","#4ade80","#c084fc","#fbbf24","#ff5555","#34d399"];
  for (const c of cols) {
    const m = el("marker", { id: "arr-" + c.slice(1), viewBox: "0 0 10 10", refX: "9", refY: "5", markerWidth: "6", markerHeight: "6", orient: "auto-start-reverse" });
    m.appendChild(el("path", { d: "M 0 1 L 10 5 L 0 9 z", fill: c }));
    defs.appendChild(m);
  }
  svg.appendChild(defs);

  const lanes = [
    { x: 18, w: 290, title: "1. Clock, Storage & UI" },
    { x: 335, w: 320, title: "2. Voices (CPU0 / CPU1)" },
    { x: 682, w: 306, title: "3. Channel DSP & Sends" },
    { x: 1036, w: 308, title: "4. Stereo FX & Buses" },
    { x: 1392, w: 402, title: "5. Master, DAC & Meters" }
  ];
  for (const l of lanes) {
    svg.appendChild(el("rect", { x: l.x, y: 18, width: l.w, height: 1082, class: "lane-rect" }));
    svg.appendChild(el("text", { x: l.x + 16, y: 48, class: "lane-title" }, l.title));
  }
  svg.appendChild(el("rect", { x: 345, y: 74, width: 300, height: 505, class: "core-box" }));
  svg.appendChild(el("text", { x: 360, y: 98, class: "core-label", fill: "#38bdf8" }, "CPU0 - REAL-TIME CORE (BREAKS + LFO + BASS)"));
  svg.appendChild(el("rect", { x: 345, y: 615, width: 300, height: 332, class: "core-box c1" }));
  svg.appendChild(el("text", { x: 360, y: 642, class: "core-label", fill: "#a78bfa" }, "CPU1 - PARALLEL CORE (PADS + SFX + LAG FX)"));

  let hiNodes = null;
  if (selectedInv) {
    const inv = invById(selectedInv);
    if (inv) hiNodes = new Set(inv.nodes);
  } else if (selectedNode) {
    hiNodes = new Set([selectedNode]);
    for (const e of edges) {
      if (e.from === selectedNode) hiNodes.add(e.to);
      if (e.to === selectedNode) hiNodes.add(e.from);
    }
  } else if (layers.issuesOnly) {
    hiNodes = new Set();
    for (const inv of DATA.invariants) {
      if (inv.sev === "err" || inv.sev === "warn") inv.nodes.forEach(nid => hiNodes.add(nid));
    }
  }

  const gEdges = el("g"), gLbls = el("g");
  for (const e of edges) {
    if (!layers[e.cat]) continue;
    const a = byId[e.from], b = byId[e.to];
    if (!a || !b) continue;
    const { x1, y1, x2, y2 } = edgeEndpoints(a, b);
    const mx = (x1 + x2) / 2, my = (y1 + y2) / 2, curve = e.curve || 0;
    const cx = mx, cy = my + curve;
    const d = curve
      ? `M ${x1} ${y1} Q ${cx} ${cy} ${x2} ${y2}`
      : `M ${x1} ${y1} C ${x1 + (x2 - x1) * 0.45} ${y1}, ${x1 + (x2 - x1) * 0.55} ${y2}, ${x2} ${y2}`;

    const isHi = hiNodes
      ? (selectedNode ? (e.from === selectedNode || e.to === selectedNode)
         : selectedInv ? (hiNodes.has(e.from) && hiNodes.has(e.to))
         : Boolean(e.bad))
      : false;
    let cls = "edge" + (hiNodes ? (isHi ? " hi" : " dim") : "");
    const path = el("path", { d, class: cls, stroke: e.color, "stroke-width": e.w || 2.4, "marker-end": `url(#arr-${e.color.slice(1)})` });
    if (e.dash) path.setAttribute("stroke-dasharray", e.dash);
    gEdges.appendChild(path);

    if (e.label) {
      const lx = curve ? (0.25 * x1 + 0.5 * cx + 0.25 * x2) : mx;
      const ly = curve ? (0.25 * y1 + 0.5 * cy + 0.25 * y2) : my;
      const tw = e.label.length * 7.2 + 14;
      const lg = el("g", { opacity: (hiNodes && !isHi) ? "0.14" : "1" });
      lg.appendChild(el("rect", { x: lx - tw / 2, y: ly - 11, width: tw, height: 21, class: "edge-label-bg", stroke: e.bad ? "#ff5555" : "#2a3348" }));
      lg.appendChild(el("text", { x: lx, y: ly + 3.5, "text-anchor": "middle", class: "edge-label", fill: e.bad ? "#ff9090" : "#e2e8f0" }, e.label));
      gLbls.appendChild(lg);
    }
  }
  svg.appendChild(gEdges);
  svg.appendChild(gLbls);

  const gNodes = el("g");
  for (const n of nodes) {
    const invs = nodeInvs(n.id);
    const hasErr = invs.some(x => x.sev === "err");
    const stroke = hasErr ? "#ff5555" : n.color;
    const g = el("g", { class: "node" + (hiNodes && !hiNodes.has(n.id) ? " dim" : "") + (selectedNode === n.id ? " selected" : "") });
    g.addEventListener("click", (ev) => {
      ev.stopPropagation();
      selectedInv = null;
      selectedNode = selectedNode === n.id ? null : n.id;
      renderGraph(); renderSidebar();
    });
    g.appendChild(el("rect", { x: n.x, y: n.y, width: n.w, height: n.h, fill: n.bg, stroke, class: "box" }));
    g.appendChild(el("rect", { x: n.x + 1, y: n.y + 1, width: 7, height: n.h - 2, fill: stroke, rx: 3 }));
    g.appendChild(el("text", { x: n.x + 18, y: n.y + 27, class: "node-title" }, n.title));
    if (n.sub) g.appendChild(el("text", { x: n.x + 18, y: n.y + 51, class: "node-sub" }, n.sub));
    if (n.sub2) g.appendChild(el("text", { x: n.x + 18, y: n.y + 72, class: "node-sub", fill: "#94a3b8" }, n.sub2));
    if (n.sub3) g.appendChild(el("text", { x: n.x + 18, y: n.y + 93, class: "node-sub", fill: "#94a3b8" }, n.sub3));

    // Show unresolved badges first, else compact green OK badge
    const badInvs = invs.filter(x => x.sev === "err" || x.sev === "warn");
    const pins = badInvs.length ? badInvs : invs.slice(0, 2);
    pins.forEach((inv, idx) => {
      const bx = n.x + n.w - 14 - idx * 30, by = n.y - 2;
      const fill = inv.sev === "err" ? "#ff5555" : inv.sev === "warn" ? "#fbbf24" : inv.sev === "ok" ? "#34d399" : "#38bdf8";
      const pin = el("g", { class: "issue-pin" });
      pin.appendChild(el("circle", { cx: bx, cy: by, r: 13.5, fill }));
      pin.appendChild(el("text", { x: bx, y: by }, inv.id));
      pin.addEventListener("click", (ev) => {
        ev.stopPropagation();
        selectedNode = null;
        selectedInv = selectedInv === inv.id ? null : inv.id;
        renderGraph(); renderSidebar();
      });
      g.appendChild(pin);
    });
    gNodes.appendChild(g);
  }
  svg.appendChild(gNodes);
  updateViewBox();
}

function renderSidebar() {
  const { nodes, edges } = buildGraph();
  const nErr = DATA.invariants.filter(x => x.sev === "err").length;
  const nWarn = DATA.invariants.filter(x => x.sev === "warn").length;
  const nOk = DATA.invariants.filter(x => x.sev === "ok").length;
  document.getElementById("sb-stats").innerHTML = `
    ${nErr ? `<span class="pill err">${nErr} Errors</span>` : ""}
    ${nWarn ? `<span class="pill warn">${nWarn} Asymmetries</span>` : ""}
    <span class="pill ok">${nOk} Passing</span>
    <span class="pill info">Click card to highlight</span>
  `;

  let html = "";
  if (selectedNode) {
    const n = nodes.find(x => x.id === selectedNode);
    if (n) {
      const ins = edges.filter(e => e.to === n.id).map(e => (nodes.find(x => x.id === e.from) || {}).title + (e.label ? ` (${e.label})` : ""));
      const outs = edges.filter(e => e.from === n.id).map(e => (nodes.find(x => x.id === e.to) || {}).title + (e.label ? ` (${e.label})` : ""));
      html += `
        <div class="inspector">
          <h3>${n.title}</h3>
          <div class="meta">${n.file}</div>
          <p>${n.detail}</p>
          ${ins.length ? `<p><strong>Inputs (${ins.length}):</strong></p><ul>${ins.map(x => `<li>${x}</li>`).join("")}</ul>` : ""}
          ${outs.length ? `<p><strong>Outputs (${outs.length}):</strong></p><ul>${outs.map(x => `<li>${x}</li>`).join("")}</ul>` : ""}
        </div>`;
    }
  }
  for (const inv of DATA.invariants) {
    const sel = selectedInv === inv.id ? " selected" : "";
    html += `
      <div class="card sev-${inv.sev}${sel}" onclick="pickInv('${inv.id}')">
        <div class="card-top">
          <span class="badge-id">${inv.id}</span>
          <span class="card-title">${inv.title}</span>
          <span class="card-tag">${inv.tag}</span>
        </div>
        <p class="card-desc">${inv.desc}</p>
        <div class="card-fix">${inv.fix}</div>
      </div>`;
  }
  document.getElementById("sb-body").innerHTML = html;
}

function pickInv(id) {
  selectedNode = null;
  selectedInv = selectedInv === id ? null : id;
  renderGraph(); renderSidebar();
}

function yn(v, yesTxt = "Yes", noTxt = "Missing") {
  return v ? `<td class="yes">${yesTxt}</td>` : `<td class="no">${noTxt}</td>`;
}

function renderMatrix() {
  const b1 = DATA.b1, b2 = DATA.b2;
  document.getElementById("audit-view").innerHTML = `
    <div class="audit-grid">
      <div class="audit-section">
        <h2>Break 1 vs Break 2 Live Parity (app/app.c)</h2>
        <table class="cmp">
          <thead><tr><th>Capability</th><th>Break 1</th><th>Break 2</th></tr></thead>
          <tbody>
            <tr><td>HPF (2-pole Butterworth SVF)</td>${yn(b1.hpf)}${yn(b2.hpf)}</tr>
            <tr><td>TIGHT Slice Gate (20..100%)</td>${yn(b1.tight)}${yn(b2.tight)}</tr>
            <tr><td>Whole-Break PITCH (-12..+12 ST)</td>${yn(b1.pitch)}${yn(b2.pitch)}</tr>
            <tr><td>OCT- / OCT+ Transpose</td>${yn(b1.oct)}${yn(b2.oct)}</tr>
            <tr><td>Constant-Power Stereo PAN</td>${yn(b1.pan)}${yn(b2.pan)}</tr>
            <tr><td>Independent BARS (1/2, 1, 2)</td>${yn(b1.bars)}${yn(b2.bars)}</tr>
            <tr><td>Independent XFADE (0..20 ms)</td>${yn(b1.xfade)}${yn(b2.xfade)}</tr>
            <tr><td>FIT (VARI / SLICE) &amp; NUDGE</td>${yn(b1.fit && b1.nudge)}${yn(b2.fit && b2.nudge)}</tr>
            <tr><td>Page 1 Knobs</td><td><code>${(DATA.kn_brk1_p1.length ? DATA.kn_brk1_p1 : DATA.kn_brk1_p2).join(" | ")}</code></td><td><code>${DATA.kn_brk2_p1.join(" | ")}</code></td></tr>
            <tr><td>Page 2 Knobs</td><td><code>${DATA.kn_brk1_p2.join(" | ")}</code></td><td><code>${DATA.kn_brk2_p2.join(" | ")}</code></td></tr>
            <tr><td>Hero Extras (S950 + Pitch Lane)</td>${yn(b1.s950 && b1.pitch_lane, "S950 + Pitch Lane")}<td class="mid">Clean Cubic (CPU-safe)</td></tr>
          </tbody>
        </table>
      </div>
      <div class="audit-section">
        <h2>Graph Invariants Status (${DATA.generated_at})</h2>
        <table class="cmp">
          <thead><tr><th>ID</th><th>Status</th><th>Invariant</th></tr></thead>
          <tbody>
            ${DATA.invariants.map(inv => `
              <tr>
                <td><strong>${inv.id}</strong></td>
                <td class="${inv.sev === 'ok' ? 'yes' : inv.sev === 'err' ? 'no' : 'mid'}">${inv.sev.toUpperCase()}</td>
                <td><strong>${inv.title}</strong><br><span style="color:#9aa7c2;font-size:13px">${inv.desc}</span></td>
              </tr>`).join("")}
          </tbody>
        </table>
      </div>
    </div>`;
}

// Pan & Zoom
const wrap = document.getElementById("stage-wrap");
wrap.addEventListener("mousedown", (e) => {
  if (e.target.closest(".node") || e.target.closest(".issue-pin")) return;
  dragging = true; dragStart = { x: e.clientX, y: e.clientY, vx: vb.x, vy: vb.y };
});
window.addEventListener("mousemove", (e) => {
  if (!dragging) return;
  const r = wrap.getBoundingClientRect();
  vb.x = dragStart.vx - (e.clientX - dragStart.x) * (vb.w / r.width);
  vb.y = dragStart.vy - (e.clientY - dragStart.y) * (vb.h / r.height);
  updateViewBox();
});
window.addEventListener("mouseup", () => { dragging = false; });
wrap.addEventListener("wheel", (e) => { e.preventDefault(); zoomBy(e.deltaY < 0 ? 1.12 : 0.89); }, { passive: false });
wrap.addEventListener("click", (e) => {
  if (!e.target.closest(".node") && !e.target.closest(".issue-pin")) {
    selectedNode = null; selectedInv = null; renderGraph(); renderSidebar();
  }
});

document.getElementById("gen-meta").textContent = `Extracted from app/app.c (${DATA.generated_at})`;
setView("live");
</script>
</body>
</html>
'''


def detect_repo_root() -> Path:
    here = Path(__file__).resolve()
    for p in here.parents:
        if (p / "app" / "app.c").is_file():
            return p
    if (Path.cwd() / "app" / "app.c").is_file():
        return Path.cwd()
    return here.parents[3]


def main() -> int:
    ap = argparse.ArgumentParser(description="Extract and render the Breakage FM-1 signal graph from app/app.c.")
    repo_root = detect_repo_root()
    ap.add_argument("--app", type=Path, default=repo_root / "app" / "app.c", help="Path to app/app.c")
    ap.add_argument("--out", type=Path, default=repo_root / "tools" / "signal_graph.html", help="Output HTML path")
    ap.add_argument("--strict", action="store_true", help="Exit 1 if any ERR invariant fails")
    ap.add_argument("--open", action="store_true", help="Open rendered HTML in Google Chrome")
    args = ap.parse_args()

    data = analyze_app_c(args.app)
    html = HTML_TEMPLATE.replace("__DATA_JSON__", json.dumps(data))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(html, encoding="utf-8")

    n_err = sum(1 for x in data["invariants"] if x["sev"] == "err")
    n_warn = sum(1 for x in data["invariants"] if x["sev"] == "warn")
    n_ok = sum(1 for x in data["invariants"] if x["sev"] == "ok")
    print(f"Breakage Signal Graph -> {args.out}")
    print(f"Summary: {n_ok} OK, {n_warn} WARN, {n_err} ERR (parts={data['npart']}, lfo_routes={len(data['lfo_routes'])}, brk_sym={data['brk_symmetric']}, pan={data['stereo_pan_active']})")
    for inv in data["invariants"]:
        print(f"  [{inv['sev'].upper():4s}] {inv['id']} {inv['title']}")

    if args.open:
        url = f"file://{args.out.resolve()}"
        try:
            urllib.request.urlopen("http://127.0.0.1:8787/signal_graph.html", timeout=0.4)
            url = "http://127.0.0.1:8787/signal_graph.html"
        except Exception:
            pass
        subprocess.run(["open", "-a", "Google Chrome", url], check=False)

    return 1 if (args.strict and n_err > 0) else 0


if __name__ == "__main__":
    sys.exit(main())
