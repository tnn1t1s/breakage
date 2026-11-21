# Breakage

Breakage turns the M-VAVE FM-1 into a four-part drum and bass / jungle groovebox synced to internal or USB MIDI clock:

- **BREAK:** 16 classic one-bar breaks on the white keys with 11 per-break slice variations on the black keys, crossfade, varispeed/slice fit, loop length, nudge, and a 2-bar x 16-step per-slice PITCH lane.
- **BASS:** 16 two-bar basslines with variations, dual-oscillator synth, resonant LP/BP filter with live modulation curve, LFO, drive, sub shaper, and `OCT-/+` octave shift.
- **SFX:** 16 synthesized jungle FX patterns with variations, dedicated dub delay, reverb send, compressor, and `OCT-/+` pitch shift.
- **PADS:** 16 two-bar dub chord stab patterns with variations, analog chord synth, notch motion, chord-synced LFO, and `OCT-/+` octave shift.
- **MIX / FX / LFO:** 4-channel mixer with live meters and sends to stereo ping-pong delay, 11 reverb modes, chorus/phaser/lofi mod, master compressor/pump/EQ/tape/limiter, and a 3-stage routed LFO.
- **Performance Keys & Shortcuts:** Single tap switches cleanly to a singleton pattern or variation (tap the sole active key to rest); hold multiple keys together to chord/iterate; hold `OCT-` (Shift) + tap to add/remove without resetting; hold `SEL` for fine knob steps; `ENV` jumps to the active part's envelope/filter page; `GLO` opens clock/tempo/load/factory/CPU pages; `SAVE` + white keys `1..8` load/store scenes; hold `HOME` for a context-aware controls map.

## Quick Start (Agent-First Install)

### Prerequisite
Install any one of the supported agent CLIs (you bring your own CLI/account; Breakage never asks for API keys):
- **Claude Code** (`claude`)
- **OpenAI Codex CLI** (`codex`)
- **Antigravity** (`agy`)

### 1. Run `./install.sh`
```sh
git clone --recursive https://github.com/tnn1t1s/breakage
cd breakage
./install.sh
```
`./install.sh` verifies that `claude`, `codex`, or `agy` is installed, installs Breakage's 3 skills (`breakage-install`, `breakage-breaks`, `breakage-presets`) into your agent's skill folder, and launches the guided setup:
1. Flashes the prebuilt `breakage.fwsc` onto your FM-1 over USB-MIDI (no C compiler or SDK required).
2. Writes `work/SAMPLES.md` and asks whether you want to download the 16 free classic breaks from `rhythm-lab.com` (with Skull Snaps in slot 13) for your own personal use, or build from your own break files.
3. Lets you replace any slot `1..16` with your own WAV/MP3/AIFF/FLAC breaks (with length/bar slicing guidance), post-processes all 16 to 1 bar @ 170 BPM (22,050 Hz IMA ADPCM), and uploads the `.brkb` bank directly into the FM-1's flash data windows (persisting across future firmware updates).

### Manual / Direct CLI Tools (Optional)
- **Interactive break-bank setup:** `python3 tools/breakage_bank.py setup --push`
- **Clean sample-free firmware build (falls back to built-in procedural synth drums until a `.brkb` bank is uploaded):**
  ```sh
  NO_BUILTIN_BREAKS=1 HETZ_ROLE='*' tools/hetz_build_submit.sh /tmp/breakage-release
  ```

### 2. Host Simulator Tests
```sh
app/tests/run.sh /tmp/breakage-tests
```

### 3. Build & Flash Firmware
- **Local Linux build:** `./build.sh` (requires JieLi toolchain + AC79 SDK)
- **Remote Hetzner build:** `HETZ_ROLE='*' tools/hetz_build_submit.sh /tmp/breakage-out`
- **Flash over USB-MIDI:**
  ```sh
  uv run --with mido --with python-rtmidi python base/tools/fm1_install.py /tmp/breakage-out/breakage.fwsc --yes
  ```

### 4. Remote Control & Presets
```sh
uv run --with mido --with python-rtmidi python tools/breakage_ctl.py state
uv run --with mido --with python-rtmidi python tools/breakage_preset.py save my_patch
uv run --with mido --with python-rtmidi python tools/breakage_preset.py load my_patch
```

## Licence

Free software under the **MPL-2.0** (see [LICENSE](LICENSE) and [LICENSING.md](LICENSING.md)). Built on [fm1-base](https://github.com/charlesvestal/fm1-base) by Charles Vestal and [felucca-bsp](https://github.com/hugelton/felucca-bsp) by Leo Kuroshita (@kurogedelic), Hugelton Instruments.
