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
import re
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


# the base pages that get Breakage's look, and the nav link each one is
PAGES = {"install": "./", "manual": "manual/", "emu": "emu/", "mirror": None, "backup": None}   # the installer is part of Install, the front page


def nav_for(front, here):
    """the front page's nav bar for a page one folder down: links made relative, the wordmark a link home"""
    nav = re.search(r'<nav class="nav wrap".*?</nav>', front, re.S).group(0)
    nav = nav.replace("<h1>Breakage</h1>", '<a class="mark" href="">Breakage</a>')   # made ../ below
    nav = re.sub(r'href="(?!https?:|/|#)([^"]*)"', r'href="../\1"', nav)     # every relative link, one folder up
    nav = nav.replace(' aria-current="page"', "")          # the front page's own mark, then this page's
    if here:
        nav = nav.replace(f'href="../{here}"', f'href="../{here}" aria-current="page"')
    return nav


# Installing needs Web MIDI with SysEx: Safari has none, nor does any browser on iPhone or iPad. fm1-base says so only
# after its check, below the Install button; this says it first, at the top, in both of the page's languages.
NOMIDI = """<div class="nomidi" id="nomidi" role="alert" hidden>
    <p lang="en">This browser can't install Breakage: it has no Web MIDI. Open this page in Chrome or Edge on a computer
    (Mac, Windows or Linux). Safari can't, and no browser on iPhone or iPad can.
    You can still <a href="../emu/">play Breakage in this browser</a>.</p>
    <p lang="ja">このブラウザでは Breakage をインストールできません（Web MIDI がありません）。パソコン（Mac・Windows・Linux）の
    Chrome か Edge でこのページを開いてください。Safari と、iPhone・iPad のブラウザでは使えません。
    <a href="../emu/">このブラウザでも Breakage を演奏できます</a>。</p>
  </div>
  <script>if (!navigator.requestMIDIAccess) document.getElementById("nomidi").hidden = false;</script>"""

ISSUES = "https://github.com/tnn1t1s/breakage/issues/new"
REPORT_WHERE = f"""<div class="report-where">
    <p lang="en">Send it, or any other problem (an install that won't finish, a bug, a question), as an issue:
    <a href="{ISSUES}">report a problem on GitHub</a>.</p>
    <p lang="ja">クラッシュレポートやその他の問題（インストールが終わらない、バグ、質問）は
    <a href="{ISSUES}">GitHub の issue</a> で送ってください。</p>
  </div>"""


def bust(out):
    """Give the emulator's app.js an address that changes with its contents: browsers keep a module they have
    once loaded under the same address, so a changed app.js would otherwise not be seen."""
    import hashlib
    emu = Path(out) / "emu"
    js, page = emu / "app.js", emu / "index.html"
    if not js.exists():
        return
    h = hashlib.sha256(js.read_bytes()).hexdigest()[:10]
    html = page.read_text(encoding="utf-8")
    new, n = re.subn(r'import\("\./app\.js(\?h=[0-9a-f]+)?"\)', f'import("./app.js?h={h}")', html)
    if n != 1:
        raise SystemExit(f"{page}: expected one import of ./app.js, found {n}")
    page.write_text(new, encoding="utf-8")


def theme(out, front):
    """fm1-base's installer, guide, emulator, mirror and backup pages in Breakage's look: site.css and pages.css
    after their own styles, the nav bar first in the body, a class on the body for pages.css"""
    shutil.copy(SITE / "pages.css", out / "pages.css")
    done = []
    for name, link in PAGES.items():
        f = out / name / "index.html"
        if not f.exists():
            continue
        html = f.read_text(encoding="utf-8")
        if 'href="../pages.css"' in html:
            continue                                # already themed (site_front.py run twice)
        links = '<link rel="stylesheet" href="../site.css">\n<link rel="stylesheet" href="../pages.css">\n'
        html = html.replace("</head>", links + "</head>", 1)
        html, n = re.subn(r"<body([^>]*)>", lambda m: f'<body{m.group(1)} class="{name}">\n' + nav_for(front, link), html, count=1)
        if n != 1 or re.search(r"<body[^>]*class=[^>]*class=", html):
            raise SystemExit(f"{f}: no plain <body> to put the nav bar in")
        if name == "install":                       # its explanations are in the Guide (pages.css hides them here)
            warn = '<p data-t="warn">Do not unplug the USB cable while writing.</p>'
            if html.count(warn) != 1:
                raise SystemExit(f"{f}: the installer's warning line changed: put the Guide link elsewhere")
            html = html.replace(warn, warn + '\n  <p class="small guide-link">How it works, how to go back to the stock firmware, '
                                'and what to do if the FM-1 won\'t start: <a href="../manual/#install">Guide, Install</a>.</p>')
            lang = '<button type="button" class="lang" id="lang" lang="ja">'
            if html.count(lang) != 1:
                raise SystemExit(f"{f}: the installer's language button changed: put the browser notice elsewhere")
            html = html.replace(lang, NOMIDI + "\n  " + lang)
            report = '<textarea id="report" readonly hidden rows="14"></textarea>'
            if html.count(report) != 1:
                raise SystemExit(f"{f}: the installer's crash report box changed: put the report link elsewhere")
            html = html.replace(report, report + "\n  " + REPORT_WHERE)
        f.write_text(html, encoding="utf-8")
        done.append(name)
    print(f"themed: {', '.join(done) or 'none'}")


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
    theme(out, html)
    bust(out)
    print(f"front page: {out}/index.html ({version})")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2])
