#!/bin/bash
# scripts/dev/build-engine.sh - build the Windows engine from this checkout.
#
# Run from Git Bash on Windows. The build itself runs in WSL (distro
# archlinux, override with WSL_DISTRO) inside the podman container, from a
# clone of the engine at ~/openpete in WSL: the files this checkout changed
# against HEAD, or against SYNC_BASE when set (say after a merge or a pull:
# SYNC_BASE=HEAD~1), tracked and new ( under core games scripts cmake
# CMakeLists.txt) are copied into that clone first, then the result is staged
# into .build/SpyroMP 2/ where it runs.
#
#   scripts/dev/build-engine.sh          engine only
#   scripts/dev/build-engine.sh game     also rebuild the recompiled game
#
# Output goes to .build/SpyroMP 2/logs/engine-build.log.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
STAGE="$ROOT/.build/SpyroMP 2"
LOG="$STAGE/logs/engine-build.log"
mkdir -p "$STAGE/logs"
{ git -C "$ROOT" diff --name-only "${SYNC_BASE:-HEAD}" -- core games scripts cmake CMakeLists.txt
  git -C "$ROOT" ls-files --others --exclude-standard -- core games scripts cmake; } \
  | sort -u > "$STAGE/changed.txt"
echo "changed files: $(wc -l < "$STAGE/changed.txt")"
WROOT=$(MSYS_NO_PATHCONV=1 wsl.exe -d "${WSL_DISTRO:-archlinux}" -- wslpath -a "$(cygpath -m "$ROOT")" | tr -d '\r')
MSYS_NO_PATHCONV=1 wsl.exe -d "${WSL_DISTRO:-archlinux}" -- bash "$WROOT/scripts/dev/engine-wsl.sh" "$WROOT" "${1:-}" \
  > "$LOG" 2>&1 || { tail -30 "$LOG"; exit 1; }
bash "$ROOT/scripts/dev/stage-local.sh"
bash "$ROOT/scripts/dev/stage-mods.sh"
grep -E "error|FAILED|REFUSED" "$LOG" | tail -15 || true
tail -3 "$LOG"
