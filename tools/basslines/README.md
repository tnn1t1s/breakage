# tools/basslines

Data and generator for Breakage's 16 basslines (white keys) and 11 per-line variants (black keys), compiled into `app/bass_data.h`.

## Regenerating `app/bass_data.h`

```sh
python3 tools/basslines/make_bass_h.py
```

- `patterns.py`: the 16 basslines as `(step, length, note)` over 32 sixteenths.
- `kept.json`: the exported lines, variants, and 8 synth voice presets (`808`, `reese`, `foghorn`, `womp`, `wobble`, `fm`, `neuro`, `sub`).
- `make_bass_h.py`: compiles `kept.json` into `app/bass_data.h` using `shared/bass.h` types (`bass_sound_t`, `bass_note_t`).
