#!/bin/sh
# Build Breakage (current working tree + gitignored app/*.h) on hetzner-ax41.
#   tools/hetz_build_submit.sh [OUTDIR]   -> OUTDIR/breakage.fwsc
set -eu
cd "$(dirname "$0")/.."
OUT="${1:-build-out}"
BASE_COMMIT=$(git submodule status base | awk '{sub(/^[-+ ]/, "", $1); print $1}')
XD=$(mktemp -d)
EXCLUDES=""
if [ "${NO_BUILTIN_BREAKS:-0}" = "1" ]; then
  EXCLUDES="--exclude=app/breaks.h"
fi
# shellcheck disable=SC2086
COPYFILE_DISABLE=1 tar czf "$XD/bundle.tgz" \
  --exclude='app/build' \
  --exclude='app/hits.h' \
  --exclude='__pycache__' \
  --exclude='*.pyc' \
  --exclude='.DS_Store' \
  $EXCLUDES \
  app shared tools build.sh
BUNDLE_SHA=$(shasum -a 256 "$XD/bundle.tgz" | cut -d' ' -f1)
TS_IP=$(tailscale ip -4 2>/dev/null || /Applications/Tailscale.app/Contents/MacOS/Tailscale ip -4)
PORT=$((20000 + $$ % 10000))
python3 -m http.server "$PORT" --bind "$TS_IP" --directory "$XD" >/dev/null 2>&1 &
SRV_PID=$!
trap 'kill $SRV_PID 2>/dev/null; rm -rf "$XD"' EXIT
BUNDLE_URL="http://$TS_IP:$PORT/bundle.tgz"
JOB=$(mktemp)
{ echo "BASE_COMMIT=$BASE_COMMIT"; echo "BUNDLE_URL=$BUNDLE_URL"; echo "BUNDLE_SHA=$BUNDLE_SHA"; echo "DIS_FN='${DIS_FN:-}'"; echo "RELEASE='${RELEASE:-}'"; echo "SITE='${SITE:-}'"; echo "WEB_ONLY='${WEB_ONLY:-}'"
  cat tools/hetz_build.sh; } > "$JOB"
FETCH=out.fwsc.b64; [ -n "${WEB_ONLY:-}" ] && FETCH=emu.tgz.b64
python3 tools/hetz_run.py "$JOB" --fetch $FETCH ${SITE:+site.tgz.b64} --out "$OUT" --cpus 4 --mem 8192 --timeout 3600 ${HETZ_ROLE:+--role "$HETZ_ROLE"}
rm -f "$JOB"
grep -E '^(== |OUT |[0-9a-f]{64} )|raqm|error|Error' "$OUT/stdout" || true
if [ -n "${WEB_ONLY:-}" ]; then
  mkdir -p "$OUT/emu" && base64 -d < "$OUT/emu.tgz.b64" | tar xzf - -C "$OUT/emu" && echo "emu: $OUT/emu"
  exit 0
fi
NAME=$(sed -n 's/^OUT \([^ ]*\) .*/\1/p' "$OUT/stdout")
base64 -d < "$OUT/out.fwsc.b64" > "$OUT/$NAME"
shasum -a 256 "$OUT/$NAME"
if [ -n "${SITE:-}" ] && [ -f "$OUT/site.tgz.b64" ]; then
  mkdir -p "$OUT/site" && base64 -d < "$OUT/site.tgz.b64" | tar xzf - -C "$OUT/site" && echo "site: $OUT/site"
fi
