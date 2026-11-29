#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Put Breakage's own front page into a site folder.

fm1-base's make_site.py builds the site (installer, manual, emulator, mirror) with a plain front page from
app/site/landing.md. This replaces that front page with app/site/index.html and its files (img/, video/) and the
browser demo's break bank, with {{VERSION}} filled in.

    python3 tools/site_front.py OUT_DIR VERSION      # after base/tools/make_site.py ... OUT_DIR
    python3 tools/site_front.py /tmp/site-preview dev   # the front page alone, to look at
"""
import os
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SITE = ROOT / "app" / "site"
BANK = Path(os.environ.get("BREAKAGE_BANK", ROOT / "work" / "gen2.brkb"))


def main(out, version):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    html = (SITE / "index.html").read_text(encoding="utf-8").replace("{{VERSION}}", version)
    if "{{" in html:
        raise SystemExit("index.html: a {{...}} left unfilled")
    (out / "index.html").write_text(html, encoding="utf-8")
    for d in ("img", "video"):
        if (SITE / d).is_dir():
            shutil.copytree(SITE / d, out / d, dirs_exist_ok=True)
    (out / "banks").mkdir(exist_ok=True)          # the browser demo's break bank (app/web/emu/app.js)
    shutil.copy(BANK, out / "banks" / "gen2.brkb")    # kept out of git: work/gen2.brkb, or $BREAKAGE_BANK
    shutil.rmtree(out / "emu" / "o2", ignore_errors=True)   # the emulator build's object files, not for the site
    print(f"front page: {out}/index.html ({version})")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2])
