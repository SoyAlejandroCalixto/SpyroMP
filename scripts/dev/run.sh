#!/bin/bash
# scripts/dev/run.sh <seconds> [inject script] - run the staged game for a test.
#
# Ignores the user's openpete.toml (--no-config), attaches a virtual pad the
# inject script drives, keeps input live without focus and turns on the
# mod's debug log. All game writes go to a fresh .ignore/test-runs directory.
# Pass SPYRO_MP_*
# variables in the environment to pick the session (see AGENTS.md).
# RUN_ARGS adds options to the game's command line, for example
# RUN_ARGS="--skip-to-level glimmer". RUN_MODS copies mods into the run, for
# example RUN_MODS="mods/crash2"; they compile with the clang on PATH.
# RUN_CONFIG is a sed script for the copy of the multiplayer's config.toml, for
# example 's/^language.*/language = "english"/'. RUN_DISC is another image to boot.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
STAGE="$ROOT/.build/SpyroMP 2"
SECS=${1:?usage: run.sh <seconds> [inject script]}
INJ=${2:-}
if [ -n "$INJ" ]; then
  export OPENPETE_MOUSE_INJECT="$(cygpath -am "$INJ")"
  # A controller plugged into the PC would take the place of the scripted one.
  export SDL_GAMECONTROLLER_IGNORE_DEVICES="${SDL_GAMECONTROLLER_IGNORE_DEVICES:-0x045e/0x028e,0x045e/0x02ea,0x045e/0x0b12,0x045e/0x0b13,0x054c/0x05c4,0x054c/0x09cc,0x054c/0x0ce6,0x057e/0x2009}"
fi
mkdir -p "$ROOT/.ignore/test-runs"
RUN=$(mktemp -d "$ROOT/.ignore/test-runs/run.XXXXXX")
mkdir -p "$RUN/mods" "$RUN/data/openpete"
cp -R "$STAGE/multiplayer" "$RUN/data/openpete/"
# The owner's room is in that config: a test must never open it or look for it.
sed -i 's/^room *=.*/room = ""/' "$RUN/data/openpete/multiplayer/config.toml"
if [ -n "${RUN_CONFIG:-}" ]; then sed -i "$RUN_CONFIG" "$RUN/data/openpete/multiplayer/config.toml"; fi
for m in ${RUN_MODS:-}; do cp -R "$ROOT/$m" "$RUN/mods/"; done
if [ -n "${RUN_MODS:-}" ] && [ -z "${OPENPETE_MOD_CC:-}" ]; then
  export OPENPETE_MOD_CC="$(cygpath -am "$(command -v x86_64-w64-mingw32-clang)")"
fi
export OPENPETE_SANDBOX="$(cygpath -am "$RUN")"
# WSLENV carries the knobs across if this is ever launched from WSL.
export WSLENV="${WSLENV:+$WSLENV:}OPENPETE_INPUT_VGAMEPAD:OPENPETE_MOUSE_INJECT:OPENPETE_SANDBOX:SPYRO_MP_DEBUG"
echo "Test run: $RUN"
cd "$STAGE"
status=0
SPYRO_MP_DEBUG=${SPYRO_MP_DEBUG:-1} SPYRO_MP_MODE=${SPYRO_MP_MODE:-off} OPENPETE_INPUT_VGAMEPAD=1 \
  timeout "$SECS" ./SpyroMP2.exe --no-config --pad-unfocused 1 \
  --disc "$(cygpath -am "${RUN_DISC:-$STAGE/disc/spyro2.cue}")" \
  --mods-dir "$(cygpath -am "$RUN/mods")" ${RUN_ARGS:-} > "${RUN_LOG:-$RUN/run.log}" 2>&1 || status=$?
if [ "$status" -ne 124 ]; then exit "$status"; fi
