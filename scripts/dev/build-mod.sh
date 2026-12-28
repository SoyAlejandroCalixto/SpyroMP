#!/bin/bash
# scripts/dev/build-mod.sh - build the multiplayer (mods/spyro-mp) and the bundled mods into the staged game.
#
# Run from Git Bash. Uses the llvm-mingw toolchain (override its bin
# directory with LLVM_MINGW_BIN) and the SDK staged by build-engine.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export PATH="${LLVM_MINGW_BIN:-$HOME/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin}:$PATH"
STAGE="$ROOT/.build/SpyroMP 2"
bash "$ROOT/mods/spyro-mp/build.sh" "$STAGE/sdk" "$STAGE" 2>&1 | grep -E "error|warning|built"
bash "$ROOT/scripts/dev/stage-local.sh"
bash "$ROOT/scripts/dev/stage-mods.sh"
