#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Put Breakage's own front page into a site folder.

fm1-base's make_site.py builds the site (installer, manual, emulator, mirror) with a plain front page from
app/site/landing.md. This replaces that front page with app/site/index.html and its files (site.css, img/, audio/),
plus the Barlow Semi Condensed faces from base/assets/fonts, with {{VERSION}} filled in; and for the browser
emulator (app/web/emu/app.js) the demo break bank (banks/gen2.brkb) and the presets made for it (presets/: each
app/presets/*.json with a title and "bank": "gen2", and presets/index.json listing them).

    python3 tools/site_front.py OUT_DIR VERSION      # after base/tools/make_site.py ... OUT_DIR
    python3 tools/site_front.py /tmp/site-preview dev   # the front page alone, to look at
"""
import json
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SITE = ROOT / "app" / "site"
FONTS = ROOT / "base" / "assets" / "fonts"
FACES = ["BarlowSemiCondensed-Medium.ttf", "BarlowSemiCondensed-SemiBold.ttf", "BarlowSemiCondensed-Bold.ttf",
         "Barlow-OFL.txt"]


def presets(out):
    """the presets made for the demo bank, for the emulator's preset list (only "blob", "title", "persona" are read)"""
    found = []
    for p in sorted((ROOT / "app" / "presets").glob("*.json")):
        try:
            j = json.loads(p.read_text(encoding="utf-8"))
        except ValueError:
            continue
        if j.get("bank") != "gen2" or not j.get("title") or not isinstance(j.get("blob"), str):
            continue
        found.append((p, {"file": f"p{len(found) + 1:02d}.json", "title": j["title"]}))
    out.mkdir(parents=True, exist_ok=True)
    for p, e in found:      # published with the sound and its title only: no persona or file name (real names)
        j = json.loads(p.read_text(encoding="utf-8"))
        (out / e["file"]).write_text(json.dumps({"title": j["title"], "bank": "gen2", "blob": j["blob"]}, indent=1), encoding="utf-8")
    (out / "index.json").write_text(json.dumps([e for _, e in found], indent=1), encoding="utf-8")
    start = ROOT / "app" / "web" / "emu" / "initial.json"     # the emulator's starting patch (app.js initialPatch)
    if start.exists():
        shutil.copy(start, out / "initial.json")
    print(f"presets: {len(found)} in {out}")


def main(out, version):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    html = (SITE / "index.html").read_text(encoding="utf-8").replace("{{VERSION}}", version)
    if "{{" in html:
        raise SystemExit("index.html: a {{...}} left unfilled")
    (out / "index.html").write_text(html, encoding="utf-8")
    shutil.copy(SITE / "site.css", out / "site.css")
    for d in ("img", "video"):
        if (SITE / d).is_dir():
            shutil.copytree(SITE / d, out / d, dirs_exist_ok=True)
    (out / "banks").mkdir(exist_ok=True)          # the browser demo's break bank (app/web/emu/app.js)
    shutil.copy(ROOT / "work" / "gen2.brkb", out / "banks" / "gen2.brkb")
    presets(out / "presets")
    shutil.rmtree(out / "emu" / "o2", ignore_errors=True)   # the emulator build's object files, not for the site
    (out / "fonts").mkdir(exist_ok=True)
    for f in FACES:
        shutil.copy(FONTS / f, out / "fonts" / f)
    print(f"front page: {out}/index.html ({version})")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2])
