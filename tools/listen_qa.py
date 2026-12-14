#!/usr/bin/env python3
"""Perceptual QA: an isolated listening model describes pattern-sweep takes, blind to the detector (#22).

  uv run --no-project --with numpy --with scipy --with soundfile python tools/listen_qa.py SWEEP OUT \
      --listener ~/Development/audition-listener/listener --codex-home DIR --codex-bin PATH \
      [--takes sfx_01_v0,sfx_02_v0,...]

SWEEP is a tools/pattern_sweep.py output. Each take goes to a fresh, isolated `codex exec` session through the
audition listener harness (tnn1t1s/audition PR #2): one get_clip tool, an audit of every rollout, the clip's
SHA-256 checked at the rollout boundary. The judge sees an opaque file name and the prompt below, never the take's
name, pattern, flags or detector results. Each clip is the take resampled to 24 kHz mono PCM16, its level kept
(no normalising), so the timestamps match the sweep's WAV. Answers are written to OUT/answers.jsonl as each
session ends; reconciling against the detector is a separate step (reconcile_qa.py).

Advisory only: nothing in the firmware or the detector changes on the judge's word alone.
"""
import argparse
import json
import secrets
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly

PROMPTS = {
    "sfx": ("Call get_clip once and listen to the audio clip it returns. It is a synthesized sound effect from a "
            "musical instrument undergoing release testing. Describe what you hear. Identify any audible defects "
            "or unintended artifacts, including their approximate timestamps and severity. Distinguish them from "
            "intentional sound design where possible. If you did not receive playable audio, answer with the "
            "single word abstain."),
    "bass": ("Call get_clip once and listen to the audio clip it returns. It is a synthesized bass line from a "
             "musical instrument undergoing release testing. Describe what you hear. Identify any audible defects "
             "or unintended artifacts, including their approximate timestamps and severity. Distinguish them from "
             "intentional sound design where possible. If you did not receive playable audio, answer with the "
             "single word abstain."),
    "pads": ("Call get_clip once and listen to the audio clip it returns. It is a synthesized pad chord pattern from a "
             "musical instrument undergoing release testing. Describe what you hear. Identify any audible defects "
             "or unintended artifacts, including their approximate timestamps and severity. Distinguish them from "
             "intentional sound design where possible. If you did not receive playable audio, answer with the "
             "single word abstain."),
    "break": ("Call get_clip once and listen to the audio clip it returns. It is a sampled drum break, sliced and "
              "resequenced by a musical instrument undergoing release testing. Describe what you hear. Identify any "
              "audible defects or unintended artifacts, including their approximate timestamps and severity. "
              "Distinguish them from intentional sound design where possible. If you did not receive playable "
              "audio, answer with the single word abstain."),
}


def clip_bytes(wav: Path) -> bytes:
    x, fs = sf.read(wav, always_2d=True)
    m = x.mean(axis=1)
    if fs == 44100:
        m = resample_poly(m, 80, 147)
    z = np.clip(np.round(m * 32767), -32768, 32767).astype(np.int16)
    tmp = Path(tempfile.mktemp(suffix=".wav"))
    sf.write(tmp, z, 24000, subtype="PCM_16")
    b = tmp.read_bytes()
    tmp.unlink()
    return b


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("sweep", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--listener", type=Path, required=True)
    ap.add_argument("--codex-home", type=Path, required=True)
    ap.add_argument("--codex-bin", required=True)
    ap.add_argument("--takes", required=True)
    ap.add_argument("--family", default="sfx")
    o = ap.parse_args()
    sys.path.insert(0, str(o.listener.resolve()))
    import audit                                   # noqa: E402  (the listener harness)
    import run                                     # noqa: E402

    report = {r["name"]: r for r in json.loads((o.sweep / "report.json").read_text())}
    takes = o.takes.split(",")
    out = o.out.resolve()
    (out / "clips").mkdir(parents=True)
    judge_root = Path(tempfile.mkdtemp(prefix="j", dir="/tmp")).resolve()
    catalog = judge_root / f"{secrets.token_hex(8)}.json"
    run.fetch_catalog(o.codex_home, catalog)
    args = run.judge_args(catalog)
    conf = (o.codex_home / "config.toml").read_text() if (o.codex_home / "config.toml").exists() else ""
    for name in ("leafwiki", "mireye-earth"):     # the harness turns these off; a home without them rejects the switch
        if f"[mcp_servers.{name}]" not in conf and f'[mcp_servers."{name}"]' not in conf:
            i = args.index(f"mcp_servers.{name}.enabled=false")
            del args[i - 1:i + 1]
    version = subprocess.run([o.codex_bin, "--version"], capture_output=True, text=True).stdout.strip()

    plan = []
    for t in takes:
        data = clip_bytes(o.sweep / report[t]["wav"])
        clip = out / "clips" / f"{secrets.token_hex(8)}.wav"
        clip.write_bytes(data)
        plan.append({"take": t, "clip": str(clip), "cwd": str(judge_root / secrets.token_hex(8)),
                     "sha256": audit.hashlib.sha256(data).hexdigest()})
    (out / "plan.json").write_text(json.dumps(plan, indent=1))
    order = plan[:]
    secrets.SystemRandom().shuffle(order)
    forbidden = tuple(takes + [str(out), out.name, str(o.sweep.resolve())])
    for p in order:
        sid, rollout, secs, failure = run.run_session(o.codex_bin, o.codex_home, args, Path(p["cwd"]),
                                                      Path(p["clip"]), "audio", PROMPTS[o.family])
        row = {"take": p["take"], "session": sid, "seconds": round(secs, 1), "failure": failure,
               "codex": version}
        if rollout is not None:
            a = audit.check(audit.read(rollout), expect_model=run.MODEL, mode="audio",
                            clip_sha256=p["sha256"], clip_b64=None, forbidden=forbidden)
            row.update(valid=a.valid, problems=a.problems, answer=a.final_answer, error=a.error)
        with (out / "answers.jsonl").open("a") as f:
            f.write(json.dumps(row) + "\n")
        print(f"{p['take']}: {'valid' if row.get('valid') else 'INVALID'} in {secs:.0f}s", flush=True)
    shutil.rmtree(judge_root)


if __name__ == "__main__":
    main()
