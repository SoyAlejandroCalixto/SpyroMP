#!/bin/bash
# mods/spyro-mp/build.sh - builds the multiplayer mod as a prebuilt object.
#
# The engine compiles a mod's src/*.c itself, but this mod is part C++ and
# links Winsock and WinHTTP, so it ships as a prebuilt DLL instead: a mod
# directory with no src/ loads .build/spyro-2/spyro-mp.dll as it is.
#
#   mods/spyro-mp/build.sh <sdk dir> <mods dir>
#
# <sdk dir> is the sdk/ the engine build stages beside openpete.exe, and
# <mods dir> the mods/ directory the mod is installed into (mod.toml and the
# DLL are copied there). CXX / CC pick the compilers (default: llvm-mingw's
# x86_64-w64-mingw32-clang++ / -clang on PATH).
set -euo pipefail

SDK=${1:?usage: build.sh <sdk dir> <mods dir>}
MODS=${2:?usage: build.sh <sdk dir> <mods dir>}
HERE=$(cd "$(dirname "$0")" && pwd)
CC=${CC:-x86_64-w64-mingw32-clang}
CXX=${CXX:-x86_64-w64-mingw32-clang++}
OUT="$MODS/spyro-mp/.build/spyro-2"
OBJ=$(mktemp -d)
trap 'rm -rf "$OBJ"' EXIT

INC=(-I "$SDK/games/spyro-2" -I "$SDK" -I "$HERE/native")
FLAGS=(-O2 -g -Wall -fno-strict-aliasing -D_WIN32_WINNT=0x0601)

"$CC"  "${FLAGS[@]}" "${INC[@]}" -std=gnu23 -c "$HERE/native/spyro_mp.c" -o "$OBJ/spyro_mp.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_world.c" -o "$OBJ/spyro_mp_world.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_menu.c"  -o "$OBJ/spyro_mp_menu.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_save.c"     -o "$OBJ/spyro_mp_save.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$HERE/native/spyro_mp_interactions.c" -o "$OBJ/spyro_mp_interactions.o"
"$CC"  "${FLAGS[@]}" "${INC[@]}" -c "$SDK/openpete_mod_abi.c"        -o "$OBJ/abi.o"
"$CXX" "${FLAGS[@]}" "${INC[@]}" -std=c++17 -c "$HERE/native/spyro_mp_net.cpp" -o "$OBJ/spyro_mp_net.o"

mkdir -p "$OUT"
"$CXX" -shared -static -Wl,--export-all-symbols -o "$OUT/spyro-mp.dll" "$OBJ"/*.o -lws2_32 -lwinhttp
mkdir -p "$MODS/spyro-mp/fonts"
cp "$HERE/fonts/SPYRO_2.ttf" "$MODS/spyro-mp/fonts/SPYRO_2.ttf"
cp "$HERE/mod.toml" "$MODS/spyro-mp/mod.toml"
echo "built $OUT/spyro-mp.dll"
