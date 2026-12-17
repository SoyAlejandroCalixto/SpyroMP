#!/bin/bash
# scripts/dev/run.sh <seconds> [inject script] - run the staged game for a test.
#
# Ignores the user's openpete.toml (--no-config), attaches a virtual pad the
# inject script drives, keeps input live without focus and turns on the
# mod's debug log. All game writes go to a fresh .ignore/test-runs directory.
# Pass SPYRO_MP_*
# variables in the environment to pick the session (see AGENTS.md).
# RUN_ARGS adds options to the game's command line, for example
# RUN_ARGS="--skip-to-level glimmer".
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
STAGE="$ROOT/.build/SpyroMP 2"
SECS=${1:?usage: run.sh <seconds> [inject script]}
INJ=${2:-}
if [ -n "$INJ" ]; then
  export OPENPETE_MOUSE_INJECT="$(cygpath -am "$INJ")"
fi
mkdir -p "$ROOT/.ignore/test-runs"
RUN=$(mktemp -d "$ROOT/.ignore/test-runs/run.XXXXXX")
mkdir -p "$RUN/mods"
cp -R "$STAGE/mods/spyro-mp" "$RUN/mods/"
printf '%s\n' spyro-mp > "$RUN/mods/enabled.txt"
export OPENPETE_SANDBOX="$(cygpath -am "$RUN")"
# WSLENV carries the knobs across if this is ever launched from WSL.
export WSLENV="${WSLENV:+$WSLENV:}OPENPETE_INPUT_VGAMEPAD:OPENPETE_MOUSE_INJECT:OPENPETE_SANDBOX:SPYRO_MP_DEBUG"
echo "Test run: $RUN"
cd "$STAGE"
status=0
SPYRO_MP_DEBUG=${SPYRO_MP_DEBUG:-1} SPYRO_MP_MODE=${SPYRO_MP_MODE:-off} OPENPETE_INPUT_VGAMEPAD=1 \
  timeout "$SECS" ./SpyroMP2.exe --no-config --pad-unfocused 1 \
  --disc "$(cygpath -am "$STAGE/disc/spyro2.cue")" \
  --mods-dir "$(cygpath -am "$RUN/mods")" ${RUN_ARGS:-} > "${RUN_LOG:-$RUN/run.log}" 2>&1 || status=$?
if [ "$status" -ne 124 ]; then exit "$status"; fi
