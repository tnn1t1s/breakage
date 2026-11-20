#!/bin/sh
# Breakage simulator tests: every script here, each into OUT/NAME/; a failed "expect" fails the run.
#   app/tests/run.sh OUT [BASE]     with BASE (an earlier run's OUT): every screen and wav must be identical
set -e
cd "$(dirname "$0")/../.."
OUT=${1:?OUT}; BASE=$2
DYLD_LIBRARY_PATH=/opt/homebrew/lib uv run -q --with pillow python base/tools/build.py app --host >/dev/null
fail=0
for s in app/tests/*.txt; do
  n=$(basename "$s" .txt); mkdir -p "$OUT/$n"
  if ! app/build/host/breakage_host "$s" "$OUT/$n" > "$OUT/$n/log.txt" 2>&1 || grep -q FAIL "$OUT/$n/log.txt"; then
    echo "FAIL $n:"; grep FAIL "$OUT/$n/log.txt" | head -5; fail=1
  else
    echo "ok   $n ($(grep -c ' ok ' "$OUT/$n/log.txt") checks)"
  fi
done
if [ -n "$BASE" ]; then   # (the main page's CPU line, rows 102..117, is the host's timing: left out)
  uv run -q --with pillow python - "$BASE" "$OUT" <<'PY' || fail=1
import pathlib, sys
from PIL import Image
base, out = map(pathlib.Path, sys.argv[1:])
bad = 0
for f in sorted(list(base.rglob("*.png")) + list(base.rglob("*.wav"))):
    g = out / f.relative_to(base)
    if f.suffix == ".wav":
        same = g.exists() and f.read_bytes() == g.read_bytes()
    else:
        a, b = Image.open(f).convert("RGB"), Image.open(g).convert("RGB") if g.exists() else None
        if b is not None and "main" in f.name:
            for im in (a, b):
                im.paste((0, 0, 0), (0, 102, 240, 118))
        same = b is not None and a.tobytes() == b.tobytes()
    if not same:
        print("differs:", f.relative_to(base)); bad += 1
print("identical to the base: every screen and wav" if not bad else f"{bad} differ")
sys.exit(1 if bad else 0)
PY
fi
exit $fail
