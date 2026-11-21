# Breakage

Breakage turns the M-VAVE FM-1 into a four-part drum and bass / jungle groovebox synced to internal or USB MIDI clock:

- **BREAK:** 16 classic one-bar breaks on the white keys with 11 per-break slice variations on the black keys, crossfade, varispeed/slice fit, loop length, nudge, and a 2-bar x 16-step per-slice PITCH lane.
- **BASS:** 16 two-bar basslines with variations, dual-oscillator synth, resonant LP/BP filter with live modulation curve, LFO, drive, sub shaper, and `OCT-/+` octave shift.
- **SFX:** 16 synthesized jungle FX patterns with variations, dedicated dub delay, reverb send, compressor, and `OCT-/+` pitch shift.
- **PADS:** 16 two-bar dub chord stab patterns with variations, analog chord synth, notch motion, chord-synced LFO, and `OCT-/+` octave shift.
- **MIX / FX / LFO:** 4-channel mixer with live meters and sends to stereo ping-pong delay, 11 reverb modes, chorus/phaser/lofi mod, master compressor/pump/EQ/tape/limiter, and a 3-stage routed LFO.
- **Performance Keys & Shortcuts:** Single tap switches cleanly to a singleton pattern or variation (tap the sole active key to rest); hold multiple keys together to chord/iterate; hold `OCT-` (Shift) + tap to add/remove without resetting; hold `SEL` for fine knob steps; `ENV` jumps to the active part's envelope/filter page; `GLO` opens clock/tempo/load/factory/CPU pages; `SAVE` + white keys `1..8` load/store scenes; hold `HOME` for a context-aware controls map.

## Quick Start

### 1. Submodules & Break Banks (Zero-Compiler End-User Setup)
```sh
git submodule update --init --recursive
```
Breakage stores its **16 one-bar breaks** in the FM-1's flash data area (`BRKB` bank, `286 KB` max) so prebuilt `.fwsc` releases need **zero third-party audio compiled in** and uploaded break banks persist across future firmware updates.

- **Interactive installer (firmware + break bank over USB-MIDI):**
  ```sh
  ./install.sh [path/to/breakage.fwsc]
  ```
- **Build / customize a break bank directly (Rhythm-Lab free breaks with approval prompt and/or your own WAV/MP3/AIFF/FLAC loops):**
  ```sh
  python3 tools/breakage_bank.py setup --push
  ```
- **Claude Code Skill:** Install `skill/breakage-breaks/SKILL.md` so Claude Code can help users pick, slice, verify, and upload their own break banks onto their FM-1:
  ```sh
  npx degit --force tnn1t1s/breakage/skill/breakage-breaks .claude/skills/breakage-breaks
  ```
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
