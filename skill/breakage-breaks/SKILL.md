---
name: breakage-breaks
description: Curate, slice, post-process, and upload custom 16-break banks (.brkb) to an M-VAVE FM-1 running Breakage firmware. Use when a user wants to install Breakage breaks, download free breaks from rhythm-lab.com, or build a custom break bank from their own WAV/MP3/AIFF/FLAC loops.
---

# Breakage Break Bank Skill

Help the user build and upload a **16-break bank (`.brkb`)** onto their M-VAVE FM-1 running **Breakage**, with zero C compiler or SDK required.

Breakage stores 16 one-bar breaks in the FM-1's flash data windows (`0x97000..0xFC000`, `286 KB` max). Uploaded banks persist across future firmware updates.

## Workflow (Always Follow This Order)

### Step 1: Choose a Pack, Write the Manifest & Ask User Approval First
Breakage ships three curated 16-slot break packs (plus full custom slot replacement):
- **`classic`** (default): 16 classic 1st-gen funk/soul breaks from `https://rhythm-lab.com/breakbeats/` (Amen, Funky Drummer, Think, Apache, Hot Pants, Cold Sweat, Soul Pride, Skull Snaps, etc.).
- **`gen2`**: 16 canonical 2nd-gen jungle/DnB breaks from `https://archive.org/` (Keys 1-8 Break 1 anchors: Tramen, Boymerang, Terrorist, Terminator, Angels Fell, Terrain, Bombscare, Hurt U So; Keys 9-16 Break 2 top-layers & steppers: The Flow, Pulp Fiction, Breakbeat 6B, Helicopter, Samurai, Metropolis, Shadow Box, Jungle Think).
- **`hybrid`**: Best-of-both dual-deck pack with Keys 1-8 classic 1st-gen funk breaks and Keys 9-16 canonical 2nd-gen jungle breaks.

Before downloading any third-party breaks, generate the requested pack's manifest and readable `SAMPLES.md`:

```sh
python3 tools/breakage_bank.py manifest --pack classic -o work/breaks_manifest.json --doc work/SAMPLES.md
# or --pack gen2, or --pack hybrid
# list all packs at any time:
python3 tools/breakage_bank.py list-packs
```

Show the user the 16-slot list (white keys `1..16`) and ask explicitly:

1. **Pack & approval prompt:** *"Which pack would you like (`classic`, `gen2`, or `hybrid`), and would you like to download these free breaks for your own personal use, or build from your own break files?"*
2. **Custom replacement offer:** *"Would you like to replace any slot(s) 1..16 with your own breaks?"*

Never download third-party break files without an explicit yes from the user.

### Step 2: Guide the User on Custom Break Lengths & Slicing
When the user supplies their own audio files (WAV, MP3, AIFF, FLAC, M4A), give them clear guidance and help slice cleanly:

- **What Breakage expects:** One clean **1-bar loop** per slot (4 beats, starting right on the Beat 1 transient, ending cleanly on the next Beat 1). Breakage divides every break into **16 equal 16th-note slices** for live chop variations and per-step pitch sequencing.
- **How `tools/breakage_bank.py` post-processes each slot:**
  - Extracts 1 exact bar (`bars` + `bar`, or exact `start_s` + `dur_s` in seconds).
  - Peak-normalizes to `-1.0 dBFS` with a `1.5 ms` de-click edge fade.
  - Varispeed-resamples that 1 bar to **`31,129` samples @ `22,050 Hz` mono** (`1 bar @ 170 BPM`, fitting the FM-1's `BK_MAX = 31,232` RAM buffer and 4-bit IMA ADPCM flash budget).
- **Manifest entry options (`work/breaks_manifest.json`):**
  - Clean 1-bar, 2-bar, or 4-bar loop:
    ```json
    {"slot": 5, "name": "my break", "file": "/path/to/loop.wav", "bars": 2, "bar": 1}
    ```
  - Exact slice out of a longer recording or full track (compute `dur_s = 240.0 / bpm` for 1 bar):
    ```json
    {"slot": 5, "name": "my break", "file": "/path/to/track.wav", "start_s": 12.42, "dur_s": 1.742}
    ```
  - Names are truncated to 15 ASCII characters and displayed on the FM-1 screen.

If the user gives you a directory of their own breaks, inspect file durations (e.g., `afinfo` / `ffprobe` / `wave`), verify whether each file is 1, 2, or 4 bars, confirm any trim offsets with them, and update `work/breaks_manifest.json`.

### Step 3: Build & Verify the `.brkb` Bank
Once the user has approved the manifest (and any Rhythm-Lab downloads):

```sh
# With approved Rhythm-Lab URLs + any local overrides:
python3 tools/breakage_bank.py build work/breaks_manifest.json -o work/breakage.brkb --allow-download

# Or purely from local files (no downloads):
python3 tools/breakage_bank.py build /path/to/my-breaks-dir -o work/breakage.brkb
```

Always inspect the resulting bank before uploading:

```sh
python3 tools/breakage_bank.py inspect work/breakage.brkb
```

Verify:
- `BRKB v1 OK` (both header CRC-32 and payload CRC-32 valid)
- All 16 slots have the expected names and `31129 samples` (~`15565 B` each, total ~`249 KB`, well under the `286 KB` limit).

### Step 4: Ask Before Uploading to the FM-1
Confirm the FM-1 is connected over USB with a data cable and ask the user before writing to device flash:

```sh
uv run --with mido --with python-rtmidi python tools/breakage_bank.py push work/breakage.brkb
```

The FM-1 screen will display `LOADING BREAK BANK 0%..100%` and switch immediately to the new bank once finished.

### Optional: Building Firmware Without Built-In Breaks
Breakage firmware builds cleanly with zero embedded break audio (`BREAKAGE_NO_BUILTIN_BREAKS`), falling back to a procedural synth drum kit until a `.brkb` bank is uploaded:

```sh
NO_BUILTIN_BREAKS=1 HETZ_ROLE='*' tools/hetz_build_submit.sh build-out
```
