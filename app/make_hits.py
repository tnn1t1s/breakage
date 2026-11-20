#!/usr/bin/env python3
"""The HITS section's 16 sounds -> app/hits.h (tools/make_bank.py: 22.05 kHz ADPCM, names HIT_*), one per white key.

  make_hits.py HITS_DIR      (hit01.wav .. hit16.wav: each 0.7 s at most)

The set in use: Blu Mar Ten's free jungle vocal samples (Highpass Resources, youtube.com/watch?v=tOPgeZDJTyY), its
audio chopped at its silences (20 dB under the peak, a piece over 2 s split again), the 16 loudest in time order, each
to -1 dB with a 30 ms fade at its end. Third-party audio: hits.h stays out of git (the build fetches it)."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from make_bank import make   # noqa: E402

if __name__ == "__main__":
    src = pathlib.Path(sys.argv[1])
    files = sorted(src.glob("hit*.wav"))[:16]
    make(pathlib.Path(__file__).resolve().parent / "hits.h", 22050, [(f.stem, f) for f in files],
         "Breakage 16 hits", prefix="HIT")
