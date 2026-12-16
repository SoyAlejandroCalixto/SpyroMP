#!/bin/bash
# scripts/dev/run.sh <seconds> [inject script] - run the staged game for a test.
#
# Ignores the user's openpete.toml (--no-config), attaches a virtual pad the
# inject script drives, keeps input live without focus and turns on the
# mod's debug log. The log goes to .ignore/run.log; `shot` lines in the
# script save screenshots under .ignore/openpete/screenshots/. Pass SPYRO_MP_*
# variables in the environment to pick the session (see AGENTS.md).
# RUN_ARGS adds options to the game's command line, for example
# RUN_ARGS="--skip-to-level glimmer".
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
SECS=${1:?usage: run.sh <seconds> [inject script]}
INJ=${2:-}
[ -n "$INJ" ] && export OPENPETE_MOUSE_INJECT=$(cygpath -m "$(cd "$(dirname "$INJ")" && pwd)/$(basename "$INJ")")
cd "$ROOT/.ignore/openpete"
# WSLENV carries the knobs across if this is ever launched from WSL.
export WSLENV="${WSLENV:+$WSLENV:}OPENPETE_INPUT_VGAMEPAD:OPENPETE_MOUSE_INJECT:SPYRO_MP_DEBUG"
SPYRO_MP_DEBUG=${SPYRO_MP_DEBUG:-1} OPENPETE_INPUT_VGAMEPAD=1 \
  timeout "$SECS" ./SpyroMP2.exe --no-config --pad-unfocused 1 ${RUN_ARGS:-} > "${RUN_LOG:-$ROOT/.ignore/run.log}" 2>&1
exit 0
