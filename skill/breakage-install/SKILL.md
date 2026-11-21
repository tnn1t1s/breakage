---
name: breakage-install
description: Guided end-to-end installation of Breakage firmware and a custom 16-break bank onto an M-VAVE FM-1 over USB-MIDI. Use when a user wants to set up or install Breakage from scratch on their FM-1.
---

# Breakage Guided FM-1 Installer Skill

Walk the user step-by-step through installing **Breakage** firmware and loading a **16-break bank (`.brkb`)** onto their M-VAVE FM-1 over USB-MIDI. No C compiler, no JieLi SDK, and no extra API keys are required.

## Safety Rules
- **Never flash firmware or write flash banks without explicit user confirmation.**
- **Never download third-party breaks from `rhythm-lab.com` without explicit user approval.**
- Always verify USB connection and CRC-32 checksums before writing to hardware.

## Step 1: Check Prerequisites & USB Connection
1. Verify `uv` (preferred) or `python3` with `mido` + `python-rtmidi` is available.
2. Check if the M-VAVE FM-1 is connected with a USB data cable:
   ```sh
   uv run --with mido --with python-rtmidi python base/tools/fm1_install.py --info
   ```
   If no device is found, ask the user to connect the FM-1 with a USB **data** cable (not charge-only), power it on, and confirm before retrying.

## Step 2: Flash Breakage Firmware (`.fwsc`)
1. Look for a prebuilt `breakage*.fwsc` in `build-out/`, `app/build/`, or a path provided by the user (or check GitHub Releases if the repo is public).
   - If the FM-1 is already running the latest Breakage build, ask whether they want to skip flashing and jump straight to Step 3 (break bank).
2. Ask the user for explicit confirmation before flashing:
   *"Ready to flash `<path/to/breakage.fwsc>` onto your FM-1 over USB-MIDI? (Your uploaded break bank in flash will be preserved.)"*
3. On yes, run:
   ```sh
   uv run --with mido --with python-rtmidi python base/tools/fm1_install.py <path/to/breakage.fwsc> --yes
   ```

## Step 3: Curate the 16-Break Bank (Approval + Custom Replacements)
1. Generate the default 16-slot manifest and readable `work/SAMPLES.md`:
   ```sh
   python3 tools/breakage_bank.py manifest -o work/breaks_manifest.json --doc work/SAMPLES.md
   ```
2. Show the user the 16-slot list (white keys `1..16`, featuring classic breaks from `https://rhythm-lab.com/breakbeats/` with Skull Snaps in slot 13) and ask BOTH questions clearly:
   - **Download approval:** *"Would you like to download these free breaks from rhythm-lab.com for your own personal use, or build purely from your own break files?"*
   - **Custom replacements:** *"Would you like to replace any slot(s) 1..16 with your own breaks?"*
3. If the user provides their own audio files (WAV, MP3, AIFF, FLAC, M4A):
   - Explain length guidance clearly: Breakage expects **1-bar loops** (4 beats starting on Beat 1), auto-extracts 1 bar from cleanly trimmed 1/2/4/8-bar loops (`bars` + `bar`), or extracts any exact section via `start_s` + `dur_s` (`dur_s = 240.0 / bpm`), then normalizes to `-1 dBFS` and resamples to `31,129` samples @ `22,050 Hz` (170 BPM) so all 16 slices align with Breakage's variation chops.
   - Update `work/breaks_manifest.json` with their choices (names up to 15 ASCII chars).

## Step 4: Post-Process, Verify & Upload Break Bank
1. Build the `.brkb` bank:
   ```sh
   # If user approved Rhythm-Lab downloads (with or without custom slot overrides):
   python3 tools/breakage_bank.py build work/breaks_manifest.json -o work/breakage.brkb --allow-download

   # If purely local user files:
   python3 tools/breakage_bank.py build work/breaks_manifest.json -o work/breakage.brkb
   ```
2. Inspect and verify CRCs:
   ```sh
   python3 tools/breakage_bank.py inspect work/breakage.brkb
   ```
   Confirm `BRKB v1 OK` and all 16 slots are present.
3. Ask the user for confirmation, then upload directly to FM-1 flash over USB-MIDI:
   ```sh
   uv run --with mido --with python-rtmidi python tools/breakage_bank.py push work/breakage.brkb
   ```

## Step 5: Live Verification
Verify Breakage is running cleanly and reports the newly loaded break bank:
```sh
uv run --with mido --with python-rtmidi python tools/breakage_ctl.py state
```
Report the active break name, BPM, `xruns`, and `cpu2` status to the user, and mention that they can use the `breakage-breaks` skill anytime to swap breaks or the `breakage-presets` skill to design and save live patches.
