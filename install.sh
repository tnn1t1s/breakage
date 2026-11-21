#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Zero-compiler Breakage installer for M-VAVE FM-1:
#   ./install.sh [path/to/breakage.fwsc]
# 1. Flashes a prebuilt breakage.fwsc over USB-MIDI (if provided or present in build-out/).
# 2. Runs the interactive break-bank setup (Rhythm-Lab free breaks with approval prompt and/or
#    your own local WAV/MP3 breaks) and uploads the 16-break bank directly to FM-1 flash.
set -eu
cd "$(dirname "$0")"

run_py() {
  if command -v uv >/dev/null 2>&1; then
    uv run -q --with mido --with python-rtmidi python "$@"
  else
    python3 "$@"
  fi
}

FW="${1:-}"
if [ -z "$FW" ]; then
  for cand in build-out/breakage*.fwsc app/build/breakage*.fwsc; do
    if [ -f "$cand" ]; then FW="$cand"; break; fi
  done
fi

if [ -n "$FW" ] && [ -f "$FW" ]; then
  echo "== Step 1/2: Flash Breakage firmware ($FW)"
  printf "Flash %s to the connected FM-1 now? [y/N]: " "$FW"
  read -r yn
  case "$yn" in
    y|Y|yes|YES) run_py base/tools/fm1_install.py "$FW" --yes ;;
    *) echo "Skipping firmware flash." ;;
  esac
else
  echo "== Step 1/2: No local .fwsc passed; assuming Breakage is already flashed on your FM-1."
  echo "   (To flash firmware too, pass: ./install.sh /path/to/breakage.fwsc)"
fi

echo ""
echo "== Step 2/2: Build and upload your 16-break bank"
run_py tools/breakage_bank.py setup --push
