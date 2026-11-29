---
name: breakage-signal-graph
description: >-
  Parses Breakage FM-1 firmware (app/app.c) to deterministically reconstruct and
  audit the complete audio, modulation, dual-core, and UI control signal graph,
  rendering a consistent interactive HTML visualizer (tools/signal_graph.html)
  and checking architectural invariants (unconnected controls, dead DSP inputs,
  Break 1 vs Break 2 parity, MIX strip alignment, stereo pan, and LFO routing).
  Use before or after modifying Breakage DSP, mixer, LFO, or edit-page routing.
---

# Breakage Signal Graph & Architecture Audit

Use this skill whenever designing, auditing, or refactoring Breakage's audio
processing chain, modulation routing, mixer topology, or UI knob/page layout.

## What It Guarantees

Running the bundled parser against `app/app.c` produces a **consistent, repeatable**
graph and invariant audit every time, with zero stale hand-edited diagrams:

1. **Automated Extraction from `app/app.c`:**
   - Part count (`NPART`), mixer strip topology (`NMIX` / `MIX_ORD` / `mix_win`), and peak meters (`MT_*`)
   - Exact knob tables (`KN[NPG][4]`, `KN_MIX_TBL`, `ROUTE_S`) and `EDIT` cycle (`SEC[]`)
   - Dual-core CPU0 / CPU1 execution boundaries (`c1_voices_job`, `c1_fx_job`, `fx_lags`)
   - Break 1 vs Break 2 DSP and page parity (`HPF`, `TIGHT`, `PITCH`, `PAN`, `FIT`, `BARS`, `NUDGE`, `XFADE`, `S950`, `PITCH LANE`, `OCT-/+`)
   - Send matrix wiring (`sg[NPART][NFX]`), `SFX` reverb tap, stereo pan gains, Global LFO targets, `HOME` bindings, and `app_sysex` coverage
2. **Automated Graph Invariants (`I1..I9`):**
   - `I1` **Send Control Reachability:** Every wired `part[p].send[fx]` has a reachable UI knob.
   - `I2` **SFX Reverb Single-Wire Integrity:** No dead `part[P_HITS].send[FX_REV]` vs `sfx_vmix` split.
   - `I3` **MIX Strip & Mute Parity:** Visible strips and meters match `NPART` and white-key mutes 1:1.
   - `I4` **Break 1 / Break 2 Pipeline Symmetry:** Both breaks share Page 1 (`TONE`: `HPF, TIGHT, PITCH, PAN`) and Page 2 (`TIMING`: `FIT, BARS, NUDGE, XFADE`) with no silently borrowed parameters.
   - `I5` **Stereo Dry Field (Pan):** Both breaks apply constant-power stereo pan into `rb_pl/rb_pr`.
   - `I6` **Global LFO Routing Coverage:** 4-target routing (`BASS`, `BRK 1`, `BRK 2`, `DRUMS`).
   - `I7` **HOME Live Controls & Visibility:** All 4 HOME knobs bound and Break 2 visible on HOME.
   - `I8` **Core Placement Clarity:** Documents `FX_MOD` adaptive core split (Chorus CPU1 lag vs Phaser/LoFi CPU0 in-time).
   - `I9` **SysEx Remote Coverage:** Break 1 (`0x50`), SFX (`0x56`), Break 2 (`0x57`), and full LFO routing (`0x55`).

## Steps

1. Run the generator script from the Breakage repository root:
   ```bash
   python3 skill/breakage-signal-graph/scripts/gen_signal_graph.py --strict --open
   ```
   Optional flags:
   - `--app path/to/app.c` (auto-detects `app/app.c` from script ancestry or CWD)
   - `--out path/to/signal_graph.html` (defaults to `<repo>/tools/signal_graph.html`)
   - `--strict` (exit non-zero if any `ERR` invariant fails)
   - `--open` (open the rendered graph in Google Chrome via `http://127.0.0.1:8787/signal_graph.html` if `tools/studio_server.py` is running, else `file://`)

2. Review the terminal invariant report (`OK` / `WARN` / `ERR` counts).
3. Inspect the rendered interactive graph in Chrome (`http://127.0.0.1:8787/signal_graph.html` or `tools/signal_graph.html`) before and after architectural changes to confirm every intended fix turned green with zero regressions.
4. Keep the generator in sync whenever adding new parts, FX slots, LFO routes, or panel sections.
