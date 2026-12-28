#!/bin/bash
# scripts/dev/stage-mods.sh - compile the mods of mods/bundled.txt into the staged game.
#
# Run from Git Bash; build-mod.sh and build-engine.sh call it. It also refreshes the
# other mods of this repository that are already in the staged mods/ folder, since a
# change to the SDK headers leaves their objects behind. The player's own files (data/ and
# config.toml) and the list of mods that are on stay as they were.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export PATH="${LLVM_MINGW_BIN:-$HOME/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin}:$PATH"
STAGE="$ROOT/.build/SpyroMP 2"
if [ ! -f "$STAGE/SpyroMP2.exe" ] || [ ! -f "$STAGE/disc/spyro2.cue" ] || [ ! -d "$STAGE/sdk" ]; then exit 0; fi
mkdir -p "$STAGE/mods" "$ROOT/.ignore"
WORK=$(mktemp -d "$ROOT/.ignore/stage-mods.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
bundled=$(tr -d '\r' < "$ROOT/mods/bundled.txt" | grep -v '^#' | grep .)
all=$( { echo "$bundled"; for d in "$STAGE"/mods/*/; do basename "$d"; done; } | sort -u)
list=""
for m in $all; do
  [ -f "$ROOT/mods/$m/mod.toml" ] || continue
  list="$list $m"
  mkdir -p "$WORK/$m"
  (cd "$ROOT/mods/$m" && tar cf - --exclude=./.build --exclude=./data --exclude=./modtest.toml .) | tar xf - -C "$WORK/$m"
done
WSLENV="${WSLENV:+$WSLENV:}OPENPETE_MOD_CC" OPENPETE_MOD_CC="$(cygpath -am "$(command -v x86_64-w64-mingw32-clang)")" "$STAGE/SpyroMP2.exe" \
  --disc "$(cygpath -am "$STAGE/disc/spyro2.cue")" --mods-dir "$(cygpath -am "$WORK")" --compile-mods \
  > "$STAGE/logs/mods-build.log" 2>&1 || { tail -20 "$STAGE/logs/mods-build.log"; exit 1; }
for m in $list; do
  [ -f "$WORK/$m/.build/spyro-2/$m.dll" ] || { echo "$m did not compile, see logs/mods-build.log"; exit 1; }
  TO="$STAGE/mods/$m"
  fresh=0; [ -d "$TO" ] || fresh=1
  mkdir -p "$TO"
  find "$TO" -mindepth 1 -maxdepth 1 ! -name data ! -name config.toml -exec rm -rf {} +
  if [ -f "$TO/config.toml" ]; then rm -f "$WORK/$m/config.toml"; fi
  cp -R "$WORK/$m/." "$TO/"
  # Without the list every mod is on. With it, a new one is added once.
  if [ $fresh = 1 ] && [ -f "$STAGE/mods/enabled.txt" ] && ! grep -qx "$m"$'\r\?' "$STAGE/mods/enabled.txt"; then echo "$m" >> "$STAGE/mods/enabled.txt"; fi
done
echo "mods staged:$list"
