---
name: breakage-presets
description: Pull, inspect, design, edit, and push Breakage BRG1 presets on an M-VAVE FM-1 over USB-MIDI. Use when a user wants to save a patch, tweak bass/pads/SFX/FX/master settings programmatically, or design genre-authentic jungle/DnB patches directly with their coding agent.
---

# Breakage Preset Design & Management Skill

Use Breakage's lossless **BRG1** binary <-> JSON codec (`tools/brg1.py`) and USB-MIDI preset tool (`tools/breakage_preset.py`) to inspect, back up, edit, and push full 8-block patches directly on the user's M-VAVE FM-1, using the user's own agent CLI (no extra API keys needed).

## Core Commands

1. **Inspect live FM-1 state (read-only):**
   ```sh
   uv run --with mido --with python-rtmidi python tools/breakage_ctl.py state
   ```
2. **Back up the live FM-1 patch to JSON:**
   ```sh
   uv run --with mido --with python-rtmidi python tools/breakage_preset.py save work/current_patch.json
   ```
3. **Decode a preset into readable BRG1 JSON IR:**
   ```sh
   python3 tools/brg1.py decode work/current_patch.json
   ```
4. **View the full editable schema and bounds:**
   ```sh
   python3 tools/brg1.py schema full
   ```
5. **Apply a patch edit cleanly in Python using `tools/brg1.py`:**
   - Decode the saved preset (`brg1.decode(brg1.load_preset_blob(...))`).
   - Apply partial changes via `brg1.apply_patch(ir, patch_dict, scope="full")` (automatically validates and clamps every range/enum and enforces firmware limits).
   - Check both threecycle LFOs (`ir["lfo"]`, `ir["lfo2"]`) with `brg1.three_check(...)` so stage lengths divide the 2-bar loop cleanly.
   - Re-encode with `brg1.encode(new_ir)` and verify round-trip with `python3 tools/brg1.py verify <out.json>`.
6. **Push the new preset to the FM-1 (always ask user confirmation first, and keep their backup!):**
   ```sh
   uv run --with mido --with python-rtmidi python tools/breakage_preset.py load work/new_patch.json
   ```

## Key Hardware Rules When Designing Patches
- **Bass sound slot matching:** Each bassline `1..16` plays a fixed bass sound slot (`reese`, `foghorn`, `808`, `fm`, `womp`, `wobble`, `sub`, `neuro`). Edit the sound slot matching the chosen `parts.bass.pat_set`! A line's slot can be changed (PRESET on the BASS pages): `parts.bass.line_sounds`, 16 entries, each a sound name or `null` for the line's factory slot (absent: all factory).
- **Two global LFOs, no bass-sound LFO (issue #17):** `lfo` + `global.lfo_*` is LFO 1, `lfo2` + `global.lfo2_*` is LFO 2 (the same fields: `lfo`, `l`, `h`, `s`; `_to`, `_oct`, `_base_hz`, `_q`, `_preset`). The bass sound's own `bass.<sound>.lfo/ldepth/l/h/s` stay in the format but no longer play: route an LFO to `"bass"` instead. Both LFOs may route to the same target and their octaves add, so avoid stacking two heavy wobbles unintentionally; on a shared break filter, the lower-numbered LFO's CUT and REZ apply. Presets without LFO 2 load with it off. `tools/breakage_ctl.py lfo2 route|depth|preset` sets it live.
- **Break PITCH lane (`parts.break.pitch_steps`, `parts.break.pitch_bars`):** 2 bars x 16 steps (`-12..+12` semitones) plus 2 bar offsets (`-12..+12`).
- **Audio analysis:** If the user records their FM-1 output to a WAV file, run `python3 tools/mix_analyze.py recording.wav` to get true peak, LUFS, 8-band balance, mud/boxiness check, and stereo correlation diagnostics.
