#!/bin/bash
# mods/spyro-mp/build.sh - builds the multiplayer that ships with the game.
#
# It uses the mod SDK, but the game loads it as its own part: the engine
# always loads multiplayer/multiplayer.dll beside the executable and lists it
# as no mod. It is part C++ and links Winsock and WinHTTP, so it is prebuilt.
#
#   mods/spyro-mp/build.sh <sdk dir> <game dir>
#
# <sdk dir> is the sdk/ the engine build stages beside the executable, and
# <game dir> the executable's folder (the DLL, mod.toml and the font go to its
# multiplayer/ folder, which also keeps the player's config.toml). CXX / CC pick the compilers (default: llvm-mingw's
# x86_64-w64-mingw32-clang++ / -clang on PATH).
set -euo pipefail

SDK=${1:?usage: build.sh <sdk dir> <game dir>}
GAME=${2:?usage: build.sh <sdk dir> <game dir>}
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-x86_64-w64-mingw32-clang}
CXX=${CXX:-x86_64-w64-mingw32-clang++}
OUT="$GAME/multiplayer"
OBJ=$(mktemp -d)
trap 'rm -rf "$OBJ"' EXIT

INC=(-I "$SDK/games/spyro-2" -I "$SDK" -I "$HERE/native")
FLAGS=(-O2 -g -Wall -fno-strict-aliasing -D_WIN32_WINNT=0x0601)

# What only one level does goes in its LevelModule (native/levels), never in the common code.
# Allowed: the three homeworlds, which are the places with portals, and the four speedways,
# which share world/speedway.c.
LEVELS=$(sed -n '/^\/\* ---- levels/,/^\/\* ---- the game/s/^#define \(W_[A-Z_]*\) .*/\1/p' "$HERE/native/world/world.h" |
    grep -vxE 'W_SUMMER_FOREST|W_AUTUMN_PLAINS|W_TUNDRA|W_OCEAN|W_METRO|W_ICY|W_CANYON' | paste -sd'|')
[ -n "$LEVELS" ] || { echo "build.sh: world.h has no level table" >&2; exit 1; }
if grep -nE "\b($LEVELS)\b|\bg_level *[!=]= *[0-9]" "$HERE"/native/world/*.c >&2; then
    echo "error: world/ is for every level. Add a hook to LevelModule (world/level.h) and fill it in from levels/." >&2
    exit 1
fi

PIDS=()
compile() {   # <object> <compiler> <source> [flags]
    local obj=$1 cc=$2 src=$3; shift 3
    "$cc" "${FLAGS[@]}" "${INC[@]}" "$@" -c "$src" -o "$OBJ/$obj.o" &
    PIDS+=($!)
}

compile spyro_mp "$CC" "$HERE/native/spyro_mp.c" -std=gnu23
compile spyro_mp_net "$CXX" "$HERE/native/spyro_mp_net.cpp" -std=c++17
compile abi "$CC" "$SDK/openpete_mod_abi.c"
for src in "$HERE"/native/*.c "$HERE"/native/{shared,world,levels,actors}/*.c; do
    name=$(basename "$(dirname "$src")")_$(basename "$src" .c)
    [ "$name" = native_spyro_mp ] || compile "$name" "$CC" "$src"
done
for pid in "${PIDS[@]}"; do wait "$pid"; done

mkdir -p "$OUT"
"$CXX" -shared -static -Wl,--export-all-symbols -o "$OUT/multiplayer.dll" "$OBJ"/*.o -lws2_32 -lwinhttp
cp "$HERE/fonts/SPYRO_2.ttf" "$HERE/mod.toml" "$OUT/"
echo "built $OUT/multiplayer.dll"
