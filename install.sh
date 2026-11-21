#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Breakage Agent-First Installer
#
# Prerequisite: Claude Code (`claude`), OpenAI Codex CLI (`codex`), or Antigravity (`agy`).
# No Breakage API keys required -- uses whichever agent CLI you already have installed.
#
# Usage:
#   ./install.sh [--agent claude|codex|agy] [--local-only] [--no-launch]
set -eu
cd "$(dirname "$0")"

REPO_DIR="$(pwd)"
SKILL_SRC="$REPO_DIR/skill"
PREF_AGENT=""
LOCAL_ONLY=0
NO_LAUNCH=0

while [ $# -gt 0 ]; do
  case "$1" in
    --agent) PREF_AGENT="${2:-}"; shift 2 ;;
    --local-only) LOCAL_ONLY=1; shift ;;
    --no-launch) NO_LAUNCH=1; shift ;;
    -h|--help)
      echo "Usage: ./install.sh [--agent claude|codex|agy] [--local-only] [--no-launch]"
      echo "Prerequisite: claude (Claude Code), codex (OpenAI Codex CLI), or agy (Antigravity)."
      exit 0
      ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

HAS_CLAUDE=0; command -v claude >/dev/null 2>&1 && HAS_CLAUDE=1
HAS_CODEX=0;  command -v codex  >/dev/null 2>&1 && HAS_CODEX=1
HAS_AGY=0;    command -v agy    >/dev/null 2>&1 && HAS_AGY=1

if [ "$HAS_CLAUDE" -eq 0 ] && [ "$HAS_CODEX" -eq 0 ] && [ "$HAS_AGY" -eq 0 ]; then
  echo "Breakage requires one supported agent CLI to run the guided install:"
  echo ""
  echo "  - Claude Code:  https://docs.anthropic.com/en/docs/claude-code"
  echo "  - Codex CLI:    https://github.com/openai/codex"
  echo "  - Antigravity:  https://antigravity.google"
  echo ""
  echo "Install any one of (claude, codex, agy) and re-run ./install.sh."
  exit 1
fi

install_skills_into() {
  dst="$1"
  mkdir -p "$dst"
  for s in "$SKILL_SRC"/*; do
    [ -d "$s" ] || continue
    name="$(basename "$s")"
    rm -rf "$dst/$name"
    cp -R "$s" "$dst/$name"
  done
  echo "  installed skills -> $dst"
}

echo "== Breakage Skill Installer"
if [ "$HAS_CLAUDE" -eq 1 ]; then
  install_skills_into "$REPO_DIR/.claude/skills"
  [ "$LOCAL_ONLY" -eq 0 ] && install_skills_into "$HOME/.claude/skills"
fi
if [ "$HAS_CODEX" -eq 1 ] || [ "$HAS_AGY" -eq 1 ]; then
  install_skills_into "$REPO_DIR/.agents/skills"
fi
if [ "$HAS_CODEX" -eq 1 ] && [ "$LOCAL_ONLY" -eq 0 ]; then
  install_skills_into "$HOME/.codex/skills"
fi
if [ "$HAS_AGY" -eq 1 ] && [ "$LOCAL_ONLY" -eq 0 ]; then
  install_skills_into "$HOME/.gemini/config/skills"
fi

# Pick which CLI to launch
AGENT="$PREF_AGENT"
if [ -n "$AGENT" ]; then
  command -v "$AGENT" >/dev/null 2>&1 || { echo "Requested agent '$AGENT' not found in PATH." >&2; exit 1; }
else
  if [ "$HAS_CLAUDE" -eq 1 ]; then AGENT="claude"
  elif [ "$HAS_CODEX" -eq 1 ]; then AGENT="codex"
  else AGENT="agy"
  fi
fi

PROMPT="Use the breakage-install skill to set up Breakage firmware and a 16-break bank on my M-VAVE FM-1."

echo ""
echo "Installed Breakage skills (breakage-install, breakage-breaks, breakage-presets)."
echo "Detected agent CLI: $AGENT"
echo ""

if [ "$NO_LAUNCH" -eq 1 ]; then
  echo "Next step, run:"
  echo "  $AGENT \"$PROMPT\""
  exit 0
fi

printf "Launch %s now to run the guided Breakage FM-1 install? [Y/n]: " "$AGENT"
read -r yn || yn="n"
case "$yn" in
  n|N|no|NO)
    echo "Whenever you are ready, run:"
    echo "  $AGENT \"$PROMPT\""
    ;;
  *)
    exec "$AGENT" "$PROMPT"
    ;;
esac
