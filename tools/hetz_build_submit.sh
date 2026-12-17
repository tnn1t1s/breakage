#!/bin/sh
# Build Breakage (current working tree + gitignored app/*.h) as a cue job on a linux/amd64 machine (tools/cue_run.py).
#   tools/hetz_build_submit.sh [OUTDIR]   -> OUTDIR/breakage.fwsc
set -eu
cd "$(dirname "$0")/.."
[ -n "${SITE:-}" ] && [ -z "${RELEASE:-}" ] && { echo "SITE=1 needs RELEASE (the site names the firmware after it)" >&2; exit 2; }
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
trap 'rm -rf "$XD"' EXIT
JOB=$(mktemp)
{ echo "BASE_COMMIT=$BASE_COMMIT"; echo 'BUNDLE_URL="$SERVE_URL/bundle.tgz"'; echo "BUNDLE_SHA=$BUNDLE_SHA"; echo "DIS_FN='${DIS_FN:-}'"; echo "RELEASE='${RELEASE:-}'"; echo "SITE='${SITE:-}'"; echo "WEB_ONLY='${WEB_ONLY:-}'"
  cat tools/hetz_build.sh; } > "$JOB"
FETCH=out.fwsc.b64; [ -n "${WEB_ONLY:-}" ] && FETCH=emu.tgz.b64
python3 tools/cue_run.py "$JOB" --serve "$XD" --fetch $FETCH ${SITE:+site.tgz.b64} --out "$OUT" --cpus 4 --mem 8192 --timeout 3600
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
