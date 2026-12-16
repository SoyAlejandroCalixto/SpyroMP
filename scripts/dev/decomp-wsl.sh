#!/bin/bash
# scripts/dev/decomp-wsl.sh <disc .bin> - first-time setup of ~/openpete in WSL.
#
# Runs the container's decomp step for Spyro 2, which needs the user's own
# disc image (SCUS-94425, one .bin) and the PsyQ SDK headers lowercased at
# ~/psyq/include47 (copy ~/psyq/INCLUDE and lowercase every name). Only
# needed once per clone, or after the game sources change.
set -euo pipefail
BIN=${1:?usage: decomp-wsl.sh <disc .bin>}
cd ~/openpete
B=games/spyro-2/spyro-2/build; mkdir -p $B
[ -f $B/SCUS-94425.bin ] || cp "$BIN" $B/SCUS-94425.bin
printf 'FILE "SCUS-94425.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' > $B/SCUS-94425.cue
podman system migrate >/dev/null 2>&1 || true
export OPENPETE_CONTAINER_JOBS=${OPENPETE_CONTAINER_JOBS:-6}
OPENPETE_PSYQ_INCLUDE=$HOME/psyq/include47 scripts/container.sh decomp spyro-2
