#!/usr/bin/env bash
# Tests of the parts of the mod that do not need the game. Four parts at once, with other seeds each.
#   bash mods/spyro-mp/tests/run.sh [rooms per scenario and part]
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
export PATH="$HOME/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin:$PATH"
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
"${CC:-x86_64-w64-mingw32-clang}" -O2 -Wall -Wextra "$HERE/challenge_test.c" "$HERE/../native/shared/challenge.c" -o "$OUT/challenge_test.exe"
PIDS=()
for part in 0 1 2 3; do "$OUT/challenge_test.exe" "${1:-500}" $((part * 1000000 + 1)) > "$OUT/$part.txt" & PIDS+=($!); done
BAD=0
for part in 0 1 2 3; do wait "${PIDS[$part]}" || { BAD=1; grep FAIL "$OUT/$part.txt" || true; }; done
cat "$OUT/0.txt"
[ $BAD = 0 ] && echo "the four parts passed" || { echo "FAILED"; exit 1; }
