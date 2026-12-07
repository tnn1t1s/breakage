#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Breakage FM-1 signal graph, read from the firmware source.

Reads app/app.c, app/app.h, app/web.c, app/fm1.toml, app/*_data.h, shared/*.c|h and shared/loomfx/* and
rebuilds, from the code itself, every audio, modulation, clock and control path: the five parts' voice chains,
their strips (mono or stereo), the send matrix, the three send FX and the SFX channel's own delay and
compressor, the master chain in its real order, which core runs what (and the fallbacks), the LFOs and their
targets, the cross-part links (pads harmonised to the bass line), both break readers, every knob on every
page, the buttons and encoders, presets and scenes, MIDI clock, SysEx and the USB bank upload.

Every node and edge carries the file:line it was found at. A path whose code can no longer be found is drawn
red and fails invariant I10, so the page cannot silently go stale. Invariants I1..I18 print as a report;
--strict exits 1 on any ERR.

Output: tools/signal_graph.html (one self-contained page; every path in it is relative to the repo).
"""
from __future__ import annotations

import argparse
import datetime
import json
import re
import subprocess
import sys
import urllib.request
from pathlib import Path

# ----------------------------------------------------------------------------------------------------------
# source access
# ----------------------------------------------------------------------------------------------------------


def strip_c(src: str) -> str:
    """Comments blanked to spaces (newlines kept), so offsets and line numbers match the original."""
    out = list(src)
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        if c == '"' or c == "'":
            q = c
            i += 1
            while i < n and src[i] != q:
                i += 2 if src[i] == "\\" else 1
            i += 1
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
        elif src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
        else:
            i += 1
    return "".join(out)


class Hit:
    def __init__(self, rel: str, line: int, m: re.Match):
        self.rel, self.line, self.m = rel, line, m

    @property
    def ref(self) -> str:
        return f"{self.rel}:{self.line}"

    def g(self, i=1):
        return self.m.group(i)


class Repo:
    def __init__(self, root: Path):
        self.root = root
        self._raw: dict[str, str] = {}
        self._code: dict[str, str] = {}
        self._nl: dict[str, list[int]] = {}

    def has(self, rel: str) -> bool:
        return (self.root / rel).is_file()

    def raw(self, rel: str) -> str:
        if rel not in self._raw:
            p = self.root / rel
            self._raw[rel] = p.read_text(encoding="utf-8", errors="replace") if p.is_file() else ""
        return self._raw[rel]

    def code(self, rel: str) -> str:
        if rel not in self._code:
            self._code[rel] = strip_c(self.raw(rel)) if rel.endswith((".c", ".h")) else self.raw(rel)
        return self._code[rel]

    def line(self, rel: str, pos: int) -> int:
        if rel not in self._nl:
            self._nl[rel] = [i for i, ch in enumerate(self.code(rel)) if ch == "\n"]
        nl = self._nl[rel]
        lo, hi = 0, len(nl)
        while lo < hi:
            mid = (lo + hi) // 2
            if nl[mid] < pos:
                lo = mid + 1
            else:
                hi = mid
        return lo + 1

    def find(self, rel: str, pat: str, span=None, flags=0) -> Hit | None:
        src = self.code(rel)
        a, b = span if span else (0, len(src))
        m = re.compile(pat, flags | re.MULTILINE).search(src, a, b)
        return Hit(rel, self.line(rel, m.start()), m) if m else None

    def findall(self, rel: str, pat: str, span=None, flags=0) -> list[Hit]:
        src = self.code(rel)
        a, b = span if span else (0, len(src))
        return [Hit(rel, self.line(rel, m.start()), m) for m in re.compile(pat, flags | re.MULTILINE).finditer(src, a, b)]

    def func(self, rel: str, name: str):
        """(start, end) of a function's body (inside its braces), or None."""
        src = self.code(rel)
        m = re.search(rf"^[A-Za-z_][^\n;=]*?\b{re.escape(name)}\s*\([^;{{]*\)\s*\{{", src, re.MULTILINE)
        if not m:
            return None
        return (m.end(), match_brace(src, m.end() - 1))

    def func_ref(self, rel: str, name: str) -> str | None:
        s = self.func(rel, name)
        return f"{rel}:{self.line(rel, s[0])}" if s else None


def match_brace(src: str, open_pos: int) -> int:
    """Index of the bracket closing the one at open_pos ({, ( or [)."""
    pairs = {"{": "}", "(": ")", "[": "]"}
    o = src[open_pos]
    c = pairs[o]
    depth, i, n = 0, open_pos, len(src)
    while i < n:
        ch = src[i]
        if ch == '"':
            i += 1
            while i < n and src[i] != '"':
                i += 2 if src[i] == "\\" else 1
        elif ch == o:
            depth += 1
        elif ch == c:
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return n


def split_top(s: str, sep: str = ",") -> list[str]:
    out, depth, cur, i = [], 0, [], 0
    while i < len(s):
        ch = s[i]
        if ch == '"':
            j = i + 1
            while j < len(s) and s[j] != '"':
                j += 2 if s[j] == "\\" else 1
            cur.append(s[i:j + 1])
            i = j + 1
            continue
        if ch in "([{":
            depth += 1
        elif ch in ")]}":
            depth -= 1
        if ch == sep and depth == 0:
            out.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
        i += 1
    if "".join(cur).strip():
        out.append("".join(cur).strip())
    return out


def str_list(text: str) -> list[str]:
    return re.findall(r'"((?:[^"\\]|\\.)*)"', text)


# ----------------------------------------------------------------------------------------------------------
# C facts: enums, arrays, macros, initialisers
# ----------------------------------------------------------------------------------------------------------


class CFacts:
    def __init__(self, repo: Repo, files: list[str]):
        self.repo = repo
        self.enum_val: dict[str, int] = {}
        self.enum_list: dict[str, list[str]] = {}   # first member -> members
        self.macros: dict[str, tuple[list[str], str]] = {}
        self.defines: dict[str, str] = {}
        for rel in files:
            src = repo.code(rel)
            for m in re.finditer(r"\benum\s*\{([^}]*)\}", src):
                prev, names = -1, []
                for item in split_top(m.group(1)):
                    if not item:
                        continue
                    if "=" in item:
                        nm, ex = [x.strip() for x in item.split("=", 1)]
                        v = self.eval(ex)
                        prev = v if v is not None else prev + 1
                    else:
                        nm = item.strip()
                        prev += 1
                    if re.match(r"^\w+$", nm):
                        self.enum_val[nm] = prev
                        names.append(nm)
                if names:
                    self.enum_list[names[0]] = names
            joined = src.replace("\\\n", " ")
            for m in re.finditer(r"^\s*#define\s+(\w+)\(([^)]*)\)\s+(.*)$", joined, re.MULTILINE):
                self.macros[m.group(1)] = ([a.strip() for a in m.group(2).split(",")], m.group(3))
            for m in re.finditer(r"^\s*#define\s+(\w+)\s+([^\n]+)$", joined, re.MULTILINE):
                self.defines.setdefault(m.group(1), m.group(2).strip())

    def eval(self, ex: str):
        ex = ex.strip()
        for _ in range(4):
            ex2 = re.sub(r"\b([A-Za-z_]\w*)\b",
                         lambda m: str(self.enum_val[m.group(1)]) if m.group(1) in self.enum_val
                         else (self.defines[m.group(1)] if m.group(1) in self.defines else m.group(1)), ex)
            if ex2 == ex:
                break
            ex = ex2
        ex = re.sub(r"(\d+)[uUlL]+\b", r"\1", ex)
        ex = re.sub(r"(\d+\.?\d*)f\b", r"\1", ex)
        if not re.match(r"^[\d\s+\-*/().<>&|^%~]+$", ex):
            return None
        try:
            v = eval(ex, {"__builtins__": {}})   # digits and operators only (checked above)
            return int(v) if isinstance(v, (int, float)) and float(v).is_integer() else v
        except Exception:
            return None

    def members(self, first: str) -> list[str]:
        return self.enum_list.get(first, [])

    def define(self, name: str):
        v = self.defines.get(name)
        if v is None:
            return None
        v = re.sub(r"/\*.*?\*/", "", v).strip()
        r = self.eval(v)
        return r if r is not None else v

    def expand_items(self, body: str) -> list[str]:
        """Top-level initialiser items of a brace body, macros expanded (K_LEVEL(...) -> {.name = ..})."""
        out = []
        for it in split_top(body):
            m = re.match(r"^(\w+)\s*\((.*)\)$", it, re.S)
            if m and m.group(1) in self.macros:
                params, mb = self.macros[m.group(1)]
                args = split_top(m.group(2))
                for p, a in zip(params, args):
                    mb = re.sub(rf"\b{re.escape(p)}\b", a, mb)
                out.extend(self.expand_items(mb))
            elif it:
                out.append(it)
        return out


def designated(item: str) -> dict[str, str]:
    item = item.strip()
    if item.startswith("{") and item.endswith("}"):
        item = item[1:-1]
    d = {}
    for part in split_top(item):
        m = re.match(r"^\.(\w+)\s*=\s*(.+)$", part, re.S)
        if m:
            d[m.group(1)] = re.sub(r"\s+", " ", m.group(2).strip())
    return d


def init_body(repo: Repo, rel: str, decl_pat: str) -> tuple[str, int] | None:
    """The text inside `decl = { ... }` and its line."""
    h = repo.find(rel, decl_pat + r"[^=;]*=\s*\{")
    if not h:
        return None
    src = repo.code(rel)
    o = h.m.end() - 1
    return src[o + 1:match_brace(src, o)], h.line


def num(s: str):
    try:
        return float(re.sub(r"[fuU]$", "", s.strip()))
    except Exception:
        return None


def fmt_num(v) -> str:
    if v is None:
        return "?"
    if isinstance(v, float) and v.is_integer():
        v = int(v)
    return str(v)


# ----------------------------------------------------------------------------------------------------------
# the analysis
# ----------------------------------------------------------------------------------------------------------

APP = "app/app.c"
APPH = "app/app.h"
WEB = "app/web.c"
TOML = "app/fm1.toml"
BRK = "shared/brk_dsp.c"
BRKH = "shared/brk_dsp.h"
BASS = "shared/bass.c"
STAB = "shared/stab.c"
JFX = "shared/jfx.c"
LOOM = "shared/loomfx/loomfx.c"
LOOMH = "shared/loomfx/loomfx.h"
MCLK = "shared/midiclock.c"
PLAT = "base/include/plat.h"

# which graph node each part's voice and strip is (the parts themselves come from the code's enum)
PART_VOICE = {"P_BREAK": "brk1_voice", "P_BRK2": "brk2_voice", "P_BASS": "bass_voice", "P_PADS": "pads_voice",
              "P_HITS": "sfx_voice"}
PART_STRIP = {"P_BREAK": "brk1_strip", "P_BRK2": "brk2_strip", "P_BASS": "bass_strip", "P_PADS": "pads_strip",
              "P_HITS": "sfx_chan"}
PART_METER = {"P_BREAK": "MT_BRK", "P_BRK2": "MT_BRK2", "P_BASS": "MT_BASS", "P_PADS": "MT_PADS", "P_HITS": "MT_HITS"}
PART_LABEL = {"P_BREAK": "Break 1", "P_BRK2": "Break 2", "P_BASS": "Bass", "P_PADS": "Pads", "P_HITS": "SFX"}
FX_NODE = {"FX_DLY": "fx_dly", "FX_REV": "fx_rev", "FX_MOD": "fx_mod", "FX_SDLY": "sfx_chan"}
MS_NODE = {"MS_EQ_LO": "m_eq", "MS_EQ_MID": "m_eq", "MS_EQ_HI": "m_eq", "MS_CTYPE": "m_color", "MS_CAMT": "m_color",
           "MS_CTONE": "m_color", "MS_CMIX": "m_color", "MS_PERC": "m_sum", "MS_MEL": "m_sum", "MS_COMP": "m_comp",
           "MS_PUMP": "m_sum", "MS_PUMP_BY": "m_sum", "MS_PUMP_REL": "m_sum", "MS_PUMP_ACC": "m_sum",
           "MS_LEVEL": "m_level"}
KC_NODE = {"KC_TEMPO": "clock", "KC_CLOCK": "clock", "KC_DLYTIME": "fx_dly", "KC_SDLYTIME": "sfx_chan",
           "KC_TAPE": "m_color", "KC_BPSTEP": "brk1_voice", "KC_BPBAR": "brk1_voice", "KC_FACTORY": "presets",
           "KC_CONFIRM": "presets", "KC_CPU": None, "KC_XRUNS": None}
# a knob's variable -> the node it sets (first match wins)
VAR_NODE = [
    (r"^(b1_hpf|b1_pan)$", "brk1_strip"), (r"^(l2_hpf|l2_pan)$", "brk2_strip"),
    (r"^(b1_\w+|xf_ms|nudge_ms|fit_slice|bars_i|bp_\w+)$", "brk1_voice"), (r"^l2_\w+$", "brk2_voice"),
    (r"^part\[(P_\w+)\]\.db$", "strip"), (r"^part\[P_\w+\]\.send\[FX_\w+\]$", "send_mat"),
    (r"^stab\.p\.", "pads_voice"), (r"^(sfx\.p\.\w+|sfx_pitch)$", "sfx_voice"),
    (r"^(sfx_comp\.\w+|sfx_dmix)$", "sfx_chan"), (r"^(glfo\.\w+(\[\d+\])?|lfo_\w+)$", "glfo"),
    (r"^dly_width$", "fx_dly"), (r"^slot_qi$", "presets"),
]
# view state the presets need not keep (focus, cursors, arming): not settings
UI_ONLY = {"act_k", "act_until", "ui_dirty", "fact_arm", "bp_cur", "bp_eb", "mix_win", "page", "sel_fine", "sel_used",
           "home_from", "map_up", "slot_cur", "slot_said", "msg_until", "pop_until", "bp_held", "shift_held"}


