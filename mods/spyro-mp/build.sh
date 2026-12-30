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

"$CC"  "${FLAGS[@]}" "${INC[@]}" -std=gnu23 -c "$HERE/native/spyro_mp.c" -o "$OBJ/spyro_mp.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_world.c" -o "$OBJ/spyro_mp_world.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_menu.c"  -o "$OBJ/spyro_mp_menu.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_save.c"     -o "$OBJ/spyro_mp_save.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_mods.c"     -o "$OBJ/spyro_mp_mods.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_text.c"     -o "$OBJ/spyro_mp_text.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_character.c" -o "$OBJ/spyro_mp_character.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_interactions.c" -o "$OBJ/spyro_mp_interactions.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$SDK/openpete_mod_abi.c"        -o "$OBJ/abi.o"
"$CXX" "${FLAGS[@]}" "${INC[@]}" -std=c++17 -c "$HERE/native/spyro_mp_net.cpp" -o "$OBJ/spyro_mp_net.o"

mkdir -p "$OUT"
"$CXX" -shared -static -Wl,--export-all-symbols -o "$OUT/multiplayer.dll" "$OBJ"/*.o -lws2_32 -lwinhttp
cp "$HERE/fonts/SPYRO_2.ttf" "$HERE/mod.toml" "$OUT/"
echo "built $OUT/multiplayer.dll"
