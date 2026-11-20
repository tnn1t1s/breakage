#!/usr/bin/env python3
"""The 16 breaks -> app/breaks.h (tools/make_bank.py: 22.05 kHz ADPCM), one per white key.

  make_breaks.py BREAKS_DIR       (one-bar 170 BPM MP3/WAV set)

Each break is decoded with macOS afconvert, which trims the MP3's priming and padding: one bar at 170 BPM."""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from make_bank import make   # noqa: E402

KEYS = ["amen_brother", "funky_drummer", "think--badsister", "apache", "hot_pants", "cold_sweat",
        "give_it_up_or_turnit_a_loose", "assembly_line", "sesame_street", "soul_pride", "kool_is_back", "worm",
        "tighten_up", "sneakin_in_the_back", "ode_to_billy_joe", "scorpio"]
NAMES = ["amen brother", "funky drummer", "think", "apache", "hot pants", "cold sweat", "give it up", "assembly line",
         "sesame street", "soul pride", "kool is back", "worm", "tighten up", "sneakin", "billy joe", "scorpio"]

if __name__ == "__main__":
    root = pathlib.Path(__file__).resolve().parent
    src = pathlib.Path(sys.argv[1])
    make(root / "breaks.h", 22050, [(n, src / f"{k}.mp3") for n, k in zip(NAMES, KEYS)], "Breakage 16 breaks")