class Analysis:
    def __init__(self, repo: Repo):
        self.r = repo
        self.probes: list[dict] = []
        self.findings: list[dict] = []
        files = [APP, APPH, BRKH, "shared/bass.h", "shared/stab.h", "shared/jfx.h", LOOMH, PLAT, "app/stab_data.h"]
        self.cf = CFacts(repo, [f for f in files if repo.has(f)])
        self.render = repo.func(APP, "app_render")
        self.c1v = repo.func(APP, "c1_voices_job")
        self.c1lag = repo.func(APP, "c1_run_lag_fx")

    # a path the graph shows, and where the code says so
    def probe(self, pid: str, what: str, rel: str, pat: str, span=None, flags=0) -> Hit | None:
        h = self.r.find(rel, pat, span, flags)
        self.probes.append({"id": pid, "what": what, "file": rel, "ref": h.ref if h else None})
        return h

    def find(self, rel, pat, span=None, flags=0):
        return self.r.find(rel, pat, span, flags)

    def finding(self, sev: str, title: str, ref: str | None, text: str, kind: str):
        self.findings.append({"sev": sev, "title": title, "ref": ref, "text": text, "kind": kind})

    # ------------------------------------------------------------------------------------------------------
    def run(self) -> dict:
        r, cf = self.r, self.cf
        d: dict = {}
        d["parts"] = cf.members("P_BREAK")[:-1] if cf.members("P_BREAK") and cf.members("P_BREAK")[-1] == "NPART" else cf.members("P_BREAK")
        d["fx"] = [x for x in cf.members("FX_DLY") if x != "NFX"]
        mo = self.find(APP, r"MIX_ORD\[NPART\]\s*=\s*\{([^}]*)\}")
        d["mix_ord"] = [x.strip() for x in mo.g().split(",")] if mo else []
        d["nmix"] = cf.define("NMIX")
        self.parse_parts(d)
        self.parse_ui(d)
        self.parse_breaks(d)
        self.parse_engines(d)
        self.parse_fx_master(d)
        self.parse_cores(d)
        self.parse_clock_remote(d)
        self.parse_presets(d)
        self.scan_dead_code(d)
        g = self.build_graph(d)
        d["graph"] = g
        d["invariants"] = self.invariants(d, g)
        d["probes"] = self.probes
        d["findings"] = self.findings
        return d

    # ------------------------------------------------------------------------------------------------------
    def parse_parts(self, d):
        b = init_body(self.r, APP, r"static part_t part\[NPART\]")
        parts = []
        if b:
            for i, it in enumerate(split_top(b[0])):
                f = split_top(it.strip()[1:-1])
                sends = [x.strip() for x in f[3].strip("{} ").split(",")] if len(f) > 3 else []
                parts.append({"id": d["parts"][i] if i < len(d["parts"]) else f"#{i}", "db": f[2] if len(f) > 2 else "?",
                              "sends": sends})
        d["part_init"] = parts

    # ------------------------------------------------------------------------------------------------------
    def knob_from(self, it: str) -> dict:
        k = designated(it)
        kv = {"name": str_list(k.get("name", ""))[0] if str_list(k.get("name", "")) else None,
              "kind": k.get("kind", "KN_NONE"), "fmt": k.get("fmt", ""), "after": k.get("after", ""),
              "list": k.get("list"), "lo": k.get("lo"), "hi": k.get("hi"), "step": k.get("step"), "arg": k.get("arg"),
              "var": None}
        p = k.get("p", "")
        m = re.match(r"^VP\(\s*&?\s*(.+?)\s*\)$", p)
        if m:
            kv["var"] = re.sub(r"\s+", "", m.group(1))
        return kv

    def parse_ui(self, d):
        r, cf = self.r, self.cf
        pages = [p for p in cf.members("PG_MAIN") if p != "NPG"]
        d["pages"] = pages
        # page titles + section
        b = init_body(r, APP, r"static const struct \{ const char \*title; uint8_t sec; \} PAGE\[NPG\]")
        ptitle, psec = {}, {}
        if b:
            for m in re.finditer(r"\[(PG_\w+)\]\s*=\s*\{\s*\"([^\"]*)\"\s*,\s*(SC_\w+)\s*\}", b[0]):
                ptitle[m.group(1)], psec[m.group(1)] = m.group(2) or "HOME", m.group(3)
        d["page_title"], d["page_sec"] = ptitle, psec
        # sections
        secs = {}
        b = init_body(r, APP, r"static const sec_t SEC\[NSEC\]")
        if b:
            for m in re.finditer(r"\[(SC_\w+)\]\s*=\s*\{\s*(PG_\w+)\s*,\s*(\d+)\s*,\s*(\w+)\s*,\s*(SC_\w+)\s*,\s*\"([^\"]*)\"\s*,\s*\"([^\"]*)\"",
                                 b[0]):
                secs[m.group(1)] = {"first": m.group(2), "n": int(m.group(3)), "button": m.group(4), "next": m.group(5),
                                    "hint": m.group(6), "back": m.group(7), "line": b[1]}
        d["sections"] = secs
        for sc, s in secs.items():
            i0 = pages.index(s["first"]) if s["first"] in pages else 0
            s["pages"] = pages[i0:i0 + s["n"]]
        ring = self.find(APP, r"SEL_RING\[\d+\]\s*=\s*\{([^}]*)\}")
        d["sel_ring"] = [x.strip() for x in ring.g().split(",")] if ring else []
        d["sel_ring_ref"] = ring.ref if ring else None
        # the knob table
        kn = {}
        b = init_body(r, APP, r"static const knob_t KN\[NPG\]\[4\]")
        d["kn_ref"] = f"{APP}:{b[1]}" if b else None
        if b:
            for ent in split_top(b[0]):
                m = re.match(r"^\[(PG_\w+)\]\s*=\s*\{(.*)\}$", ent, re.S)
                if m:
                    kn[m.group(1)] = [self.knob_from(it) for it in cf.expand_items(m.group(2))]
        d["kn"] = kn
        mix = []
        b = init_body(r, APP, r"static const knob_t KN_MIX_TBL\[4\]\[NPART\]")
        if b:
            for row in split_top(b[0]):
                mix.append([self.knob_from(it) for it in cf.expand_items(row.strip()[1:-1])])
        d["kn_mix"] = mix
        lb = init_body(r, APP, r"static const knob_t KN_LFO_BREAK\[2\]")
        d["kn_lfo_break"] = [self.knob_from(it) for it in cf.expand_items(lb[0])] if lb else []
        mw = self.find(APP, r"mix_win \^= 1u")
        d["mix_win_max"] = 1 if mw else 0
        d["mix_win_ref"] = mw.ref if mw else None
        # what each knob is: its target(s), the node, whether the engine reads it
        d["knobs"] = []
        for pg in pages:
            for i, k in enumerate(kn.get(pg, [])):
                for t in self.resolve(d, k):
                    t.update({"page": pg, "k": i + 1})
                    d["knobs"].append(t)
        # the keys' owner per section, the MIX mutes, the buttons, the encoders
        kp = self.find(APP, r"static int key_part\(void\)[\s\S]*?return ([^;]+);")
        sec_part = {}
        if kp:
            for m in re.finditer(r"s == (SC_\w+) \? (P_\w+)", kp.g()):
                sec_part[m.group(1)] = m.group(2)
            dm = re.search(r": (P_\w+)\s*$", kp.g())
            d["key_default"] = dm.group(1) if dm else "P_BREAK"
        d["key_part"], d["key_part_ref"] = sec_part, kp.ref if kp else None
        mute = self.find(APP, r"part\[MIX_ORD\[k\]\]\.mute \^= 1u")
        d["mix_mute_ref"] = mute.ref if mute else None
        inp = r.func(APP, "input")
        btn = {}
        for h in r.findall(APP, r"(down|up) & \(1u << (B_\w+)\)", inp):
            btn.setdefault(h.g(2), h.ref)
        for h in r.findall(APP, r"\(bt >> (B_\w+)", inp):
            btn.setdefault(h.g(1), h.ref)
        for h in r.findall(APP, r"SEC\[ss\]\.button"):
            btn.setdefault("SEC[].button", h.ref)
        d["buttons"] = btn
        d["buttons_all"] = [b_ for b_ in cf.members("B_FX") if b_ != "NB"]
        enc = {}
        for h in r.findall(APP, r"plat_enc\((EN_\w+)\)"):
            enc.setdefault(h.g(1), h.ref)
        d["encoders"] = enc
        d["encoders_all"] = [e for e in cf.members("EN_SELECT") if e != "NE"]
        # PRESET's in-place targets
        pt = r.func(APP, "preset_turn")
        cov = []
        if pt:
            for h in r.findall(APP, r"if \((sc == SC_\w+[^)]*|page == PG_\w+(?: \|\| page == PG_\w+)*)\)\s*\{\s*([^;]+);", pt):
                cov.append({"cond": h.g(1), "act": h.g(2).strip(), "ref": h.ref})
        d["preset_turn"] = cov
        env = self.find(APP, r"static int env_page\(void\)[\s\S]*?return ([^;]+);")
        d["env_page"] = {m.group(1): m.group(2) for m in re.finditer(r"s == (SC_\w+) \? (PG_\w+)", env.g())} if env else {}
        d["env_ref"] = env.ref if env else None
        octp = self.find(APP, r"static int oct_part\(void\)[\s\S]*?return (s == [^;]+);")
        d["oct_part"] = {m.group(1): m.group(2) for m in re.finditer(r"s == (SC_\w+) \? (P_\w+)", octp.g())} if octp else {}
        d["oct_ref"] = octp.ref if octp else None

    def resolve(self, d, k: dict) -> list[dict]:
        """A knob's targets: what it writes, the node, whether something past the UI reads it."""
        kind, cf = k["kind"], self.cf
        outs = []
        if kind == "KN_MIX":
            row, col = divmod(int(cf.eval(k["arg"]) or 0), 4)
            for w in range(0, d.get("mix_win_max", 0) + 1):
                if row < len(d["kn_mix"]) and col + w < len(d["mix_ord"]):
                    p = d["mix_ord"][col + w]
                    pi = d["parts"].index(p) if p in d["parts"] else -1
                    t = d["kn_mix"][row][pi] if 0 <= pi < len(d["kn_mix"][row]) else None
                    if t:
                        o = self.resolve(d, t)
                        for x in o:
                            x["via"] = f"MIX window {w + 1}: strip {col + w + 1}"
                        outs += o
            return outs
        if kind == "KN_ROUTE":
            i = int(cf.eval(k["arg"]) or 0)
            bass1 = d["kn"].get("PG_BASS1", [])
            for when, t in (("ROUTE=BASS", bass1[i] if i < len(bass1) else None),
                            ("ROUTE=BRK 1/BRK 2/DRUMS", d["kn_lfo_break"][i] if i < len(d["kn_lfo_break"]) else None)):
                if t:
                    o = self.resolve(d, t)
                    for x in o:
                        x["via"] = when
                    outs += o
            return outs
        name = k["name"]
        t = {"name": name, "kind": kind, "target": "", "node": None, "read": None, "read_ref": None, "via": "",
             "range": "", "saved": None}
        lo, hi = k.get("lo"), k.get("hi")
        if k.get("list") and k["list"] != "0":
            lst = self.find(APP, rf"\b{re.escape(k['list'])}\[\d*\]\s*=\s*\{{([^}}]*)\}}")
            if not lst:
                lst = self.find(STAB, rf"\b{re.escape(k['list'])}\[[\w ]*\]\s*=\s*\{{([^}}]*)\}}") or \
                    self.find(JFX, rf"\b{re.escape(k['list'])}\[[\w ]*\]\s*=\s*\{{([^}}]*)\}}")
            t["range"] = " / ".join(str_list(lst.g())) if lst else k["list"]
        elif lo is not None or hi is not None:
            t["range"] = f"{fmt_num(cf.eval(lo) if lo else 0)} .. {fmt_num(cf.eval(hi) if hi else 0)}"
        if kind in ("KN_I32", "KN_U8", "KN_F") and k["var"]:
            v = k["var"]
            t["target"] = v
            for pat, node in VAR_NODE:
                m = re.match(pat, v)
                if m:
                    t["node"] = PART_STRIP.get(m.group(1)) if node == "strip" else node
                    break
            t["read"], t["read_ref"] = self.var_read(v)
        elif kind in ("KN_SNDF", "KN_SNDU8"):
            f = re.search(r"SNDOFF\((\w+)\)", k["arg"] or "")
            fld = f.group(1) if f else "?"
            t["target"], t["node"] = f"bass sound .{fld} (the line's sound)", "bass_voice"
            h = self.find(BASS, rf"(p|v->p)->{fld}\b|v->p\.{fld}\b|p->{fld}\b")
            t["read"], t["read_ref"] = bool(h), h.ref if h else None
        elif kind == "KN_MST":
            ms = (k["arg"] or "").strip()
            t["target"], t["node"] = f"master {ms}", MS_NODE.get(ms)
            h = self.find(LOOM, rf"pot\[{ms}\]|p == {ms}\b")
            t["read"], t["read_ref"] = bool(h), h.ref if h else None
        elif kind == "KN_FX":
            a = cf.eval(k["arg"] or "0") or 0
            slots = {v: k_ for k_, v in cf.enum_val.items() if k_.startswith("FX_") and k_ not in ("NFX", "NFXS")}
            sl = slots.get(a // 4, "?")
            t["target"], t["node"] = f"fx_kn[{sl}][{a % 4}] -> fx_set", FX_NODE.get(sl)
            if not name:
                t["name"] = f"(effect's knob {a % 4 + 1})"
            h = self.find(LOOM, r"f->knob\[i\] = knob\[i\]")
            t["read"], t["read_ref"] = bool(h), h.ref if h else None
        elif kind == "KN_CUSTOM":
            kc = (k["arg"] or "").strip()
            t["target"], t["node"] = f"kn_custom_turn {kc}", KC_NODE.get(kc)
            if kc in ("KC_CPU", "KC_XRUNS"):
                t["target"] = f"{kc} (a read-out: turning does nothing)"
                h = self.find(APP, rf"k->arg == {kc}\) return")
                t["read"], t["read_ref"] = True, h.ref if h else None
            else:
                h = self.find(APP, rf"c == {kc}\b")
                t["read"], t["read_ref"] = bool(h), h.ref if h else None
        elif kind == "KN_NONE":
            t["target"], t["read"] = "(no knob)", None
        outs.append(t)
        return outs

    def var_read(self, v: str):
        """Is a knob's variable read anywhere past the UI (the render, an engine, the main loop's logic)?"""
        r = self.r
        excl_fn = ["pre_take", "pre_put", "say_state", "app_expect", "kn_text", "box", "kn_get",
                   "oct_sign", "draw_home", "draw_page", "draw_map", "draw_slots"]
        src = r.code(APP)
        excl = []
        for fn in excl_fn:
            s = r.func(APP, fn)
            if s:
                excl.append(s)
        for m in re.finditer(r"^static void (draw_\w+|wave_peaks\w*)\(", src, re.MULTILINE):
            s = r.func(APP, m.group(1))
            if s:
                excl.append(s)
        for tbl in (r"static const knob_t KN\[NPG\]\[4\]", r"static const knob_t KN_MIX_TBL", r"static const knob_t KN_LFO_BREAK"):
            h = r.find(APP, tbl + r"[^=]*=\s*\{")
            if h:
                excl.append((h.m.start(), match_brace(src, h.m.end() - 1)))

        def outside(pos):
            return not any(a <= pos <= b for a, b in excl)
        m = re.match(r"^(stab|sfx)\.p\.(\w+)$", v)
        if m:   # a sound field: read by its engine
            rel = STAB if m.group(1) == "stab" else JFX
            h = self.find(rel, rf"p->{m.group(2)}\b")
            return bool(h), h.ref if h else None
        m = re.match(r"^sfx_comp\.(\w+)$", v)
        if m:
            h = self.find(JFX, rf"c->{m.group(1)}\b")
            return bool(h), h.ref if h else None
        m = re.match(r"^glfo\.(\w+)", v)
        if m:
            fld = m.group(1)
            for rel, pat in ((APP, rf"glfo\.{fld}\b"), (BASS, rf"p->{fld}\b")):
                for h in r.findall(rel, pat):
                    if rel != APP or (outside(h.m.start()) and not self.in_fn(h, ("lfo_preset", "lfo_start"))):
                        return True, h.ref
            return False, None
        m = re.match(r"^part\[(P_\w+)\]\.(db|send)", v)
        if m:
            p, fld = m.group(1), m.group(2)
            alias = {"P_BREAK": "BRK", "P_BRK2": "BRK2", "P_BASS": "BAS"}.get(p)
            pats = [rf"part\[{p}\]\.{fld}"] + ([rf"\b{alias}->{fld}"] if alias else [])
            if fld == "send":
                pats.append(r"part\[pp\]\.send\[k\]")
            for pat in pats:
                for h in r.findall(APP, pat, self.render):
                    return True, h.ref
            return False, None
        base = re.match(r"^(\w+)", v).group(1)
        for h in r.findall(APP, rf"\b{re.escape(base)}\b"):
            if not outside(h.m.start()):
                continue
            line = src[src.rfind("\n", 0, h.m.start()) + 1: src.find("\n", h.m.start())]
            if re.match(r"^static\b", line.strip()) and re.search(rf"\b{re.escape(base)}\b\s*(=|;|\[|,)", line) \
                    and "(" not in line.split(base)[0]:
                continue   # its declaration
            if re.search(rf"\b{re.escape(base)}\s*=[^=]", src[h.m.start():h.m.start() + len(base) + 3]):
                continue   # a write, not a read
            return True, h.ref
        return False, None

    def in_fn(self, h: Hit, names) -> bool:
        for n in names:
            s = self.r.func(h.rel, n)
            if s and s[0] <= h.m.start() <= s[1]:
                return True
        return False

    # ------------------------------------------------------------------------------------------------------
    def parse_breaks(self, d):
        r, R = self.r, self.render
        b1 = r.func(BRK, "brk_render_b1")
        b2 = r.func(BRK, "brk_render_b2")
        s9 = r.func(BRK, "brk_s9_set")
        info = {}
        h = self.probe("s9_dac", "S950 voice: 12-bit DAC (low 4 bits dropped), area-averaged hold", BRK, r"ulaw\[bget\(b, i\)\] & ~15")
        info["s9_bits"] = 16 - 4 if h else None
        h = self.probe("s9_lp", "S950 voice: 2-pole Butterworth low-pass tracking the playback rate", BRK,
                       r"fm_clampf\(([\d.]+)f \* rate_hz,\s*([\d.]+)f,\s*([\d.]+)f\)", s9)
        info["s9_fc"] = f"{h.g(1)} x rate ({h.g(2)}..{h.g(3)} Hz)" if h else None
        info["s9_ref"] = h.ref if h else None
        bq = r.find(BRK, r"n = 1\.0f / \(1\.0f \+ 1\.41421356f \* k \+ k2\)", s9)
        info["s9_order"] = "2-pole Butterworth (Q 0.707)" if bq else "low-pass"
        cub = r.find(BRK, r"c3 = 0\.5f \* \(y3 - y0\) \+ 1\.5f \* \(y1 - y2\)")
        info["clean"] = "4-point Catmull-Rom cubic" if cub else "interpolated"
        n_cub1 = len(r.findall(BRK, r"sample_at_fast\(", b1))
        n_lin2 = len(r.findall(BRK, r"sample_lin_fast\(", b2))
        n_cub2 = len(r.findall(BRK, r"sample_at_fast\(", b2))
        info["b2_interp"] = "linear (2-point)" if n_lin2 and not n_cub2 else ("cubic" if n_cub2 else "?")
        info["b2_interp_ref"] = (r.find(BRK, r"sample_lin_fast\(", b2).ref if n_lin2 else None)
        info["b1_clean_ref"] = r.find(BRK, r"sample_at_fast\(", b1).ref if n_cub1 else None
        info["b2_has_s9"] = bool(r.find(BRK, r"s9", b2))
        info["b2_has_lane"] = bool(r.find(BRK, r"bp_st|b1_ratio", b2))
        info["b1_lane"] = bool(r.find(BRK, r"b1_ratio\(c, bi, kk\)", b1))
        info["b1_tail"] = bool(r.find(BRK, r"if \(c->bp_tail\)", b1))
        h = self.find(APP, r"static volatile int8_t bp_st\[(\d+)\]\[(\d+)\]")
        info["lane_dims"] = f"{h.g(1)} bars x {h.g(2)} steps" if h else "?"
        info["lane_ref"] = h.ref if h else None
        h = self.find(APP, r"static uint32_t kslice\(uint32_t k\)")
        kv = self.find("app/break_vars.h", r"KORDER\[(\d+)\]\[(\d+)\]\[(\d+)\]")
        info["vars"] = f"{kv.g(2)} variations x {kv.g(3)} slices per break" if kv else "?"
        info["vars_ref"] = kv.ref if kv else None
        # the strips' order in the render
        stages1 = [
            ("reader + level/mute/rest gain", r"brk_render_b1\(&c1,"),
            ("HPF (k1flt, 2-pole)", r"brk_svf_hp\(&k1flt, rb_brk"),
            ("LFO low-pass (kflt)", r"brk_svf_lp\(&kflt, rb_brk"),
            ("send tap (mono)", r"rb_brk\[j\] \* sb_k"),
            ("constant-power PAN", r"rb_brk\[j\] \* b1_pl"),
        ]
        stages2 = [
            ("reader + level/mute/rest gain", r"brk_render_b2\(&c2,"),
            ("HPF (k2flt, 2-pole)", r"brk_svf_hp\(&k2flt, rb_brk2"),
            ("LFO low-pass (kflt2)", r"brk_svf_lp\(&kflt2, rb_brk2"),
            ("send tap (mono)", r"rb_brk2\[j\] \* sb2_k"),
            ("constant-power PAN", r"rb_brk2\[j\] \* b2_pl"),
        ]
        info["strip1"] = self.chain(APP, stages1, R, "brk1")
        info["strip2"] = self.chain(APP, stages2, R, "brk2")
        g1 = self.find(APP, r"b1_g_buf\[jj\] = ([^;]+);", R)
        g2 = self.find(APP, r"b2_g_buf\[jj\] = ([^;]+);", R)
        info["gain1"], info["gain2"] = (g1.g() if g1 else "?"), (g2.g() if g2 else "?")
        hp = self.find(APP, r"if \(b1_hpf > ([\d.]+)f", R)
        info["hpf_off"] = hp.g() if hp else "?"
        pan = self.find(APP, r"float b1_pl = fm_sin_turns\(0\.25f - p1a\) \* 1\.41421356f")
        info["pan_law"] = "sin/cos constant power, +3 dB at the sides (unity centre)" if pan else "?"
        d["brk"] = info
        # parity (I4)
        def has(v):
            return bool(self.find(APP, rf"\b{v}\b", R) or self.find(APP, rf"\b{v}\b"))
        b1 = {"hpf": has("b1_hpf"), "tight": has("b1_tight"), "pitch": has("b1_pitch"), "pan": has("b1_pan"),
              "bars": has("bars_i"), "xfade": has("xf_ms"), "fit": has("fit_slice"), "nudge": has("nudge_ms"),
              "s9": bool(self.find(APP, r"c1\.s9_on", R)), "lane": info["b1_lane"], "tail": info["b1_tail"]}
        b2_ = {"hpf": has("l2_hpf"), "tight": has("l2_tight"), "pitch": has("l2_pitch"), "pan": has("l2_pan"),
               "bars": has("l2_bars_i"), "xfade": has("l2_xf_ms"), "fit": has("l2_fit_slice"), "nudge": has("l2_nudge_ms"),
               "s9": info["b2_has_s9"], "lane": info["b2_has_lane"], "tail": False}
        oct1 = d["oct_part"].get("SC_BREAK") == "P_BREAK"
        oct2 = d["oct_part"].get("SC_LAYER") == "P_BRK2"
        b1["oct"], b2_["oct"] = oct1, oct2
        d["b1"], d["b2"] = b1, b2_

    def chain(self, rel, stages, span, pid, end_pos=False):
        """Stages found in the code, in the order they run (by position)."""
        out = []
        for name, pat in stages:
            h = self.probe(f"{pid}:{name}", f"{pid}: {name}", rel, pat, span)
            if h:
                out.append((h.m.end() if end_pos else h.m.start(), name, h.ref))
            else:
                out.append((10 ** 9, name + " (NOT FOUND)", None))
        out.sort()
        return [{"name": n, "ref": ref} for _, n, ref in out]

    # ------------------------------------------------------------------------------------------------------
    def parse_engines(self, d):
        r = self.r
        bs = r.func(BASS, "bass_sub")
        d["bass_chain"] = self.chain(BASS, [
            ("oscillators (sine / saw / square / fat stack / FM)", r"switch \(p->osc\)"),
            ("high-pass", r"hs1 = fm_flush\(hg \* hp \+ bp\)"),
            ("filter LP/BP (cut + env + own LFO, x global LFO)", r"fs1 = fm_flush\(fg \* hp \+ bp\)"),
            ("asymmetric drive", r"bass_tanhf\(dk \* x \+ dbias\)"),
            ("DC blocker", r"0\.9993f \* dcy1"),
            ("stereo side (> 140 Hz, FAT / FM only)", r"if \(do_fat_s\) \{\s*const float k140"),
            ("clean sine sub (mono)", r"x \+= sub \* fm_sin_turns\(sph\)"),
            ("amp envelope x level", r"env_g = env_tick\(&v->amp\) \* gain"),
        ], bs, "bass")
        h = self.find(BASS, r"cut = \(p->cut \+ fe \* p->eamt \+ bass_lfo\(v\)\) \* v->xmul", bs)
        d["bass_cut_ref"] = h.ref if h else None
        d["bass_stereo"] = {"fat": bool(self.find(BASS, r"do_fat_s = \(out_r != 0 && \(p->osc == BASS_FATSAW", bs)),
                            "fm": bool(self.find(BASS, r"do_fm_s = \(out_r != 0 && \(p->osc == BASS_FMSINE", bs))}
        snd = self.find("app/bass_data.h", r"BASS_SOUND_NAME\[BASS_SOUNDS\] = \{([^}]*)\}")
        d["bass_sounds"] = str_list(snd.g()) if snd else []
        ln = self.find("app/bass_data.h", r"BASS_LINE_NAME\[BASS_LINES\] = \{([^}]*)\}")
        d["bass_lines"] = str_list(ln.g()) if ln else []
        st = r.func(STAB, "stab_block_stereo")
        d["pads_chain"] = self.chain(STAB, [
            ("2 osc per note (low + sub, high hard-synced), per-note pan", r"st_note(_sync)?\(t, xl, xr"),
            ("per-chord stereo low-pass + env + LFO", r"cut = p->cut \* fm_exp2f\(p->env"),
            ("peak-linked limiter", r"g1 = v->lim > ST_LIM"),
            ("noise-moved notch", r"mix_l\[j\] = lp \+ hp"),
            ("~325 Hz high-pass", r"stab_hpf\(&v->dc, yl\)"),
            ("drive", r"stab_tanhf\(dk \* stab_hpf\(&v->dc, yl\)\) \* dnorm"),
            ("stereo ensemble (cross-fed)", r"yl = \(0\.82f \* yl \+ 0\.24f \* wr\)"),
            ("air shelf", r"v->air_l = fm_flush"),
            ("2x linear upsample to 44.1 kHz", r"out_l\[o \+ 2u \* j\] = 0\.5f \* \(v->hl \+ yl\)"),
        ], st, "pads", end_pos=True)
        h = self.find(APP, r"static const char \*const STAB_SOUND_NAME\[STAB_SOUNDS\] = \{([^}]*)\}") or \
            self.find("app/stab_data.h", r"STAB_SOUND_NAME\[STAB_SOUNDS\] = \{([^}]*)\}")
        d["pad_sounds"] = str_list(h.g()) if h else []
        d["stab_slots"] = self.cf.define("STAB_SLOTS")
        d["stab_maxn"] = self.cf.define("STAB_MAXN")
        jb = r.func(JFX, "jfx_block")
        d["sfx_chain"] = self.chain(JFX, [
            ("oscillator tri .. saw .. pulse (pitch: sweep + LFO)", r"if \(!has_pulse\)"),
            ("tape hiss + vinyl crackle", r"y = x \* og \+ \(lp1 - hp1\) \* nz22"),
            ("low-pass (follows sweep, own env)", r"fs1 = fm_flush\(fg \* hp \+ bp\)"),
            ("amp envelope x velocity", r"y = lp \* amp \* vel"),
            ("two-stage tube drive", r"y = jfx_tanhf\(k \* \(y \+ 0\.08f\)\) - kb"),
            ("tilt EQ", r"tl \+= \(y - tl\) \* 0\.23f"),
            ("2x linear upsample", r"out\[o \+ 2u \* j\] = 0\.5f \* \(hl \+ y\)"),
        ], jb, "sfx")
        h = self.find(JFX, r"pitch = sw \+ p->depth \* v->lsm", jb)
        d["sfx_lfo_ref"] = h.ref if h else None
        h = self.find("app/sfx_data.h", r"SFX_NAME\[SFX_N\] = \{([^}]*)\}")
        d["sfx_names"] = str_list(h.g()) if h else []
        h = self.find(JFX, r"JFX_VAR_NAME\[JFX_NVARS\] = \{([^}]*)\}")
        d["sfx_vars"] = str_list(h.g()) if h else []

    # ------------------------------------------------------------------------------------------------------
    def parse_fx_master(self, d):
        r = self.r
        h = self.find(LOOM, r"FXT_NAME\[NFXT\] = \{([^}]*)\}")
        fxt = str_list(h.g()) if h else []
        h = self.find(LOOM, r"RV_NAME\[NRV\] = \{([^}]*)\}")
        rv = str_list(h.g()) if h else []
        d["fxt_names"], d["rv_names"] = fxt, rv
        picks = fxt[:4] + rv
        d["fx_picks"] = picks
        h = self.find(APP, r"fx_pick\[NFXS\] = \{([^}]*)\}")
        dflt = []
        if h:
            for x in h.g().split(","):
                v = self.cf.eval(x)
                dflt.append(picks[v] if isinstance(v, int) and v < len(picks) else x.strip())
        d["fx_default"] = dflt
        h = self.find(APP, r"MOD_PICK\[\d+\] = \{([^}]*)\}")
        d["mod_picks"] = [fxt[self.cf.eval(x) or 0] for x in h.g().split(",")] if h else []
        lag = self.find(LOOM, r"int fx_lags\(const fxslot_t \*f\) \{ return ([^;]+); \}")
        lt = re.findall(r"FXT_\w+", lag.g()) if lag else []
        d["lag_types"] = [fxt[self.cf.enum_val[x]] for x in lt if x in self.cf.enum_val and self.cf.enum_val[x] < len(fxt)]
        d["lag_ref"] = lag.ref if lag else None
        h = self.find(LOOM, r"FXT_KNOB\[NFXT\]\[4\] = \{(.*?)\};", flags=re.S)
        kn = str_list(h.g()) if h else []
        d["fx_knobs"] = {fxt[i]: kn[i * 4:i * 4 + 4] for i in range(len(fxt)) if len(kn) >= i * 4 + 4}
        h = self.find(LOOM, r"MC_NAME\[NMC\] = \{([^}]*)\}")
        d["mc_names"] = str_list(h.g()) if h else []
        # the master's stage order
        mp = r.func(LOOM, "master_process")
        d["master_chain"] = self.chain(LOOM, [
            ("group sum + PUMP (melodic group ducked)", r"pp = mel_only \? gp : gp \* pg"),
            ("3-band EQ", r"biq_block\(&m->eq\[b\]"),
            ("color: tape / sampler", r"color_block\(m, mel_l, mel_r, n\)"),
            ("compressor", r"if \(comp_on && STAGE\(3\)\)"),
            ("level (drive into limiter)", r"s \*= lev;"),
            ("look-ahead limiter + soft ceiling", r"out_l\[i\] = soft_ceiling\(d \* gain\)"),
        ], mp, "master")
        eq = r.func(LOOM, "eq_coefs")
        fr = [self.find(LOOM, rf"biq_(?:shelf|peak)\(&m->eq\[{i}\], ([\d.]+)f", eq) for i in range(3)]
        d["eq_freqs"] = [fmt_num(num(x.g())) for x in fr if x]
        cc = r.func(LOOM, "comp_coefs")
        h = self.find(LOOM, r"thr = (-[\d.]+)f - ([\d.]+)f \* x", cc)
        d["comp_thr"] = f"{fmt_num(num(h.g(1)))} .. {fmt_num(num(h.g(1)) - num(h.g(2)))} dB" if h else "?"
        h = self.find(LOOM, r"static const float R\[\d\] = \{([^}]*)\}", cc)
        d["comp_ratios"] = ", ".join(fmt_num(num(x)) for x in h.g().split(",")[1:]) if h else "?"
        h = self.find(LOOM, r"pump_db = ([\d.]+)f \*", cc)
        d["pump_depth"] = h.g() if h else "?"
        h = self.find(LOOM, r"w = env > ([\d.]+)f \? ")
        d["lim_ceiling"] = h.g() if h else "?"
        d["lim_la"] = self.cf.define("MST_LA") or self.find(LOOM, r"#define MST_LA (\d+)") and self.find(LOOM, r"#define MST_LA (\d+)").g()
        h = self.find(LOOM, r"#define MST_LA (\d+)")
        d["lim_la"] = h.g() if h else "?"
        h = self.find(LOOM, r"pump_db \* \(0\.5f|m->duck_mel = \(uint8_t\)\(kit != 0\)")
        d["duck_ref"] = h.ref if h else None

    # ------------------------------------------------------------------------------------------------------
    def parse_cores(self, d):
        r, R, V = self.r, self.render, self.c1v
        d["c1_calls"] = []
        for pat, what in ((r"stab_block_stereo\(", "pads voice"), (r"jfx_block\(", "SFX voice"),
                          (r"fx_process\(fxslot_at\(FX_SDLY\)", "SFX delay (FX_SDLY)"),
                          (r"c1_run_lag_fx\(", "lag FX of sub-block 0")):
            h = self.r.find(APP, pat, V)
            if h:
                d["c1_calls"].append({"what": what, "ref": h.ref})
        h = self.r.find(APP, r"fx_process_lag\(fxslot_at\(k\)", self.c1lag)
        d["c1_lag_ref"] = h.ref if h else None
        d["dispatch"] = [{"fn": h.g(1), "ref": h.ref} for h in r.findall(APP, r"plat_cpu2_run\((\w+),", R)]
        fb = [{"fn": h.g(1), "ref": h.ref} for h in r.findall(APP, r"if \(plat_cpu2_wait\(\) < 0\)\s*(\w+)\(", R)]
        fb += [{"fn": h.g(1), "ref": h.ref} for h in r.findall(APP, r"if \(!(?:c2_voices|fx_inflight)\)\s*\{?\s*(\w+)\(", R)]
        d["fallbacks"] = fb
        h = self.find(APP, r"use_c2 = plat_cpu2_on\(\) && n == APP_BLOCK", R)
        d["use_c2_ref"] = h.ref if h else None
        h = self.find(APP, r"c1_fjob\.lag_on\[k\] = \(uint8_t\)\(use_c2 && fx_lags", R)
        d["lag_on_ref"] = h.ref if h else None
        toml = self.r.raw(TOML)
        d["toml"] = {k: (re.search(rf"^{k}\s*=\s*(.+)$", toml, re.M).group(1).strip()
                         if re.search(rf"^{k}\s*=", toml, re.M) else None) for k in ("cpu2", "cpu2_fallback", "o2", "name")}
        d["o2_files"] = [m.group(1) for m in re.finditer(r'#include "([^"]+)"', self.r.code("app/dsp_o2.c"))]

    # ------------------------------------------------------------------------------------------------------
    def parse_clock_remote(self, d):
        r = self.r
        sts = {"F8": "clock", "FA": "Start", "FC": "Stop", "FB": "Continue"}
        d["clock_in"] = [f"{k} {v}" for k, v in sts.items() if self.find(MCLK, rf"st == 0x{k}u")]
        h = self.find(MCLK, r"now - mc_last_t > (\d+)u \* MC_TPU")
        d["clock_timeout_ms"] = int(h.g()) // 1000 if h else None
        h = self.find(APP, r"int_bpm = clamp\(b, (\d+), (\d+)\)")
        d["int_bpm_range"] = f"{h.g(1)}..{h.g(2)}" if h else "?"
        out = [h.ref for rel in (APP, MCLK) for h in r.findall(rel, r"plat_midi_(?:out|send|tx)\w*\(")]
        d["clock_out"] = out
        # SysEx
        sx = r.func(APP, "app_sysex")
        cmds = []
        for h in r.findall(APP, r"p\[2\] == 0x([0-9A-Fa-f]{2})(?: && n > (\d+)u)?\)\s*\{?\s*([^;]+);", sx):
            cmds.append({"code": "0x" + h.g(1).upper(), "min": h.g(2), "act": re.sub(r"\s+", " ", h.g(3).strip()), "ref": h.ref})
        d["sysex"] = cmds
        ra = r.func(APP, "remote_apply")
        sub = []
        for h in r.findall(APP, r"w == (\d)u(?: && ([^)]*))?\)\s*\{?\s*([^;]+);", ra):
            if h.g(3).strip().startswith("if ("):
                continue
            sub.append({"w": h.g(1), "guard": h.g(2) or "", "act": re.sub(r"\s+", " ", h.g(3).strip()), "ref": h.ref})
        for h in r.findall(APP, r"if \(a == (\d)u(?: && [^)]*)?\) ([^;]+);", ra):
            sub.append({"w": "4", "guard": f"a == {h.g(1)}", "act": h.g(2).strip(), "ref": h.ref})
        d["sysex55"] = sub
        h = self.find(APP, r"lfo_to = \(uint8_t\)clamp\(\(int32_t\)v, 0, (\d)\)", ra)
        d["sysex_lfo_max"] = int(h.g()) if h else None
        ks = r.func(APP, "knob_set")
        d["sysex51"] = [{"k": h.g(1), "var": h.g(2), "ref": h.ref} for h in r.findall(APP, r"k == (\d)u\) (\w+) =", ks)]
        # the USB bank upload and the browser's
        uc = r.func(APP, "app_usb_cmd")
        h = self.find(APP, r"#define BRKB_CMD\s+0x([0-9A-Fa-f]+)u")
        d["usb_cmd"] = "0x" + h.g().upper() if h else "?"
        steps = []
        for pat, what in ((r"if \(mc_running\(\)\)", "stops the internal clock (refuses while a DAW plays)"),
                          (r"brkb_hdr_valid\(&hdr\)", "header checked (magic, 16 slots, CRC)"),
                          (r"brkb = 0;", "old bank dropped first"),
                          (r"plat_data_erase\(sec\)", "flash erased + written in 4 KB sectors"),
                          (r"~data_crc != hdr\.data_crc", "data CRC + file CRC checked"),
                          (r"plat_data_write\(BRKB_HDR_SEC", "header written last (atomic commit)"),
                          (r"choose\(\(uint32_t\)cur\)", "playing breaks decoded again from the new bank")):
            hh = r.find(APP, pat, uc)
            steps.append({"what": what, "ref": hh.ref if hh else None})
        d["usb_steps"] = steps
        regions = []
        for m in re.finditer(r"Data ([A-C]):\s*(0x[0-9A-Fa-f]+)\.\.(0x[0-9A-Fa-f]+)", r.raw(APP)):
            regions.append(f"{m.group(1)} {m.group(2)}..{m.group(3)}")
        d["bank_regions"] = regions
        h = self.find(APP, r"#define BRKB_HDR_SEC\s+(0x[0-9A-Fa-f]+)u")
        d["bank_hdr"] = h.g() if h else "?"
        d["bank_max"] = self.cf.eval("BRKB_MAX_DATA") if "BRKB_MAX_DATA" in self.cf.defines else None
        h = r.func(WEB, "web_bank_load") if r.has(WEB) else None
        d["web_ref"] = f"{WEB}:{r.line(WEB, h[0])}" if h else None

    # ------------------------------------------------------------------------------------------------------
    def parse_presets(self, d):
        r = self.r
        pg = [x for x in self.cf.members("PG_BPM")]
        pt = r.func(APP, "pre_take")
        pp = r.func(APP, "pre_put")
        rows = []
        for f in pg:
            w = r.find(APP, rf"\b{f}\b", pt)
            rd = r.find(APP, rf"f == {f}\b", pp)
            rows.append({"field": f, "saved": w.ref if w else None, "loaded": rd.ref if rd else None})
        d["preset_fields"] = rows
        d["preset_blocks"] = [x for x in self.cf.members("PB_GLOBAL")]
        h = self.find(APP, r"#define NSLOT (\d+)")
        d["nslot"] = int(h.g()) if h else None
        h = self.find(APP, r"SLOTQ_S\[3\] = \{([^}]*)\}")
        d["slot_q"] = str_list(h.g()) if h else []
        h = self.find(APP, r"now - t_stop < (\d+)u")
        d["autosave_ms"] = int(h.g()) if h else None
        # UI-writable state the presets do not keep
        gl = set(m.group(1) for m in re.finditer(r"^static (?:volatile )?(?:const )?[\w ]+?\b(\w+)\s*(?:\[[^\]]*\])*\s*(?:=|;|,)",
                                                    r.code(APP), re.MULTILINE))
        miss = {}
        for fn in ("preset_turn", "oct_move", "kn_custom_turn", "remote_apply", "row_process", "input"):
            s = r.func(APP, fn)
            if not s:
                continue
            for h in r.findall(APP, r"\b([a-z_]\w*)(\[[^\]]*\])?(\.\w+)?\s*(?:=|\^=|\|=)(?!=)", s):
                v = h.g(1)
                if v not in gl or v in UI_ONLY or v.startswith(("remote_", "row_", "led_", "keys_", "save_")):
                    continue
                if "_for_" in v or (h.g(3) and v in ("bass", "stab", "sfx")):
                    continue   # a render cache, or engine state derived from a setting
                if not r.find(APP, rf"\b{v}\b", pt):
                    miss.setdefault(v, h.ref)
        d["unsaved_state"] = [{"var": k, "ref": v} for k, v in miss.items()]
        for k in d["knobs"]:
            v = k.get("target", "")
            base = re.match(r"^(\w+)", v).group(1) if re.match(r"^\w+", v) else ""
            if k["kind"] in ("KN_SNDF", "KN_SNDU8"):
                k["saved"] = bool(r.find(APP, r"rec_struct\(b, PB_BASS", pt))
            elif base in ("stab", "sfx") and "." in v:
                k["saved"] = bool(r.find(APP, rf"rec_struct\(b, PB_{'PAD' if base == 'stab' else 'SFX'}", pt))
            elif base == "glfo":
                k["saved"] = bool(r.find(APP, r"rec_struct\(b, PB_LFO", pt))
            elif base == "part":
                k["saved"] = bool(r.find(APP, r"PP_DB|PP_SEND", pt))
            elif k["kind"] == "KN_MST":
                k["saved"] = bool(r.find(APP, r"master_get\(MST, k\)", pt))
            elif k["kind"] == "KN_FX":
                k["saved"] = bool(r.find(APP, r"fx_kn\[k\]", pt))
            elif k["kind"] == "KN_CUSTOM":
                k["saved"] = None
            elif base:
                k["saved"] = bool(r.find(APP, rf"\b{base}\b", pt))

    # ------------------------------------------------------------------------------------------------------
    def scan_dead_code(self, d):
        r = self.r
        src = r.code(APP) + "\n" + (r.code(WEB) if r.has(WEB) else "")
        dead = []
        for m in re.finditer(r"^static (?:inline )?[\w \*]+?\b(\w+)\(([^;{)]*)\)\s*\{", r.code(APP), re.MULTILINE):
            name = m.group(1)
            if len(re.findall(rf"\b{name}\b", src)) <= 1:
                dead.append({"fn": name, "ref": f"{APP}:{r.line(APP, m.start())}"})
        d["dead_fns"] = dead
        for x in dead:
            self.finding("warn", f"{x['fn']}() is never called", x["ref"], "A static function with no caller: dead code.",
                         "dead path")
        # a branch that can never run: the same `if (cond) return` twice in one chain
        dup = []
        for m in re.finditer(r"^static [^\n;]*\(([^;{)]*)\)\s*\{", r.code(APP), re.MULTILINE):
            o = m.end() - 1
            body = r.code(APP)[o:match_brace(r.code(APP), o)]
            seen = {}
            for c in re.finditer(r"if \(([^()]*(?:\([^()]*\))?[^()]*)\) return\b", body):
                key = re.sub(r"\s+", " ", c.group(1))
                if key in seen:
                    dup.append({"cond": key, "ref": f"{APP}:{r.line(APP, o + c.start())}", "first": seen[key]})
                else:
                    seen[key] = f"{APP}:{r.line(APP, o + c.start())}"
        d["dup_branches"] = dup
        for x in dup:
            self.finding("warn", f"Unreachable branch: if ({x['cond']}) return", x["ref"],
                         f"The same test already returned at {x['first']}, so this line never runs.", "dead path")
        # bank header fields only ever validated
        hv = r.func(APP, "brkb_hdr_valid")
        b = init_body(r, APP, r"typedef struct \{\s*uint32_t magic;") if False else None
        fields = re.findall(r"uint32_t (\w+);", (r.find(APP, r"typedef struct \{\s*uint32_t magic;([\s\S]*?)\} brkb_hdr_t;") or
                                                  type("x", (), {"g": lambda s, i=1: ""})()).g())
        unused = []
        for f in ["magic"] + fields:
            uses = [h for h in r.findall(APP, rf"(?:brkb->|hdr\.|h->|tmp\.){f}\b") if not (hv and hv[0] <= h.m.start() <= hv[1])]
            uses = [h for h in uses if not self.in_fn(h, ("app_usb_cmd", "brkb_hdr_crc"))]
            if f not in ("hdr_crc", "data_crc", "data_bytes", "count", "version", "magic") and not uses:
                hh = r.find(APP, rf"h->{f}\b", hv)
                unused.append({"field": f, "ref": hh.ref if hh else None})
        d["bank_unused"] = unused

    # ------------------------------------------------------------------------------------------------------
    def build_graph(self, d) -> dict:
        r, R, V = self.r, self.render, self.c1v
        P = self.probe
        nodes, edges = {}, []

        def node(nid, col, title, lines, color, refs=(), detail="", core=None, kind="audio"):
            nodes[nid] = {"id": nid, "col": col, "title": title, "lines": [x for x in lines if x], "color": color,
                          "refs": [x for x in refs if x], "detail": detail, "core": core, "kind": kind}

        def edge(a, b, layer, label="", stereo=None, hit=None, note="", ref=None, pid=None, what=None, color=None):
            ok = hit is not None if pid is None else hit is not None
            edges.append({"from": a, "to": b, "layer": layer, "label": label, "stereo": stereo,
                          "ref": (hit.ref if hit else ref), "found": ok or ref is not None, "note": note, "color": color})

        def pr(pid, what, pat, span=None, rel=APP, flags=0):
            return P(pid, what, rel, pat, span, flags)

        brk, cf = d["brk"], self.cf
        C_B1, C_B2, C_BS, C_SFX, C_PAD = "#38bdf8", "#facc15", "#fb923c", "#f472b6", "#c4b5fd"
        C_FX, C_M, C_CLK, C_LFO, C_UI = "#2dd4bf", "#4ade80", "#cbd5e1", "#e879f9", "#fbbf24"

        # ---- sources
        node("clock", 0, "MIDI clock + internal clock",
             [f"In: {', '.join(d['clock_in'])} (24 PPQN)",
              f"No clock for {d['clock_timeout_ms']} ms: stop" if d["clock_timeout_ms"] else "",
              f"Internal {d['int_bpm_range']} BPM (GLO K1 CLOCK: INT / SYNC)",
              "Out: none (sends no clock)" if not d["clock_out"] else f"Out: {len(d['clock_out'])} sends",
              "Every sample: tick + fraction since bar 1"],
             C_CLK, [r.func_ref(MCLK, "mc_midi"), r.func_ref(MCLK, "mc_advance")], kind="mod",
             detail="The shared midiclock follows USB MIDI clock (or runs its own); app_render asks it each sample "
                    "where in the bar it is, so the breaks cannot drift from the clock.")
        node("sysex", 0, "SysEx remote (F0 7D 57 ..)",
             [" ".join(x["code"] for x in d["sysex"]), "0x55: sends, FX picks + knobs, master, LFO",
              "Answers as text lines (0x10 / 0x11)"],
             C_UI, [r.func_ref(APP, "app_sysex")], kind="ctl",
             detail="Commands from tools/breakage_ctl.py and breakage_preset.py (see the Remote tab).")
        node("usb_bank", 0, f"USB bank upload (cmd {d['usb_cmd']})",
             ["16-break .brkb file from the Mac", "CRC checked, header written last",
              "Browser emulator: web_bank_load" if d["web_ref"] else ""],
             C_B1, [r.func_ref(APP, "app_usb_cmd"), d["web_ref"]], kind="ctl",
             detail="tools/breakage_bank.py streams the bank; app_usb_cmd erases and writes flash, then re-decodes.")
        node("flash_bank", 0, "Flash break bank (BRKB)",
             [f"16 slots, IMA-ADPCM, header {d['bank_hdr']}", "Regions " + ", ".join(d["bank_regions"]),
              "No bank: breaks.h built in, else synth kit"],
             C_B1, [r.func_ref(APP, "brkb_decode_flash"), r.func_ref(APP, "decode")],
             detail="Kept outside the firmware so uploads survive updates. decode() falls back to compiled-in "
                    "breaks.h, else a procedural jungle kit.")
        bk = cf.define("BK_MAX")
        node("ram_pool", 0, "3 mu-law RAM buffers",
             [f"{bk} bytes each: Break 1, Break 2, staging", "Main loop decodes the next break ahead",
              "Swapped at the bar line (glitch-free)"],
             C_B1, [r.find(APP, r"static const brkbuf_t BBUF\[3\]").ref if r.find(APP, r"static const brkbuf_t BBUF\[3\]") else None,
                    r.func_ref(APP, "brk_ahead")])
        node("presets", 0, "Settings + 8 scenes (BRG1)",
             [f"Saved to flash {d['autosave_ms']} ms after stop" if d["autosave_ms"] else "",
              f"{d['nslot']} scene slots: SAVE page, loads at " + " / ".join(d["slot_q"]),
              "HOME held at power-on: factory", "Mac: 0x5A pull, 0x5B/0x5C push"],
             C_UI, [r.func_ref(APP, "pre_take"), r.func_ref(APP, "pre_put"), r.func_ref(APP, "slot_poll")], kind="ctl")
        routes = str_list((self.find(APP, r"ROUTE_S\[\d+\] = \{([^}]*)\}") or type("x", (), {"g": lambda s, i=1: ""})()).g())
        d["lfo_routes"] = routes
        npre = len(re.findall(r'\{"[^"]+", \{BASS_', (self.find(APP, r"LFO_PRE\[\d+\] = \{([\s\S]*?)\};") or
                                                     type("x", (), {"g": lambda s, i=1: ""})()).g()))
        node("glfo", 0, "Global LFO (3-stage threecycle)",
             [f"ROUTE: {' | '.join(routes)}", "Each stage: RATE, SHAPE, LENGTH (16ths), SPAN",
              f"DEPTH 0..6 oct (0 = off), {npre} presets (PRESET)", "Clock-locked, k-rate every 16 samples"],
             C_LFO, [r.find(APP, r"global LFO at 16-sample").ref if r.find(APP, r"global LFO at 16-sample") else None,
                     r.func_ref(APP, "lfo_preset")], kind="mod", core="CPU0")

        # ---- voices
        b1 = d["b1"]
        node("brk1_voice", 1, "Break 1 reader",
             [f"MODE S950: {brk['s9_bits']}-bit DAC, {brk['s9_order']} at {brk['s9_fc']}" if brk["s9_fc"] else "MODE S950",
              f"MODE CLEAN: {brk['clean']}",
              "FIT VARI (varispeed) / SLICE (16 slices)", "BARS 1/2, 1, 2 | NUDGE | XFADE | TIGHT gate",
              f"PITCH lane {brk['lane_dims']} + bar + whole PITCH" if brk["b1_lane"] else "",
              "TAIL CUT / RUN (raised slice reads on)" if brk["b1_tail"] else "",
              brk["vars"]],
             C_B1, [r.func_ref(BRK, "brk_render_b1"), brk["s9_ref"], brk["lane_ref"]], core="CPU0",
             detail="shared/brk_dsp.c, compiled at -O2. Plays the break so a bar of clock is one pass of it.")
        node("brk2_voice", 1, "Break 2 reader",
             [f"Interpolation: {brk['b2_interp']} only", "No S950, no pitch lane, no TAIL" if not (brk["b2_has_s9"] or brk["b2_has_lane"]) else "",
              "Own FIT, BARS, NUDGE, XFADE, TIGHT", "Whole PITCH -12..+12 + OCT", "Shares the variations table"],
             C_B2, [r.func_ref(BRK, "brk_render_b2"), brk["b2_interp_ref"]], core="CPU0")
        node("bass_voice", 1, "Bass synth + 2-bar sequencer",
             [" > ".join(x["name"].split(" (")[0] for x in d["bass_chain"]),
              f"{len(d['bass_lines'])} lines x 12 (orig + 11 var), {len(d['bass_sounds'])} sounds",
              "Own LFO on cutoff (rate or 3CYCLE)", "OCT -1..+1 (bass.shift)",
              "Stereo only for FAT and FM oscillators" if d["bass_stereo"]["fat"] and d["bass_stereo"]["fm"] else ""],
             C_BS, [r.func_ref(BASS, "bass_sub"), d["bass_cut_ref"], r.func_ref(APP, "bass_follow")], core="CPU0")
        node("pads_voice", 1, "Pads: chord stabs (stab)",
             [" > ".join(x["name"].split(" (")[0] for x in d["pads_chain"]),
              f"{d['stab_slots']} chords x {d['stab_maxn']} notes, voices at 22.05 kHz",
              f"{len(d['pad_sounds'])} sounds (PRESET), own LFO on cutoff",
              "Chords refitted to the bass line"],
             C_PAD, [r.func_ref(STAB, "stab_block_stereo"), r.func_ref(APP, "stab_harmonize")], core="CPU1")
        node("sfx_voice", 1, "SFX synth (jfx)",
             [" > ".join(x["name"].split(" (")[0] for x in d["sfx_chain"]),
              "LFO and sweep move the pitch", f"{len(d['sfx_names'])} sounds, vars: {', '.join(d['sfx_vars'][6:])}",
              "Mono, 22.05 kHz voice"],
             C_SFX, [r.func_ref(JFX, "jfx_block"), d["sfx_lfo_ref"]], core="CPU1")

        # ---- strips
        def strip_lines(ch):
            return [f"{i + 1}. {x['name']}" for i, x in enumerate(ch)]
        node("brk1_strip", 2, "Break 1 strip", strip_lines(brk["strip1"]) + [f"HPF off at <= {brk['hpf_off']} Hz"],
             C_B1, [x["ref"] for x in brk["strip1"]][:3], core="CPU0")
        node("brk2_strip", 2, "Break 2 strip", strip_lines(brk["strip2"]), C_B2, [x["ref"] for x in brk["strip2"]][:3], core="CPU0")
        bg = self.find(APP, r"float bgain = ([^;]+);", R)
        node("bass_strip", 2, "Bass strip",
             ["level x BASS_MIX x MIX_IN", "x rest ramp x mute fade", "stereo L/R out"],
             C_BS, [bg.ref if bg else None], core="CPU0")
        pg_ = self.find(APP, r"pg = pon \* mg_pad_buf\[j\] \* pgain", R)
        node("pads_strip", 2, "Pads strip", ["level x MIX_IN", "x rest ramp x mute fade", "stereo L/R out"],
             C_PAD, [pg_.ref if pg_ else None], core="CPU0")
        sc = self.chain(APP, [
            ("x level (hgain)", r"rb_sfx\[j\] \*= c1_vjob\.hgain"),
            ("own delay FX_SDLY (stereo)", r"fx_process\(fxslot_at\(FX_SDLY\), rb_sfx"),
            ("dry + delay x MIX (THROW: 100%)", r"rb_pl\[j\] = \(rb_sfx\[j\] \+ rb_tl\[j\] \* dm\) \* g"),
            ("REV send tap (post-delay)", r"fx_snd_buf\[cur_idx\]\[FX_REV\]\[o \+ j\] \+="),
            ("own compressor (stereo, linked)", r"jfx_comp\(&sfx_comp, rb_pl, rb_pr, m\)"),
            ("x MIX_IN, meter", r"float hl = rb_pl\[j\] \* MIX_IN"),
        ], (min(V[0], R[0]), max(V[1], R[1])) if V and R else R, "sfxch")
        node("sfx_chan", 2, "SFX channel", strip_lines(sc) + ["Delay on CPU1 with the voice, CPU0 if not"],
             C_SFX, [x["ref"] for x in sc][:3], core="CPU0 + CPU1")
        sm = pr("send_mat", "send matrix sums every part into 3 mono buses", r"dst\[j\] = rb_brk\[j\] \* sb_k", R)
        cur = pr("send_curve", "sends 0..127 squared, at 1.0x", r"sg\[pp\]\[k\] = a \* a \* \(1\.0f / MIX_IN\)", R)
        node("send_mat", 2, f"Send matrix {len(d['parts'])} x {len(d['fx'])}",
             ["0..127 squared (100 = -4 dB), 1.0x", "Breaks: post filters, pre pan (mono)",
              "Bass, pads: (L+R)/2 | SFX DLY+MOD: pre-delay", "SFX REV: post-delay tap (SFX channel)",
              "Double-buffered for CPU1"],
             C_FX, [sm.ref if sm else None, cur.ref if cur else None], core="CPU0")

        # ---- buses, FX
        node("perc_bus", 3, "Unducked bus (rb_pl / rb_pr)",
             ["Breaks (panned) + SFX channel", "+ DLY, REV, MOD returns", "Master 'perc' group: PUMP never ducks it"],
             C_M, [r.find(APP, r"rb_pl\[j\] = hl \+ rb_brk\[j\] \* b1_pl", R).ref if r.find(APP, r"rb_pl\[j\] = hl \+ rb_brk\[j\] \* b1_pl", R) else None])
        node("mel_bus", 3, "Melodic bus (rb_l / rb_r)",
             ["Bass L/R + Pads L/R", "Master 'mel' group: ducked by PUMP"],
             C_BS, [r.find(APP, r"rb_l\[j\] = rb_bass_l\[j\] \+ rb_pad_l\[j\]", R).ref if r.find(APP, r"rb_l\[j\] = rb_bass_l\[j\] \+ rb_pad_l\[j\]", R) else None])
        fxd = dict(zip(d["fx"], d["fx_default"]))
        lag = ", ".join(d["lag_types"])
        node("fx_dly", 3, "FX DLY: delay",
             [f"Default {fxd.get('FX_DLY', '?')}, tempo-synced", "TIME, REPEATS, TONE, WIDTH",
              "Runs on CPU1 a block late (lag-corrected)", "CPU0 when single core"],
             C_FX, [r.find(APP, r"fx_tempo\(fxslot_at\(FX_DLY\)", R).ref if r.find(APP, r"fx_tempo\(fxslot_at\(FX_DLY\)", R) else None, d["c1_lag_ref"]],
             core="CPU1 / CPU0")
        node("fx_rev", 3, "FX REV: reverb",
             [f"Default {fxd.get('FX_REV', '?')}; PRESET picks:", ", ".join(d["rv_names"]),
              "CPU1 lag-corrected (SPU modes: as pre-delay)"],
             C_FX, [d["c1_lag_ref"]], core="CPU1 / CPU0")
        node("fx_mod", 3, "FX MOD: modulation",
             [f"PRESET: {' / '.join(d['mod_picks'])}", f"Lag types ({lag}) on CPU1;",
              "phaser, lofi in time on CPU0"],
             C_FX, [d["lag_ref"]], core="CPU1 / CPU0")

        # ---- master
        mc = d["master_chain"]
        mdet = {
            "group sum + PUMP (melodic group ducked)": ("m_sum", [f"perc x {self.cf.define('MST_HEADROOM') or 0.4} + mel x pump gain",
                                                                   f"PUMP up to {d['pump_depth']} dB on each beat", "keyed PB_METRO, release 10..1500 ms"]),
            "3-band EQ": ("m_eq", [f"Low shelf {d['eq_freqs'][0] if d['eq_freqs'] else '?'} Hz, mid {d['eq_freqs'][1] if len(d['eq_freqs']) > 1 else '?'} Hz,",
                                   f"high shelf {d['eq_freqs'][2] if len(d['eq_freqs']) > 2 else '?'} Hz, +-12 dB"]),
            "color: tape / sampler": ("m_color", [" / ".join(d["mc_names"]), "PRESET on TONE picks; K4 amount"]),
            "compressor": ("m_comp", [f"One knob: threshold {d['comp_thr']}", f"ratio {d['comp_ratios']}:1"]),
            "level (drive into limiter)": ("m_level", ["MASTER K4 LEVEL"]),
            "look-ahead limiter + soft ceiling": ("m_limit", [f"{d['lim_la']}-sample look-ahead, ceiling {d['lim_ceiling']}",
                                                              "then soft ceiling"]),
        }
        prev = None
        for i, st in enumerate(mc):
            base = st["name"].replace(" (NOT FOUND)", "")
            nid, lines = mdet.get(base, (f"m_{i}", []))
            node(nid, 4, f"Master {i + 1}: {base.split(' (')[0]}", lines, C_M, [st["ref"]], core="CPU0")
            if prev:
                edge(prev, nid, "audio", "", True, ref=st["ref"])
                if not st["ref"]:
                    edges[-1]["found"] = False
            prev = nid
        out = pr("dac", "output: master volume eased, to DAC + USB audio", r"lr\[2u \* \(o \+ j\)\] = \(int32_t\)\(rb_l\[j\] \* gain_now\)", R)
        node("out", 4, "Output: DAC + USB audio", ["x MASTER volume (eased)", "44.1 kHz stereo, 256-sample blocks"],
             C_M, [out.ref if out else None], core="CPU0")
        if prev:
            edge(prev, "out", "audio", "L/R", True, out)
        mt = [x for x in self.cf.members("MT_BRK") if x != "NMT"]
        node("meters", 4, "Meters + scope", [", ".join(m_[3:] for m_ in mt), "dry / wet history (240 columns)"],
             C_UI, [r.find(APP, r"mt_pk\[k\] =").ref if r.find(APP, r"mt_pk\[k\] =") else None], kind="ctl")
        edge("out", "meters", "ctl", "", None, r.find(APP, r"pk\[MT_L\] = fm_maxf", R))

        # ---- audio edges, each with its evidence
        e = lambda *a, **k: edge(*a, **k)
        e("usb_bank", "flash_bank", "ctl", "write", None, pr("usb_write", "USB upload writes the bank to flash", r"plat_data_write\(phys, chunk \+ sub, step\)"))
        e("flash_bank", "ram_pool", "audio", "decode", None, pr("decode", "bank decoded into the staging buffer", r"decode\(k, &BBUF\[st\]\)"))
        e("ram_pool", "brk1_voice", "audio", "play_b", None, pr("b1_buf", "Break 1 reads play_b", r"c1\.bb = &BBUF\[play_b\]", R))
        e("ram_pool", "brk2_voice", "audio", "play_b2", None, pr("b2_buf", "Break 2 reads play_b2", r"c2\.bb = &BBUF\[play_b2\]", R))
        e("brk1_voice", "brk1_strip", "audio", "mono", False, pr("b1_out", "Break 1 renders mono into rb_brk", r"brk_render_b1\(&c1,[^;]*rb_brk \+ k0", R))
        e("brk2_voice", "brk2_strip", "audio", "mono", False, pr("b2_out", "Break 2 renders mono into rb_brk2", r"brk_render_b2\(&c2,[^;]*rb_brk2 \+ k0", R))
        e("bass_voice", "bass_strip", "audio", "L/R", True, pr("bass_out", "bass renders stereo", r"bass_block_stereo\(&bass, rb_bass_l", R))
        e("pads_voice", "pads_strip", "audio", "L/R", True, pr("pads_out", "pads render stereo (CPU1)", r"stab_block_stereo\(&stab, rb_pad_l(?: \+ \w+)?, rb_pad_r", V))
        e("sfx_voice", "sfx_chan", "audio", "mono", False, pr("sfx_out", "SFX renders mono (CPU1)", r"jfx_block\(&sfx, rb_sfx", V))
        e("brk1_strip", "perc_bus", "audio", "pan L/R", True, pr("b1_pan", "Break 1 panned into the unducked bus", r"rb_pl\[j\] = hl \+ rb_brk\[j\] \* b1_pl", R))
        e("brk2_strip", "perc_bus", "audio", "pan L/R", True, pr("b2_pan", "Break 2 panned into the unducked bus", r"rb_brk2\[j\] \* b2_pl", R))
        e("sfx_chan", "perc_bus", "audio", "L/R", True, pr("sfx_bus", "SFX channel joins the unducked bus", r"rb_pl\[j\] = hl \+", R))
        e("bass_strip", "mel_bus", "audio", "L/R", True, pr("mel_b", "bass into the melodic bus", r"rb_l\[j\] = rb_bass_l\[j\] \+ rb_pad_l\[j\]", R))
        e("pads_strip", "mel_bus", "audio", "L/R", True, pr("mel_p", "pads into the melodic bus", r"rb_r\[j\] = rb_bass_r\[j\] \+ rb_pad_r\[j\]", R))
        # the send matrix: its terms parsed
        terms = []
        dst = self.find(APP, r"dst\[j\] = ([^;]+);", R)
        if dst:
            for m in re.finditer(r"\(?(rb_\w+)\[j\](?: \+ (rb_\w+)\[j\])?\)? \* (\w+)", dst.g()):
                terms.append((m.group(1), m.group(3)))
        coef = {}
        cdecl = self.find(APP, r"const float sb_k = ([^;]+);", R)
        for h in r.findall(APP, r"(?:const float )?(\w+_k) = ([^;,]+(?:\([^)]*\)[^;,]*)?)[;,]", R):
            coef.setdefault(h.g(1), h.g(2))
        buf_node = {"rb_brk": "brk1_strip", "rb_brk2": "brk2_strip", "rb_bass_l": "bass_strip", "rb_sfx": "sfx_voice",
                    "rb_pad_l": "pads_strip"}
        d["send_terms"] = []
        for buf, c in terms:
            ex = coef.get(c, "")
            pm = re.search(r"sg\[(P_\w+)\]", ex)
            part = pm.group(1) if pm else "?"
            excl = "k == FX_REV" in ex
            d["send_terms"].append({"buf": buf, "coef": c, "part": part, "expr": ex, "no_rev": excl})
            lab = "DLY, MOD" if excl else ("(L+R)/2" if "0.5f" in ex else "mono")
            e(buf_node.get(buf, buf), "send_mat", "audio", lab, False, dst)
        rv = pr("sfx_rev_tap", "SFX reverb send taps post-delay", r"fx_snd_buf\[cur_idx\]\[FX_REV\]\[o \+ j\] \+= \(rb_pl\[j\] \+ rb_pr\[j\]\) \* vm", R)
        e("sfx_chan", "fx_rev", "audio", "REV (L+R)", False, rv)
        for fx in d["fx"]:
            e("send_mat", FX_NODE[fx], "audio", fx[3:], False, pr(f"bus_{fx}", f"{fx} send bus", r"float \*dst = fx_snd_buf\[cur_idx\]\[k\] \+ o", R))
        ret_l = pr("ret_lag", "lag FX returns join the unducked bus", r"float rl = fx_ret_l\[k\]\[o \+ j\] \* MIX_IN", R)
        ret_t = pr("ret_time", "in-time FX returns join the unducked bus", r"fx_process\(fxslot_at\(k\), fx_snd_buf\[cur_idx\]\[k\] \+ o", R)
        for fx in d["fx"]:
            e(FX_NODE[fx], "perc_bus", "audio", "return", True, ret_l or ret_t)
        mpc = pr("master_call", "master_process(perc = rb_pl/pr, mel = rb_l/r)", r"master_process\(MST, rb_pl, rb_pr, rb_l, rb_r,", R)
        first = nodes.get("m_sum") and "m_sum" or (mc and mdet.get(mc[0]["name"], ("m_0",))[0])
        e("perc_bus", first, "audio", "perc", True, mpc)
        e("mel_bus", first, "audio", "mel", True, mpc)

        # ---- modulation: LFOs and cross-part links
        lr = self.find(APP, r"if \(lfo_to == (LTO_\w+) \|\| lfo_to == (LTO_\w+)\)\s*brk_svf_lp\(&kflt, rb_brk", R)
        lr2 = self.find(APP, r"if \(lfo_to == (LTO_\w+) \|\| lfo_to == (LTO_\w+)\) \{\s*kflt2\.g = kflt\.g[^}]*brk_svf_lp\(&kflt2, rb_brk2", R)
        lb = self.find(APP, r"bass\.xmul = lfo_to == (LTO_\w+) \? mul", R)
        lp = self.find(APP, r"stab\.xoct = lfo_to == (LTO_\w+) \?", R)
        self.probes += [{"id": "lfo_b1", "what": "global LFO low-pass on Break 1", "file": APP, "ref": lr.ref if lr else None},
                        {"id": "lfo_b2", "what": "global LFO low-pass on Break 2", "file": APP, "ref": lr2.ref if lr2 else None},
                        {"id": "lfo_bass", "what": "global LFO multiplies the bass cutoff", "file": APP, "ref": lb.ref if lb else None},
                        {"id": "lfo_pads", "what": "global LFO moves the pads' cutoff (octaves)", "file": APP, "ref": lp.ref if lp else None}]
        lto = [x for x in cf.members("LTO_BASS")]

        def rname(x):
            return routes[lto.index(x)] if x in lto and lto.index(x) < len(routes) else x
        d["lfo_wiring"] = {}
        if lb:
            e("glfo", "bass_voice", "mod", f"x cutoff ({rname(lb.g())})", None, lb)
            d["lfo_wiring"][lb.g()] = ["bass cutoff"]
        if lp:
            e("glfo", "pads_voice", "mod", f"x cutoff ({rname(lp.g())})", None, lp)
            d["lfo_wiring"][lp.g()] = ["pads cutoff"]
        if lr:
            e("glfo", "brk1_strip", "mod", f"LP ({rname(lr.g(1))}, {rname(lr.g(2))})", None, lr)
            for x in (lr.g(1), lr.g(2)):
                d["lfo_wiring"].setdefault(x, []).append("Break 1 LP")
        if lr2:
            e("glfo", "brk2_strip", "mod", f"LP ({rname(lr2.g(1))}, {rname(lr2.g(2))})", None, lr2)
            for x in (lr2.g(1), lr2.g(2)):
                d["lfo_wiring"].setdefault(x, []).append("Break 2 LP")
        hz = pr("harmony", "pads refit their chords to the bass line playing", r"stab_harmonize\(stab_ev, ne, &BASS_PAT\[BASS_OFF\[bl\]\[bv\]\]")
        bo = self.find(APP, r"c1_vjob\.bass_on = \(uint8_t\)\(([^;]+)\);", R)
        d["harmony_gate"] = bo.g() if bo else None
        e("bass_voice", "pads_voice", "mod", "harmony", None, hz, note=f"only while {bo.g()}" if bo else "")
        e("pads_voice", "pads_voice", "mod", "", None, None)  # placeholder removed below
        edges.pop()

        # ---- clock
        cl = [
            ("brk1_voice", "tick", r"brk_render_b1\(&c1, &s9_st, tk_buf"),
            ("brk2_voice", "tick", r"brk_render_b2\(&c2, tk_buf"),
            ("bass_voice", "16ths", r"bass_clock\(&bass, btk"),
            ("pads_voice", "16ths", r"stab_clock\(&stab, pr \|\| psil \? -1 : tk"),
            ("sfx_voice", "16ths", r"jfx_clock\(&sfx, sr \|\| hsil \? -1 : tk"),
            ("glfo", "16ths", r"lfo_pos = \(\(float\)ltk \+ f_buf\[0\]\)"),
            ("ram_pool", "bar line", r"play_b = \(uint8_t\)stage_buf_idx\(\)"),
            ("fx_dly", "tempo", r"fx_tempo\(fxslot_at\(FX_DLY\)"),
            ("sfx_chan", "tempo", r"fx_tempo\(fxslot_at\(FX_SDLY\)"),
        ]
        for nid, lab, pat in cl:   # (the pads' and the SFX's clocks run in the CPU1 job, at their samples)
            e("clock", nid, "clock", lab, None, pr(f"clk_{nid}", f"clock drives {nid}", pat,
                                                   V if nid in ("pads_voice", "sfx_voice") else R))
        pk = pr("pump_key", "each beat keys the PUMP", r"if \(beat != last_beat\) \{[^}]*master_key\(MST, (\w+), (\d+), (\d+)\)", R)
        d["pump_key"] = {"src": pk.g(1), "kit": pk.g(3)} if pk else None
        pby = self.find(APP, r"master_set\(MST, MS_PUMP_BY, (\w+)\)")
        d["pump_by"] = pby.g() if pby else None
        e("clock", first, "clock", "beat: PUMP", None, pk)
        e("clock", "presets", "clock", "bar: scene", None, pr("clk_slot", "scenes load at a bar line", r"if \(tk >= slot_bar \* 96\)"))

        # ---- SysEx targets
        sx_t = {"0x50": "ram_pool", "0x57": "ram_pool", "0x56": "sfx_voice", "0x51": "brk1_voice", "0x52": "clock",
                "0x53": "clock", "0x54": "clock", "0x5A": "presets", "0x5B": "presets", "0x5C": "presets"}
        seen = set()
        for c in d["sysex"]:
            t = sx_t.get(c["code"])
            if t and t not in seen:
                seen.add(t)
                e("sysex", t, "ctl", "", None, None, ref=c["ref"])
        for s in d["sysex55"]:
            t = {"0": "send_mat", "1": "fx_rev", "2": "fx_dly", "3": first, "4": "glfo"}.get(s["w"])
            if t and (t, "55") not in seen:
                seen.add((t, "55"))
                e("sysex", t, "ctl", f"0x55 w={s['w']}", None, None, ref=s["ref"])

        # ---- the panel: one node per section, wired to what its knobs and keys set
        secs = d["sections"]
        order = ["SC_MAIN"] + [s for s in d["sel_ring"] if s != "SC_MAIN"] + [s for s in secs if s not in d["sel_ring"]]
        for sc in order:
            s = secs.get(sc)
            if not s:
                continue
            pages = s["pages"]
            titles = [d["page_title"].get(p, p) for p in pages]
            btn = s["button"][2:] if s["button"].startswith("B_") else ""
            kn_lines = []
            for p in pages:
                ks = [k["name"] or "-" for k in d["kn"].get(p, [])]
                ks = [x for x in ks if x]
                if p in d["kn"] and d["kn"][p] and d["kn"][p][0]["kind"] == "KN_MIX":
                    ks = [f"{['LVL', 'DLY', 'REV', 'MOD'][int(cf.eval(d['kn'][p][0]['arg']) or 0) // 4]} x4 strips"]
                if ks:
                    kn_lines.append(f"{d['page_title'].get(p, p)}: {' '.join(ks)}")
            part = d["key_part"].get(sc, d.get("key_default") if sc not in ("SC_MIX", "SC_FX", "SC_LFO", "SC_GLO", "SC_SLOTS", "SC_MAIN") else None)
            keys = ""
            if sc == "SC_MIX":
                keys = f"Keys: white 1..{len(d['parts'])} mute strips"
            elif sc == "SC_SLOTS":
                keys = f"Keys: white 1..{d['nslot']} load / SAVE+key store"
            elif part:
                keys = f"Keys: {PART_LABEL.get(part, part)} patterns + variations"
            node(f"ui_{sc}", 5, ("HOME" if sc == "SC_MAIN" else titles[0]) + (f"  [{btn}]" if btn else ""),
                 [keys] + kn_lines[:5] + ([f"+{len(kn_lines) - 5} pages"] if len(kn_lines) > 5 else []),
                 C_UI, [s.get("line") and f"{APP}:{s['line']}"], kind="ctl")
            targets = {}
            for k in d["knobs"]:
                if k["page"] in pages and k["node"]:
                    targets.setdefault(k["node"], []).append(k["name"])
            if part:
                targets.setdefault(PART_VOICE.get(part), []).append("keys")
            if sc == "SC_MIX":
                for p in d["parts"]:
                    targets.setdefault(PART_STRIP.get(p), []).append("mute")
            if sc == "SC_SLOTS":
                targets.setdefault("presets", []).append("keys")
            for t, why in targets.items():
                if t and t in nodes or t in ("m_sum", "m_eq", "m_color", "m_comp", "m_level", "m_limit"):
                    e(f"ui_{sc}", t, "ctl", "", None, None, ref=d["kn_ref"], note=", ".join(dict.fromkeys(why)))
        return {"nodes": nodes, "edges": edges}

    # ------------------------------------------------------------------------------------------------------
    def invariants(self, d, g) -> list[dict]:
        inv = []

        def add(iid, ok, sev_bad, title, desc, nodes, refs=(), fix=""):
            inv.append({"id": iid, "sev": "ok" if ok else sev_bad, "title": title, "desc": desc, "nodes": nodes,
                        "refs": [x for x in refs if x], "fix": "" if ok else fix})
        parts, fxs = d["parts"], d["fx"]
        # I1 every part x FX send has a knob in MIX (with the window)
        need = {(p, f) for p in parts for f in fxs}
        have = set()
        for k in d["knobs"]:
            m = re.match(r"^part\[(P_\w+)\]\.send\[(FX_\w+)\]$", k.get("target", ""))
            if m and k["page"].startswith("PG_MIX"):
                have.add((m.group(1), m.group(2)))
        miss = sorted(need - have)
        add("I1", not miss, "err", f"Every send has a MIX knob ({len(have)}/{len(need)})",
            "Each part x FX send the render sums has a knob on MIX DELAY / REVERB / MOD (SELECT shifts the 4-knob window)."
            if not miss else "Sends with no knob anywhere: " + ", ".join(f"{p}->{f}" for p, f in miss),
            ["send_mat", "ui_SC_MIX"], [d["kn_ref"], d.get("mix_win_ref")], "Add the missing strips to KN_MIX_TBL / MIX_ORD.")
        # I2 SFX reverb: one wire
        t = [x for x in d.get("send_terms", []) if x["part"] == "P_HITS"]
        no_pre_rev = bool(t) and all(x["no_rev"] for x in t)
        tap = any(p["id"] == "sfx_rev_tap" and p["ref"] for p in self.probes)
        vm = self.find(APP, r"float vm = \(float\)part\[P_HITS\]\.send\[FX_REV\]")
        split = bool(self.find(APP, r"\bsfx_vmix\b"))
        ok = no_pre_rev and tap and bool(vm) and not split
        add("I2", ok, "err", "SFX reverb send is one wire, post-delay",
            "part[P_HITS].send[FX_REV] drives the post-SFX-delay tap alone; the pre-delay matrix skips P_HITS for FX_REV."
            if ok else "The SFX reverb has a second (or no) wire: check sh_k, the post-delay tap and sfx_vmix.",
            ["sfx_chan", "send_mat", "fx_rev"], [vm.ref if vm else None])
        # I3 MIX strips, mutes, meters
        mt = set(self.cf.members("MT_BRK"))
        R = self.render
        meters_ok = all(PART_METER.get(p) in mt and self.r.find(APP, rf"pk\[{PART_METER.get(p)}\] = fm_maxf", R) for p in parts)
        mix_ok = (len(d["mix_ord"]) == len(parts)) and (4 + d.get("mix_win_max", 0) >= len(parts) or (d["nmix"] or 0) >= len(parts))
        mute_ok = bool(d["mix_mute_ref"])
        nodes_ok = all(PART_VOICE.get(p) in g["nodes"] and PART_STRIP.get(p) in g["nodes"] for p in parts)
        ok = meters_ok and mix_ok and mute_ok and nodes_ok
        add("I3", ok, "err", f"MIX shows, meters and mutes all {len(parts)} parts",
            f"MIX_ORD lists {len(d['mix_ord'])} strips, the 4 knobs reach all via SELECT, white keys 1..{len(parts)} mute "
            f"MIX_ORD 1:1, every part has a peak meter and a graph node." if ok else
            f"meters {meters_ok}, MIX window {mix_ok}, mutes {mute_ok}, graph nodes {nodes_ok}.",
            ["ui_SC_MIX", "meters"], [d["mix_mute_ref"]])
        # I4 break parity
        k1a = [k["name"] for k in d["kn"].get("PG_BREAKV", [])]
        k2a = [k["name"] for k in d["kn"].get("PG_LAYERV", [])]
        k1b = [k["name"] for k in d["kn"].get("PG_BREAK", [])]
        k2b = [k["name"] for k in d["kn"].get("PG_LAYER1", [])]
        core = ("hpf", "tight", "pitch", "pan", "bars", "xfade", "fit", "nudge")
        sym = all(d["b1"][k] and d["b2"][k] for k in core) and k1a == k2a and k1b == k2b and len(k1a) == 4
        d["brk_symmetric"] = sym
        add("I4", sym, "warn", "Break 1 and Break 2 share both edit pages",
            f"Page 1 {'/'.join(k1a)} and page 2 {'/'.join(k1b)} on both, each with its own variables. "
            f"Break 1 adds PITCH lane, S950 and TAIL; Break 2 reads {d['brk']['b2_interp']}." if sym else
            f"Break 1 {k1a} {k1b} vs Break 2 {k2a} {k2b}.", ["brk1_voice", "brk2_voice", "ui_SC_BREAK", "ui_SC_LAYER"])
        # I5 pan
        pan = all(p["ref"] for p in self.probes if p["id"] in ("b1_pan", "b2_pan"))
        add("I5", pan, "warn", "Both breaks pan constant-power into the stereo bus",
            d["brk"]["pan_law"] if pan else "A break sums mono into rb_pl/rb_pr.", ["brk1_strip", "brk2_strip", "perc_bus"])
        # I6 LFO routes all wired
        routes = d.get("lfo_routes", [])
        lto = self.cf.members("LTO_BASS")
        wired = d.get("lfo_wiring", {})
        unw = [x for x in lto if x not in wired]
        add("I6", len(routes) == len(lto) and not unw, "warn", f"Global LFO: {len(routes)} routes, each wired",
            "; ".join(f"{routes[i] if i < len(routes) else x} -> {', '.join(wired.get(x, ['nothing']))}" for i, x in enumerate(lto)),
            ["glfo", "bass_voice", "brk1_strip", "brk2_strip"], fix="Route " + ", ".join(unw) + " to a filter.")
        # I7 HOME
        hk = [k["name"] for k in d["kn"].get("PG_MAIN", []) if k["kind"] != "KN_NONE"]
        deck = self.find(APP, r"int kp = MIX_ORD\[i\]", self.r.func(APP, "draw_home"))
        add("I7", len(hk) >= 4 and bool(deck), "warn", f"HOME binds 4 knobs ({' / '.join(hk)}) + 5-part deck",
            "HOME knobs and its part deck (in MIX order, Break 2 included)." if deck else "HOME deck does not follow MIX_ORD.",
            ["ui_SC_MAIN"], [deck.ref if deck else None])
        # I8 FX core split
        lagt = d["lag_types"]
        ok = bool(lagt) and bool(d["lag_on_ref"])
        add("I8", ok, "info" if ok else "warn", "FX core split: lag-safe FX on CPU1, the rest in time on CPU0",
            f"fx_lags(): {', '.join(lagt)} run a block late on CPU1 and are put back in time; "
            f"{', '.join(x for x in d['fxt_names'] if x not in lagt)} have no line to hide the lag and run on CPU0.",
            ["fx_mod", "fx_dly", "fx_rev"], [d["lag_ref"], d["lag_on_ref"]])
        if ok:
            inv[-1]["sev"] = "info"
        # I9 SysEx
        codes = {c["code"] for c in d["sysex"]}
        ok = {"0x50", "0x56", "0x57", "0x55"} <= codes and d.get("sysex_lfo_max") == len(lto) - 1
        add("I9", ok, "warn", "SysEx covers Break 1 (0x50), SFX (0x56), Break 2 (0x57), LFO route (0x55)",
            f"{len(codes)} commands; 0x55 w=4 a=0 takes routes 0..{d.get('sysex_lfo_max')}." if ok else
            f"Commands {sorted(codes)}; LFO route max {d.get('sysex_lfo_max')}.", ["sysex"])
        # I10 every path in the graph found in the code
        missing = [p for p in self.probes if not p["ref"]]
        bad_e = [x for x in g["edges"] if not x["found"]]
        add("I10", not missing and not bad_e, "err", f"Graph evidence: {len(self.probes) - len(missing)}/{len(self.probes)} paths found in code",
            "Every node and edge drawn was matched in the source." if not missing else
            "Not found (the graph would be stale): " + "; ".join(p["what"] for p in missing[:8]),
            [], fix="The code moved: update the probe in gen_signal_graph.py, then check the path is still real.")
        # I11 every knob reaches a parameter something reads
        dead = [k for k in d["knobs"] if k["read"] is False]
        unk = [k for k in d["knobs"] if k["kind"] not in ("KN_NONE",) and not k["node"] and "read-out" not in k["target"]
               and k["kind"] != "KN_CUSTOM"]
        add("I11", not dead, "err", f"Every knob sets something the sound reads ({len(d['knobs'])} knob targets)",
            "Each KN entry's variable, sound field, master pot or FX knob is read by the render, an engine or the main loop."
            if not dead else "Knobs with no effect: " + "; ".join(f"{d['page_title'].get(k['page'])} K{k['k']} {k['name']} -> {k['target']}" for k in dead),
            [], [d["kn_ref"]])
        if unk:
            inv[-1]["desc"] += " Unmapped to a node: " + ", ".join(f"{k['name']} ({k['target']})" for k in unk)
        # I12 dual core: every dispatch has a local fallback
        disp = d["dispatch"]
        fb = {x["fn"] for x in d["fallbacks"]}
        nofb = [x for x in disp if x["fn"] not in fb]
        tf = (d["toml"].get("cpu2_fallback") or "").lower() == "true"
        add("I12", not nofb and tf and bool(disp), "err", f"CPU1 jobs fall back to CPU0 ({len(disp)} dispatches)",
            f"plat_cpu2_run({', '.join(sorted({x['fn'] for x in disp}))}); each has a local run when CPU1 declines or retires "
            f"(fm1.toml cpu2_fallback = {d['toml'].get('cpu2_fallback')})." if not nofb else
            "No fallback for " + ", ".join(x["fn"] for x in nofb), ["pads_voice", "sfx_voice", "fx_dly", "fx_rev"],
            [x["ref"] for x in d["fallbacks"]][:3])
        # I13 PUMP ducks the melodic group only; its key is the source the master follows
        pk, pby = d.get("pump_key"), d.get("pump_by")
        ret_perc = bool(self.find(APP, r"rb_pl\[j\] \+= rl", R)) and not self.find(APP, r"rb_l\[j\] \+= rl", R)
        ok = bool(pk) and pk["src"] == pby and pk["kit"] != "0" and ret_perc and bool(d.get("duck_ref"))
        add("I13", ok, "err", "PUMP ducks bass + pads only; drums, SFX and FX tails pass",
            f"Each beat master_key({pk['src'] if pk else '?'}, kit={pk['kit'] if pk else '?'}) matches MS_PUMP_BY = {pby}; "
            "kit != 0 sets duck_mel so the perc group (breaks, SFX, all FX returns) is never ducked." if ok else
            f"key {pk}, pump by {pby}, returns on perc {ret_perc}.", ["m_sum", "mel_bus", "perc_bus"], [d.get("duck_ref")])
        # I14 pads follow the bass harmony
        hz = any(p["id"] == "harmony" and p["ref"] for p in self.probes)
        add("I14", hz, "warn", "Pads refit their chords to the bass line",
            f"stab_harmonize reads the bass pattern and variation playing, only while {d.get('harmony_gate')}." if hz else
            "stab_harmonize no longer called.", ["bass_voice", "pads_voice"])
        # I15 settings the panel changes are kept
        un = d["unsaved_state"]
        add("I15", not un, "warn", "Everything the panel changes is saved in presets",
            "Each variable a knob, PRESET, OCT or the remote sets is written by pre_take." if not un else
            "Changed by the panel but not saved (lost at power-off and in scenes): " + ", ".join(f"{x['var']} ({x['ref']})" for x in un),
            ["presets"], [x["ref"] for x in un], "Add a PB_ record for it in pre_take / pre_put.")
        # I16 PRESET encoder: where it does nothing
        handled_sc = set(re.findall(r"sc == (SC_\w+)", " ".join(x["cond"] for x in d["preset_turn"])))
        handled_pg = set(re.findall(r"page == (PG_\w+)", " ".join(x["cond"] for x in d["preset_turn"])))
        idle = [p for p in d["pages"] if d["page_sec"].get(p) not in handled_sc and p not in handled_pg
                and p not in ("PG_MAIN", "PG_SLOTS")]
        d["preset_idle"] = idle
        add("I16", True, "info", f"PRESET encoder: does nothing on {len(idle)} pages",
            "Pages where PRESET is swallowed (preset_turn returns 1): " + ", ".join(d["page_title"].get(p, p) for p in idle),
            [], [x["ref"] for x in d["preset_turn"]][:1])
        inv[-1]["sev"] = "info"
        # I17 dead code
        dd = d["dead_fns"] + d["dup_branches"]
        add("I17", not dd, "warn", f"No dead functions or unreachable branches ({len(dd)} found)",
            "None." if not dd else "; ".join((f"{x['fn']}() never called" if "fn" in x else f"unreachable 'if ({x['cond']}) return'")
                                              + f" at {x['ref']}" for x in dd), [], [x["ref"] for x in dd])
        # I18 bank header fields used
        bu = d["bank_unused"]
        add("I18", not bu, "warn", "Every break-bank header field is honoured",
            "None ignored." if not bu else "Validated but never used: " + ", ".join(f"{x['field']} ({x['ref']})" for x in bu)
            + ". The readers assume 22.05 kHz (BK_RATE) for SLICE timing, XFADE and the S950 filter.",
            ["flash_bank", "brk1_voice", "brk2_voice"], [x["ref"] for x in bu])
        return inv


# ----------------------------------------------------------------------------------------------------------
# findings that need a sentence (doc drift, remote mismatches): all parsed, none hard-coded as fact
# ----------------------------------------------------------------------------------------------------------


def doc_findings(a: Analysis, d: dict):
    r = a.r
    # header comment claims vs code
    hc = r.raw(BRKH)
    if re.search(r"47-tap|6th-order", hc) and not r.find(BRK, r"\[47\]|47u"):
        m = re.search(r"6th-order|47-tap", hc)
        a.finding("warn", "brk_dsp.h describes a filter the code does not have",
                  f"{BRKH}:{hc[:m.start()].count(chr(10)) + 1}",
                  f"The header says '6th-order Butterworth + 47-tap half-band FIR'; brk_s9_set builds {d['brk']['s9_order']} "
                  f"at {d['brk']['s9_fc']} ({d['brk']['s9_ref']}).", "doc drift")
    top = r.raw(APP)[:4000]
    m = re.search(r"SEQ\s+SYNC on / off", top)
    if m and "B_SEQ" not in d["buttons"]:
        a.finding("warn", "app.c header: SEQ toggles SYNC, but no code reads B_SEQ", f"{APP}:{top[:m.start()].count(chr(10)) + 1}",
                  "SYNC is GLO K1 CLOCK; B_SEQ and B_REC have no handler (input() leaves them dark).", "doc drift")
    m = re.search(r"ROUTE \(the bass's cutoff or a low-pass on the break: two only\)", top)
    if m and len(d.get("lfo_routes", [])) > 2:
        a.finding("info", "app.c header: LFO ROUTE 'two only'", f"{APP}:{top[:m.start()].count(chr(10)) + 1}",
                  f"ROUTE_S has {len(d['lfo_routes'])}: {', '.join(d['lfo_routes'])}.", "doc drift")
    # 0x51 knob numbers vs the page's knob order
    page = [k["target"] for k in d["knobs"] if k["page"] == "PG_BREAK"]
    mism = [f"0x51 k{x['k']} = {x['var']} (page K{page.index(x['var']) + 1 if x['var'] in page else '?'})"
            for x in d["sysex51"] if x["var"] in page and page.index(x["var"]) != int(x["k"])]
    if mism:
        a.finding("info", "SysEx 0x51 knob numbers do not follow BREAK 1 TIME's knob order",
                  d["sysex51"][0]["ref"], "; ".join(mism) + ". Only Break 1's TIME page is reachable; Break 2 has none.",
                  "remote")
    # the pump's source is settable to one that never fires (unless the remote refuses it and pre_put pins it)
    pump_guarded = bool(r.find(APP, r"w == 3u && a < NMS && a != MS_PUMP_BY", r.func(APP, "remote_apply"))
                        and r.find(APP, r"f == MS_PUMP_BY \? PB_METRO", r.func(APP, "pre_put")))
    if d.get("pump_key") and any(s["w"] == "3" for s in d["sysex55"]) and not pump_guarded:
        a.finding("warn", "PUMP goes silent if its source is set to anything but " + d["pump_key"]["src"],
                  next(s["ref"] for s in d["sysex55"] if s["w"] == "3"),
                  f"The render keys only {d['pump_key']['src']}; SysEx 0x55 w=3 a=MS_PUMP_BY and a preset's PB_MASTER "
                  "record can store another source, after which PUMP never moves.", "control with no effect")
    # master settings with no knob
    with_knob = {k["target"].split()[-1] for k in d["knobs"] if k["kind"] == "KN_MST"}
    with_knob |= {"MS_CTYPE", "MS_CAMT"} if any(k["target"].endswith("KC_TAPE") for k in d["knobs"]) else set()
    noknob = [x for x in a.cf.members("MS_EQ_LO") if x not in with_knob and x not in ("NMS", "MS_RSV3", "MS_PUMP_BY", "MS_PUMP_ACC")]
    if noknob:
        a.finding("info", "Master settings with no knob", r.func_ref(APP, "remote_apply"),
                  ", ".join(noknob) + ": reachable only through SysEx 0x55 w=3 and presets.", "remote")
    # bass sound fields read by the engine but on no page
    snd_knob = {re.search(r"\.(\w+)", k["target"]).group(1) for k in d["knobs"] if k["kind"] in ("KN_SNDF", "KN_SNDU8")}
    bs = re.findall(r"FD\(bass_sound_t, (\w+)\)", r.code(APP))
    unk = [f for f in bs if f not in snd_knob and r.find(BASS, rf"p->{f}\b")]
    if unk:
        a.finding("info", "Bass sound fields with no knob", r.find(APP, r"static const fld_t F_BASS").ref,
                  ", ".join(unk) + ". Set by the 8 factory sounds and presets only. With BASS MOTION LFO on 3CYCLE the bass "
                  "uses its own sound's stages (l, h, s), which no page edits (the LFO pages edit the global LFO).", "remote")
    # pads / SFX triggers vs the CPU1 render
    st = r.find(APP, r"stab_clock\(&stab,", a.render)
    dp = r.find(APP, r"c2_voices = plat_cpu2_run\(c1_voices_job", a.render)
    if st and dp and st.line > dp.line:
        a.finding("info", "Pads and SFX notes start one 64-sample sub-block late", st.ref,
                  "stab_clock / jfx_clock run on CPU0 after CPU1 has rendered the sub-block, so a chord or SFX note "
                  "triggered inside sub-block n sounds from n+1 (up to 1.45 ms after the break and bass).", "timing")
    if d.get("harmony_gate") and "db" not in d["harmony_gate"]:
        a.finding("info", "Pads harmonise to a bass that is turned all the way down", r.find(APP, r"c1_vjob\.bass_on =").ref,
                  f"The gate is {d['harmony_gate']}: a bass at level OFF (below -30 dB) still bends the chords.", "cross-part")
    lfoc = r.find(APP, r"if \(lfo_oct > 0\.0f\) \{", a.render)
    if lfoc and not r.find(APP, r"brk_svf_lp\(&kflt,", (lfoc.m.start(), match_brace(r.code(APP), lfoc.m.end() - 1))):
        lfoc = None   # (the drum low-pass runs outside the DEPTH test: CUT and REZ hold at DEPTH 0)
    if lfoc:
        a.finding("info", "LFO OUT CUT and REZ do nothing while DEPTH is 0", lfoc.ref,
                  "The drum low-pass (kflt, kflt2) only runs inside 'if (lfo_oct > 0)': with DEPTH OFF, ROUTE = BRK 1 / "
                  "BRK 2 / DRUMS leaves CUT and REZ inert.", "control with no effect")
    for x in d["unsaved_state"]:
        a.finding("warn", f"{x['var']} is changed by the panel but never saved", x["ref"],
                  "pre_take has no record for it, so it is lost at power-off and is not part of a scene.", "presets")
    for x in d["bank_unused"]:
        a.finding("warn", f"Bank header field '{x['field']}' is validated but never used", x["ref"],
                  "brkb_hdr_valid accepts 8..48 kHz, yet the readers use BK_RATE (22.05 kHz) for SLICE timing, XFADE and "
                  "the S950 filter: a bank at another rate plays at the wrong pitch and timing.", "dead path")
    if d.get("preset_idle"):
        a.finding("info", "PRESET encoder is swallowed on " + str(len(d["preset_idle"])) + " pages",
                  d["preset_turn"][0]["ref"] if d["preset_turn"] else None,
                  ", ".join(d["page_title"].get(p, p) for p in d["preset_idle"]) + ".", "control with no effect")
    ro = [k for k in d["knobs"] if "read-out" in k["target"]]
    if ro:
        a.finding("info", "Knobs that are read-outs", ro[0]["read_ref"],
                  ", ".join(f"{d['page_title'].get(k['page'])} K{k['k']} {k['name']}" for k in ro) + ": turning them does nothing.",
                  "control with no effect")


# ----------------------------------------------------------------------------------------------------------
# layout: columns, wrapped text, ports, paths (the page only draws)
# ----------------------------------------------------------------------------------------------------------

COL_X = [12, 316, 636, 956, 1270]
COL_W = [280, 296, 296, 290, 296]
TITLE_PX, LINE_PX, CH_PX = 21, 21, 8.9


def wrap(text: str, width_px: float) -> list[str]:
    n = max(10, int(width_px / CH_PX))
    words, out, cur = text.split(" "), [], ""
    for w in words:
        if len(cur) + len(w) + (1 if cur else 0) <= n:
            cur = (cur + " " + w) if cur else w
        else:
            if cur:
                out.append(cur)
            while len(w) > n:
                out.append(w[:n])
                w = w[n:]
            cur = w
    if cur:
        out.append(cur)
    return out


def hit_box(a, b) -> bool:
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def layout(g: dict) -> dict:
    nodes = g["nodes"]
    cols: dict[int, list] = {}
    for n in nodes.values():
        cols.setdefault(n["col"], []).append(n)
    top = 70
    ybot = 0
    for c, ns in cols.items():
        if c == 5:
            continue
        y = top
        for n in ns:
            n["x"], n["w"] = COL_X[c], COL_W[c]
            n["wrapped_title"] = wrap(n["title"], n["w"] - 30)
            wl = []
            for ln in n["lines"]:
                wl += wrap(ln, n["w"] - 30)
            n["wrapped"] = wl
            n["h"] = 18 + len(n["wrapped_title"]) * TITLE_PX + 6 + len(wl) * LINE_PX + (26 if n["core"] else 0) + 12
            n["y"] = y
            y += n["h"] + 26
        ybot = max(ybot, y)
    # the panel band: sections in rows of 5
    ui = cols.get(5, [])
    y0 = ybot + 70
    per = 5
    w = 296
    rows_h = []
    for i, n in enumerate(ui):
        n["w"] = w
        n["wrapped_title"] = wrap(n["title"], w - 30)
        wl = []
        for ln in n["lines"]:
            wl += wrap(ln, w - 30)
        n["wrapped"] = wl
        n["h"] = 18 + len(n["wrapped_title"]) * TITLE_PX + 6 + len(wl) * LINE_PX + 12
    for r0 in range(0, len(ui), per):
        row = ui[r0:r0 + per]
        hmax = max(n["h"] for n in row)
        for j, n in enumerate(row):
            n["x"] = 12 + j * (w + 16)
            n["y"] = y0
            n["row"] = r0 // per
        rows_h.append(hmax)
        y0 += hmax + 24
    height = y0 + 20
    width = max(COL_X[-1] + COL_W[-1], 12 + per * (w + 16)) + 12
    # ports: spread each node side's edges by the other end's position
    for e in g["edges"]:
        a, b = nodes.get(e["from"]), nodes.get(e["to"])
        if not a or not b:
            e["skip"] = True
            continue
        if a["col"] == 5:
            e["sa"], e["sb"] = "top", "bottom"
        elif a["col"] < b["col"]:
            e["sa"], e["sb"] = "right", "left"
        elif a["col"] > b["col"]:
            e["sa"], e["sb"] = "left", "right"
        else:
            e["sa"], e["sb"] = "right", "right"
    sides: dict[tuple, list] = {}
    for i, e in enumerate(g["edges"]):
        if e.get("skip"):
            continue
        sides.setdefault((e["from"], e["sa"]), []).append((i, "a"))
        sides.setdefault((e["to"], e["sb"]), []).append((i, "b"))
    for (nid, side), lst in sides.items():
        n = nodes[nid]

        def other(item):
            e = g["edges"][item[0]]
            o = nodes[e["to"] if item[1] == "a" else e["from"]]
            return (o["x"] + o["w"] / 2) if side in ("top", "bottom") else (o["y"] + o["h"] / 2)
        lst.sort(key=other)
        k = len(lst)
        for j, (i, end) in enumerate(lst):
            e = g["edges"][i]
            if side in ("left", "right"):
                lo, hi = n["y"] + 14, n["y"] + n["h"] - 14
                py = lo + (hi - lo) * (j + 1) / (k + 1)
                px = n["x"] + (n["w"] if side == "right" else 0)
            else:
                lo, hi = n["x"] + 20, n["x"] + n["w"] - 20
                px = lo + (hi - lo) * (j + 1) / (k + 1)
                py = n["y"] + (0 if side == "top" else n["h"])
            e["p" + end] = (round(px, 1), round(py, 1))
    placed = []
    for e in g["edges"]:
        if e.get("skip"):
            continue
        (x1, y1), (x2, y2) = e["pa"], e["pb"]
        if e["sa"] == "top":
            dy = max(60.0, (y1 - y2) * 0.45)
            c = (x1, y1 - dy, x2, y2 + dy)
        elif e["sa"] == "right" and e["sb"] == "right":
            bulge = 70 + abs(y2 - y1) * 0.15
            c = (x1 + bulge, y1, x2 + bulge, y2)
        else:
            dx = max(50.0, abs(x2 - x1) * 0.45) * (1 if x2 >= x1 else -1)
            c = (x1 + dx, y1, x2 - dx, y2)
        e["d"] = f"M {x1} {y1} C {c[0]:.1f} {c[1]:.1f}, {c[2]:.1f} {c[3]:.1f}, {x2} {y2}"
        def at(t):
            return ((1 - t) ** 3 * x1 + 3 * (1 - t) ** 2 * t * c[0] + 3 * (1 - t) * t * t * c[2] + t ** 3 * x2,
                    (1 - t) ** 3 * y1 + 3 * (1 - t) ** 2 * t * c[1] + 3 * (1 - t) * t * t * c[3] + t ** 3 * y2)
        e["mx"], e["my"] = [round(v, 1) for v in at(0.5)]
        e["lx"] = e["ly"] = None
        if e["label"] and e["layer"] in ("audio", "mod"):
            lw, lh = len(e["label"]) * 9.4 + 14, 26
            for t in (0.5, 0.42, 0.58, 0.34, 0.66, 0.26, 0.74, 0.18, 0.82):
                x, y = at(t)
                box = (x - lw / 2, y - lh / 2, lw, lh)
                if any(hit_box(box, (n["x"] - 3, n["y"] - 3, n["w"] + 6, n["h"] + 6)) for n in nodes.values()):
                    continue
                if any(hit_box(box, b) for b in placed):
                    continue
                placed.append(box)
                e["lx"], e["ly"] = round(x, 1), round(y, 1)
                break
    lanes = [{"x": COL_X[i] - 8, "w": COL_W[i] + 16, "title": t} for i, t in
             enumerate(["Sources, clock, storage", "Voices", "Strips + sends", "Buses + send FX", "Master + out"])]
    return {"nodes": list(nodes.values()), "edges": [e for e in g["edges"] if not e.get("skip")], "width": width,
            "height": height, "lanes": lanes, "ui_top": ybot + 30}


# ----------------------------------------------------------------------------------------------------------
# the page
# ----------------------------------------------------------------------------------------------------------

HTML_TEMPLATE = r'''<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Breakage Signal Graph</title>
<style>
:root {
  --bg: #0b0e14; --panel: #141a26; --panel2: #1b2333; --border: #3a4660;
  --text: #f4f7fc; --text2: #dde5f0; --muted: #c3cedd;
  --err: #ff6b6b; --warn: #fcd34d; --ok: #5eead4; --info: #93c5fd; --accent: #60a5fa;
}
* { box-sizing: border-box; }
html, body { margin: 0; background: var(--bg); color: var(--text);
  font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, sans-serif;
  font-size: 17px; line-height: 1.45; -webkit-font-smoothing: antialiased; }
header { position: sticky; top: 0; z-index: 20; background: var(--panel); border-bottom: 2px solid var(--border);
  padding: 12px 16px; display: flex; flex-wrap: wrap; gap: 12px 18px; align-items: center; }
header h1 { margin: 0; font-size: 24px; font-weight: 800; letter-spacing: 0.3px; }
.meta { font-size: 16px; color: var(--muted); }
.tabs { display: flex; gap: 6px; flex-wrap: wrap; }
.tabs button, .chip, .zoom button { font: inherit; font-size: 17px; font-weight: 700; color: var(--text);
  background: var(--panel2); border: 2px solid var(--border); border-radius: 9px; padding: 7px 14px; cursor: pointer; }
.tabs button.on { background: #1d4ed8; border-color: #93c5fd; }
.chip.off { opacity: 0.55; text-decoration: line-through; }
.pills { display: flex; gap: 8px; flex-wrap: wrap; }
.pill { font-size: 16px; font-weight: 800; padding: 4px 11px; border-radius: 999px; border: 2px solid; }
.pill.err { color: var(--err); border-color: var(--err); } .pill.warn { color: var(--warn); border-color: var(--warn); }
.pill.ok { color: var(--ok); border-color: var(--ok); } .pill.info { color: var(--info); border-color: var(--info); }
.view { display: none; } .view.on { display: block; }
.bar { display: flex; flex-wrap: wrap; gap: 10px 16px; align-items: center; padding: 10px 16px; background: #10151f;
  border-bottom: 1px solid var(--border); font-size: 16px; }
.leg { display: inline-flex; align-items: center; gap: 8px; color: var(--text2); font-weight: 600; }
.leg i { display: inline-block; width: 34px; height: 0; border-top-style: solid; }
.stage { overflow: auto; }
svg { display: block; }
.lane-t { fill: #e2e8f0; font-size: 18px; font-weight: 800; letter-spacing: 0.6px; }
.n-t { fill: #ffffff; font-size: 18px; font-weight: 800; }
.n-l { fill: #e6edf7; font-size: 16px; font-weight: 500; }
.n-c { font-size: 16px; font-weight: 800; }
.node { cursor: pointer; } .node.dim { opacity: 0.25; } .node rect.b { stroke-width: 2.5; }
.node.sel rect.b { stroke: #fff; stroke-width: 4; }
.edge { fill: none; stroke-linecap: round; } .edge.dim { opacity: 0.08; } .edge.hi { opacity: 1 !important; }
.e-bg { fill: #0b0e14; stroke-width: 1.5; } .e-t { font-size: 16px; font-weight: 800; fill: #f4f7fc; }
.pin circle { stroke: #0b0e14; stroke-width: 2; } .pin text { font-size: 15px; font-weight: 900; fill: #0b0e14; text-anchor: middle; dominant-baseline: central; }
#insp { position: fixed; right: 14px; top: 120px; width: 470px; max-height: calc(100vh - 140px); overflow: auto;
  background: #121927; border: 3px solid var(--accent); border-radius: 12px; padding: 14px 16px; display: none; z-index: 30;
  box-shadow: 0 10px 40px rgba(0,0,0,0.6); }
#insp h3 { margin: 0 0 6px; font-size: 21px; } #insp .x { float: right; }
#insp ul { margin: 6px 0 8px 20px; padding: 0; } #insp li { margin: 3px 0; }
code, .ref { font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 16px; color: #bfe3ff; }
.wrap { padding: 18px 20px 60px; max-width: 1580px; }
h2 { font-size: 23px; margin: 22px 0 10px; } h3 { font-size: 19px; margin: 16px 0 8px; }
table { border-collapse: collapse; width: 100%; font-size: 16px; margin-bottom: 14px; }
th, td { text-align: left; vertical-align: top; padding: 8px 10px; border-bottom: 1px solid var(--border); }
th { color: var(--muted); font-size: 16px; text-transform: uppercase; letter-spacing: 0.4px; background: #121826; position: sticky; top: 66px; }
td.y { color: var(--ok); font-weight: 800; } td.n { color: var(--err); font-weight: 800; } td.m { color: var(--warn); font-weight: 800; }
.card { background: var(--panel2); border: 2px solid var(--border); border-left: 8px solid var(--info); border-radius: 10px;
  padding: 12px 14px; margin: 10px 0; }
.card.err { border-left-color: var(--err); } .card.warn { border-left-color: var(--warn); } .card.ok { border-left-color: var(--ok); }
.card .t { font-size: 19px; font-weight: 800; } .card .id { font-weight: 900; margin-right: 8px; }
.card p { margin: 6px 0 0; color: var(--text2); } .fix { color: #a7f3d0; font-weight: 700; }
.grid2 { display: grid; grid-template-columns: repeat(auto-fit, minmax(620px, 1fr)); gap: 0 26px; }
</style>
</head>
<body>
<header>
  <h1>BREAKAGE SIGNAL GRAPH</h1>
  <span class="meta" id="meta"></span>
  <div class="tabs">
    <button data-v="graph" class="on">Graph</button><button data-v="controls">Controls</button>
    <button data-v="remote">Remote + storage</button><button data-v="audit">Audit</button>
  </div>
  <div class="pills" id="pills"></div>
</header>

<section class="view on" id="v-graph">
  <div class="bar">
    <span class="chip" data-l="audio">Audio</span><span class="chip" data-l="mod">LFO + links</span>
    <span class="chip" data-l="clock">Clock</span><span class="chip off" data-l="ctl">Panel + remote</span>
    <span class="leg"><i style="border-top-width:6px;border-color:#e2e8f0"></i>stereo</span>
    <span class="leg"><i style="border-top-width:3px;border-color:#e2e8f0"></i>mono</span>
    <span class="leg"><i style="border-top:3px dashed #e879f9"></i>LFO / link</span>
    <span class="leg"><i style="border-top:3px dotted #cbd5e1"></i>clock</span>
    <span class="leg"><i style="border-top:3px dashed #fbbf24"></i>panel / remote</span>
    <span class="leg"><i style="border-top:4px dashed #ff6b6b"></i>not found in code</span>
    <span class="zoom"><button data-z="1">100%</button> <button data-z="1.25">125%</button> <button data-z="1.5">150%</button></span>
  </div>
  <div class="stage" id="stage"><svg id="svg"></svg></div>
</section>
<section class="view" id="v-controls"><div class="wrap" id="controls"></div></section>
<section class="view" id="v-remote"><div class="wrap" id="remote"></div></section>
<section class="view" id="v-audit"><div class="wrap" id="audit"></div></section>
<div id="insp"></div>

<script>
const D = __DATA_JSON__;
const NS = "http://www.w3.org/2000/svg";
const G = D.graph;
let layers = { audio: true, mod: true, clock: true, ctl: false }, sel = null, selInv = null, zoom = 1;
const esc = s => String(s == null ? "" : s).replace(/[&<>"]/g, c => ({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]));
const byId = Object.fromEntries(G.nodes.map(n => [n.id, n]));
const LCOL = { mod: "#e879f9", clock: "#cbd5e1", ctl: "#fbbf24" };

function el(t, a = {}, txt) { const e = document.createElementNS(NS, t); for (const k in a) e.setAttribute(k, a[k]); if (txt != null) e.textContent = txt; return e; }

function draw() {
  const svg = document.getElementById("svg");
  svg.innerHTML = "";
  svg.setAttribute("viewBox", `0 0 ${G.width} ${G.height}`);
  svg.setAttribute("width", G.width * zoom); svg.setAttribute("height", G.height * zoom);
  const defs = el("defs");
  const cols = new Set(G.edges.map(e => e.color || colorOf(e)).concat(["#ff6b6b"]));
  for (const c of cols) {
    const m = el("marker", { id: "a" + c.slice(1), viewBox: "0 0 10 10", refX: "9", refY: "5", markerWidth: "5", markerHeight: "5", orient: "auto-start-reverse" });
    m.appendChild(el("path", { d: "M0 0 L10 5 L0 10 z", fill: c })); defs.appendChild(m);
  }
  svg.appendChild(defs);
  for (const l of G.lanes) {
    svg.appendChild(el("rect", { x: l.x, y: 10, width: l.w, height: G.ui_top - 20, rx: 12, fill: "rgba(255,255,255,0.025)", stroke: "#2b3548", "stroke-width": 1.5 }));
    svg.appendChild(el("text", { x: l.x + 12, y: 42, class: "lane-t" }, l.title.toUpperCase()));
  }
  svg.appendChild(el("text", { x: 20, y: G.ui_top + 26, class: "lane-t" }, "THE PANEL: SECTIONS (BUTTON), THEIR KEYS AND KNOBS"));
  const inv = selInv ? D.invariants.find(x => x.id === selInv) : null;
  let hi = null;
  if (sel) { hi = new Set([sel]); for (const e of G.edges) { if (e.from === sel) hi.add(e.to); if (e.to === sel) hi.add(e.from); } }
  else if (inv && inv.nodes.length) hi = new Set(inv.nodes);
  const gE = el("g"), gL = el("g"), gN = el("g");
  for (const e of G.edges) {
    if (!layers[e.layer] && !(sel && (e.from === sel || e.to === sel))) continue;
    const c = e.found ? (e.color || colorOf(e)) : "#ff6b6b";
    const on = hi ? (sel ? (e.from === sel || e.to === sel) : (hi.has(e.from) && hi.has(e.to))) : true;
    const w = e.layer === "audio" ? (e.stereo ? 5.5 : 2.8) : (e.layer === "ctl" ? 2 : 2.4);
    const p = el("path", { d: e.d, class: "edge" + (hi ? (on ? " hi" : " dim") : ""), stroke: c, "stroke-width": w,
      "marker-end": `url(#a${c.slice(1)})`, opacity: e.layer === "ctl" && !hi ? 0.5 : (e.layer === "clock" && !hi ? 0.6 : 0.95) });
    if (!e.found) p.setAttribute("stroke-dasharray", "10 7");
    else if (e.layer === "mod") p.setAttribute("stroke-dasharray", "9 6");
    else if (e.layer === "clock") p.setAttribute("stroke-dasharray", "2 6");
    else if (e.layer === "ctl") p.setAttribute("stroke-dasharray", "7 6");
    p.appendChild(el("title", {}, `${byId[e.from].title} -> ${byId[e.to].title}${e.label ? " (" + e.label + ")" : ""}${e.note ? ": " + e.note : ""}${e.ref ? "  " + e.ref : ""}`));
    gE.appendChild(p);
    const lx = e.lx != null ? e.lx : (hi && on ? e.mx : null), ly = e.ly != null ? e.ly : e.my;
    if (e.label && lx != null && (!hi || on)) {
      const tw = e.label.length * 9.4 + 14;
      gL.appendChild(el("rect", { x: lx - tw / 2, y: ly - 13, width: tw, height: 26, rx: 6, class: "e-bg", stroke: c }));
      gL.appendChild(el("text", { x: lx, y: ly + 6, "text-anchor": "middle", class: "e-t" }, e.label));
    }
  }
  for (const n of G.nodes) {
    const invs = D.invariants.filter(x => x.nodes.includes(n.id) && (x.sev === "err" || x.sev === "warn"));
    const bad = n.refs.length === 0 || invs.some(x => x.sev === "err");
    const g = el("g", { class: "node" + (hi && !hi.has(n.id) ? " dim" : "") + (sel === n.id ? " sel" : "") });
    g.addEventListener("click", ev => { ev.stopPropagation(); selInv = null; sel = sel === n.id ? null : n.id; draw(); inspect(); });
    g.appendChild(el("rect", { x: n.x, y: n.y, width: n.w, height: n.h, rx: 10, class: "b", fill: "#151c2b", stroke: bad ? "#ff6b6b" : n.color }));
    g.appendChild(el("rect", { x: n.x + 2, y: n.y + 2, width: 8, height: n.h - 4, rx: 3, fill: n.color }));
    let y = n.y + 28;
    for (const t of n.wrapped_title) { g.appendChild(el("text", { x: n.x + 20, y, class: "n-t" }, t)); y += 21; }
    y += 4;
    for (const t of n.wrapped) { g.appendChild(el("text", { x: n.x + 20, y, class: "n-l" }, t)); y += 21; }
    if (n.core) {
      const cc = n.core.startsWith("CPU1") ? "#c4b5fd" : n.core.includes("+") ? "#f9a8d4" : "#7dd3fc";
      g.appendChild(el("rect", { x: n.x + 18, y: y - 6, width: n.core.length * 10 + 18, height: 25, rx: 6, fill: "none", stroke: cc, "stroke-width": 2 }));
      g.appendChild(el("text", { x: n.x + 27, y: y + 12, class: "n-c", fill: cc }, n.core));
    }
    invs.slice(0, 3).forEach((x, i) => {
      const pin = el("g", { class: "pin" }), cx = n.x + n.w - 16 - i * 34, cy = n.y + 2;
      pin.appendChild(el("circle", { cx, cy, r: 15, fill: x.sev === "err" ? "#ff6b6b" : "#fcd34d" }));
      pin.appendChild(el("text", { x: cx, y: cy }, x.id));
      g.appendChild(pin);
    });
    g.appendChild(el("title", {}, n.refs.join("  ")));
    gN.appendChild(g);
  }
  svg.appendChild(gE); svg.appendChild(gN); svg.appendChild(gL);
}
function colorOf(e) { return e.layer === "audio" ? (byId[e.from].kind === "ctl" ? "#fbbf24" : byId[e.from].color) : LCOL[e.layer] || "#e2e8f0"; }

function inspect() {
  const box = document.getElementById("insp");
  if (!sel) { box.style.display = "none"; return; }
  const n = byId[sel];
  const ins = G.edges.filter(e => e.to === n.id), outs = G.edges.filter(e => e.from === n.id);
  const li = (e, o) => `<li>${esc(byId[o].title)}${e.label ? " <b>(" + esc(e.label) + ")</b>" : ""}${e.note ? ": " + esc(e.note) : ""} ${e.ref ? `<span class="ref">${esc(e.ref)}</span>` : '<b style="color:#ff6b6b">not found</b>'}</li>`;
  box.innerHTML = `<button class="chip x" onclick="sel=null;draw();inspect()">Close</button><h3>${esc(n.title)}</h3>
    ${n.core ? `<div><b>Core:</b> ${esc(n.core)}</div>` : ""}
    <div>${n.refs.map(r => `<div class="ref">${esc(r)}</div>`).join("")}</div>
    <ul>${n.lines.map(l => `<li>${esc(l)}</li>`).join("")}</ul>
    ${n.detail ? `<p>${esc(n.detail)}</p>` : ""}
    ${ins.length ? `<b>In (${ins.length})</b><ul>${ins.map(e => li(e, e.from)).join("")}</ul>` : ""}
    ${outs.length ? `<b>Out (${outs.length})</b><ul>${outs.map(e => li(e, e.to)).join("")}</ul>` : ""}`;
  box.style.display = "block";
}

const T = (head, rows) => `<table><thead><tr>${head.map(h => `<th>${esc(h)}</th>`).join("")}</tr></thead><tbody>${rows.join("")}</tbody></table>`;
const yn = (v, y = "yes", n = "NO") => v === null || v === undefined ? `<td>-</td>` : (v ? `<td class="y">${y}</td>` : `<td class="n">${n}</td>`);
const R = r => r ? `<span class="ref">${esc(r)}</span>` : `<b style="color:#ff6b6b">not found</b>`;

function controls() {
  let h = `<h2>Knobs per page</h2><p>Parsed from <code>KN[NPG][4]</code> (${R(D.kn_ref)}), <code>KN_MIX_TBL</code> and the LFO's route-dependent CUT / REZ. "Read" means something past the UI (the render, an engine, the main loop) reads the value; "saved" means <code>pre_take</code> writes it to presets.</p>`;
  const order = ["SC_MAIN"].concat(D.sel_ring.filter(s => s !== "SC_MAIN"), Object.keys(D.sections).filter(s => !D.sel_ring.includes(s)));
  for (const sc of order) {
    const s = D.sections[sc]; if (!s) continue;
    const rows = [];
    for (const pg of s.pages) {
      const ks = D.knobs.filter(k => k.page === pg);
      if (!ks.length) { rows.push(`<tr><td><b>${esc(D.page_title[pg] || pg)}</b></td><td colspan="6">(a view: the knobs work its first page)</td></tr>`); continue; }
      for (const k of ks) rows.push(`<tr><td><b>${esc(D.page_title[pg] || pg)}</b></td><td>K${k.k} <b>${esc(k.name || "")}</b>${k.via ? `<br><span class="meta">${esc(k.via)}</span>` : ""}</td><td><code>${esc(k.target)}</code></td><td>${esc(k.range)}</td><td>${esc(k.node || "-")}</td>${yn(k.read)}${yn(k.saved)}<td>${R(k.read_ref)}</td></tr>`);
    }
    h += `<h3>${esc(sc === "SC_MAIN" ? "HOME" : D.page_title[s.first] || sc)} <span class="meta">button ${esc(s.button)}, EDIT next ${esc(s.next)}, hint "${esc(s.hint)}"</span></h3>` +
      T(["Page", "Knob", "Sets", "Range / list", "Node", "Read", "Saved", "Read at"], rows);
  }
  h += `<h2>Keys</h2>` + T(["Section", "White + black keys play"], Object.entries(D.key_part).map(([s, p]) => `<tr><td>${esc(s)}</td><td>${esc(p)}</td></tr>`)
    .concat([`<tr><td>others</td><td>${esc(D.key_default)} (${R(D.key_part_ref)})</td></tr>`, `<tr><td>SC_MIX</td><td>white 1..${D.parts.length}: mute MIX_ORD strips ${R(D.mix_mute_ref)}</td></tr>`]));
  h += `<h2>Buttons</h2>` + T(["Button", "Handled at"], D.buttons_all.map(b => `<tr><td><b>${esc(b)}</b></td><td>${D.buttons[b] ? R(D.buttons[b]) : (b === "B_FX" || b === "B_LFO" || b === "B_GLO" ? "via SEC[].button " + R(D.buttons["SEC[].button"]) : '<b style="color:#fcd34d">no handler (dark)</b>')}</td></tr>`));
  h += `<h2>Encoders</h2>` + T(["Encoder", "Read at"], D.encoders_all.map(e => `<tr><td><b>${esc(e)}</b></td><td>${R(D.encoders[e])}</td></tr>`));
  h += `<p>SELECT ring: ${D.sel_ring.map(esc).join(" &rarr; ")} ${R(D.sel_ring_ref)}. ENV opens: ${Object.entries(D.env_page).map(([a, b]) => esc(a + " " + b)).join(", ")}. OCT moves: ${Object.entries(D.oct_part).map(([a, b]) => esc(a + " " + b)).join(", ")}.</p>`;
  h += `<h2>PRESET encoder</h2>` + T(["Where", "Does", "At"], D.preset_turn.map(x => `<tr><td><code>${esc(x.cond)}</code></td><td><code>${esc(x.act)}</code></td><td>${R(x.ref)}</td></tr>`));
  document.getElementById("controls").innerHTML = h;
}

function remote() {
  let h = `<h2>SysEx commands (F0 7D 57 cmd .. F7)</h2>` + T(["Cmd", "Min len", "Does", "At"], D.sysex.map(c => `<tr><td><b>${esc(c.code)}</b></td><td>${esc(c.min || "-")}</td><td><code>${esc(c.act)}</code></td><td>${R(c.ref)}</td></tr>`));
  h += `<h3>0x55 what a v (applied in the main loop)</h3>` + T(["what", "guard", "does", "at"], D.sysex55.map(c => `<tr><td>${esc(c.w)}</td><td><code>${esc(c.guard)}</code></td><td><code>${esc(c.act)}</code></td><td>${R(c.ref)}</td></tr>`));
  h += `<h3>0x51 knob k value+64</h3>` + T(["k", "sets", "at"], D.sysex51.map(c => `<tr><td>${esc(c.k)}</td><td><code>${esc(c.var)}</code></td><td>${R(c.ref)}</td></tr>`));
  h += `<h2>USB break-bank upload (cmd ${esc(D.usb_cmd)})</h2><p>Header at ${esc(D.bank_hdr)}; data regions ${esc(D.bank_regions.join(", "))}. Browser: ${R(D.web_ref)}.</p>` +
    T(["Step", "At"], D.usb_steps.map(s => `<tr><td>${esc(s.what)}</td><td>${R(s.ref)}</td></tr>`));
  h += `<h2>MIDI clock</h2><p>In: ${esc(D.clock_in.join(", "))}. Out: ${D.clock_out.length ? esc(D.clock_out.join(", ")) : "nothing (the firmware sends no clock and no notes)"}. Internal tempo ${esc(D.int_bpm_range)} BPM.</p>`;
  h += `<h2>Presets (BRG1 records)</h2><p>Blocks: ${esc(D.preset_blocks.join(", "))}. ${D.nslot} scene slots; LOAD at ${esc(D.slot_q.join(" / "))}; kept in flash ${D.autosave_ms} ms after the transport stops.</p>` +
    T(["PB_GLOBAL field", "Saved (pre_take)", "Loaded (pre_put)"], D.preset_fields.map(f => `<tr><td><code>${esc(f.field)}</code></td><td>${R(f.saved)}</td><td>${f.loaded ? R(f.loaded) : (f.field === "PG_BPM" ? "own branch (2 bytes)" : '<b style="color:#fcd34d">no branch</b>')}</td></tr>`));
  h += `<h2>Cores</h2><p>fm1.toml: cpu2 = ${esc(D.toml.cpu2)}, cpu2_fallback = ${esc(D.toml.cpu2_fallback)}, o2 = ${esc(D.toml.o2)} (dsp_o2.c includes ${esc(D.o2_files.join(", "))}).</p>` +
    T(["CPU1 job runs", "At"], D.c1_calls.map(c => `<tr><td>${esc(c.what)}</td><td>${R(c.ref)}</td></tr>`)) +
    T(["Dispatch", "At"], D.dispatch.map(c => `<tr><td>plat_cpu2_run(${esc(c.fn)})</td><td>${R(c.ref)}</td></tr>`)) +
    T(["Fallback (CPU0 runs it)", "At"], D.fallbacks.map(c => `<tr><td>${esc(c.fn)}()</td><td>${R(c.ref)}</td></tr>`));
  document.getElementById("remote").innerHTML = h;
}

function audit() {
  let h = `<h2>Invariants</h2>`;
  for (const x of D.invariants) h += `<div class="card ${x.sev}" onclick="pickInv('${x.id}')"><span class="id">${x.id}</span><span class="t">${esc(x.title)}</span> <span class="pill ${x.sev}">${x.sev.toUpperCase()}</span><p>${esc(x.desc)}</p>${x.refs.length ? `<p>${x.refs.map(R).join(" ")}</p>` : ""}${x.fix ? `<p class="fix">${esc(x.fix)}</p>` : ""}</div>`;
  h += `<h2>Findings in the code</h2>`;
  for (const f of D.findings) h += `<div class="card ${f.sev}"><span class="t">${esc(f.title)}</span> <span class="pill ${f.sev}">${esc(f.kind)}</span><p>${esc(f.text)}</p><p>${R(f.ref)}</p></div>`;
  const b1 = D.b1, b2 = D.b2, rows = [["HPF", "hpf"], ["TIGHT gate", "tight"], ["Whole PITCH", "pitch"], ["OCT -/+", "oct"], ["PAN", "pan"], ["BARS", "bars"], ["XFADE", "xfade"], ["FIT", "fit"], ["NUDGE", "nudge"], ["S950 voice", "s9"], ["PITCH lane", "lane"], ["TAIL", "tail"]];
  h += `<h2>Break 1 vs Break 2</h2>` + T(["Capability", "Break 1", "Break 2"], rows.map(([a, k]) => `<tr><td>${a}</td>${yn(b1[k])}${yn(b2[k], "yes", "no")}</tr>`).concat([`<tr><td>Interpolation</td><td>${esc(D.brk.clean)} (CLEAN)</td><td>${esc(D.brk.b2_interp)}</td></tr>`]));
  h += `<h2>Evidence probes (${D.probes.length})</h2>` + T(["Path", "Found at"], D.probes.map(p => `<tr><td>${esc(p.what)}</td><td>${R(p.ref)}</td></tr>`));
  document.getElementById("audit").innerHTML = h;
}
function pickInv(id) { selInv = selInv === id ? null : id; sel = null; show("graph"); draw(); inspect(); }

function show(v) {
  document.querySelectorAll(".view").forEach(x => x.classList.toggle("on", x.id === "v-" + v));
  document.querySelectorAll(".tabs button").forEach(b => b.classList.toggle("on", b.dataset.v === v));
  if (location.hash !== "#" + v) history.replaceState(null, "", "#" + v);
  if (v !== "graph") document.getElementById("insp").style.display = "none";
}
document.querySelectorAll(".tabs button").forEach(b => b.onclick = () => show(b.dataset.v));
document.querySelectorAll(".chip[data-l]").forEach(c => c.onclick = () => { layers[c.dataset.l] = !layers[c.dataset.l]; c.classList.toggle("off", !layers[c.dataset.l]); draw(); });
document.querySelectorAll(".zoom button").forEach(b => b.onclick = () => { zoom = +b.dataset.z; draw(); });
document.getElementById("stage").addEventListener("click", () => { sel = null; selInv = null; draw(); inspect(); });
const cnt = s => D.invariants.filter(x => x.sev === s).length;
document.getElementById("pills").innerHTML = ["err", "warn", "ok", "info"].map(s => cnt(s) ? `<span class="pill ${s}">${cnt(s)} ${s.toUpperCase()}</span>` : "").join("");
document.getElementById("meta").textContent = `read from ${D.sources.length} files, ${D.generated_at}`;
draw(); controls(); remote(); audit();
show((location.hash || "#graph").slice(1));
</script>
</body>
</html>
'''


def detect_repo_root() -> Path:
    here = Path(__file__).resolve()
    for p in [Path.cwd()] + list(here.parents):
        if (p / "app" / "app.c").is_file() and (p / "shared").is_dir():
            return p
    return here.parents[3]


def main() -> int:
    ap = argparse.ArgumentParser(description="Read the Breakage firmware and render its signal graph.")
    root = detect_repo_root()
    ap.add_argument("--repo", type=Path, default=root, help="Breakage repository root (holds app/ and shared/)")
    ap.add_argument("--app", type=Path, default=None, help="(kept for compatibility) path to app/app.c: its repo is used")
    ap.add_argument("--out", type=Path, default=None, help="Output HTML (default <repo>/tools/signal_graph.html)")
    ap.add_argument("--strict", action="store_true", help="Exit 1 if any ERR invariant fails")
    ap.add_argument("--open", action="store_true", help="Open the page in Google Chrome")
    ap.add_argument("--json", type=Path, default=None, help="Also write the extracted data as JSON")
    args = ap.parse_args()
    repo_root = (args.app.resolve().parents[1] if args.app else args.repo.resolve())
    out = args.out or repo_root / "tools" / "signal_graph.html"

    repo = Repo(repo_root)
    a = Analysis(repo)
    d = a.run()
    doc_findings(a, d)
    g = layout(d.pop("graph"))
    d["graph"] = g
    srcs = sorted(set([p["file"] for p in d["probes"]] + [APP, APPH, TOML, WEB, BRKH, LOOMH, MCLK, "app/bass_data.h",
                                                       "app/stab_data.h", "app/sfx_data.h", "app/break_vars.h"]))
    d["sources"] = [s for s in srcs if repo.has(s)]
    d["generated_at"] = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
    d["source_root"] = "."   # paths in the page are relative to the repo root
    blob = json.dumps(d, default=str)
    if str(repo_root) in blob:
        blob = blob.replace(str(repo_root) + "/", "").replace(str(repo_root), ".")
    html = HTML_TEMPLATE.replace("__DATA_JSON__", blob.replace("</", "<\\/"))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(html, encoding="utf-8")
    if args.json:
        args.json.write_text(json.dumps(d, indent=1, default=str), encoding="utf-8")

    inv = d["invariants"]
    cnt = {s: sum(1 for x in inv if x["sev"] == s) for s in ("ok", "info", "warn", "err")}
    try:
        shown = out.resolve().relative_to(repo_root)
    except ValueError:
        shown = out
    print(f"Breakage Signal Graph -> {shown}")
    print(f"Summary: {cnt['ok']} OK, {cnt['info']} INFO, {cnt['warn']} WARN, {cnt['err']} ERR  "
          f"({len(g['nodes'])} nodes, {len(g['edges'])} edges, {len(d['probes'])} probes, {len(d['knobs'])} knob targets)")
    for x in inv:
        print(f"  [{x['sev'].upper():4s}] {x['id']:<3} {x['title']}")
        if x["sev"] in ("warn", "err"):
            print(f"         {x['desc'][:400]}")
    if d["findings"]:
        print(f"Findings ({len(d['findings'])}):")
        for f in d["findings"]:
            print(f"  [{f['sev'].upper():4s}] {f['title']}  ({f['ref']})")
    if args.open:
        url = f"file://{out.resolve()}"
        try:
            urllib.request.urlopen("http://127.0.0.1:8787/signal_graph.html", timeout=0.4)
            url = "http://127.0.0.1:8787/signal_graph.html"
        except Exception:
            pass
        subprocess.run(["open", "-a", "Google Chrome", url], check=False)
    return 1 if (args.strict and cnt["err"] > 0) else 0


if __name__ == "__main__":
    sys.exit(main())
