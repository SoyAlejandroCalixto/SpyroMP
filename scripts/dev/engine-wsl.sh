#!/bin/bash
# scripts/dev/engine-wsl.sh <checkout as a WSL path> [game]
#
# The WSL half of build-engine.sh: copy the changed files into ~/openpete,
# build Windows with the container (and the game first when asked), stage
# the result into <checkout>/.ignore/openpete/.
set -euo pipefail
SRC=${1:?usage: engine-wsl.sh <checkout> [game]}
cd ~/openpete
while read -r f; do
  [ -n "$f" ] || continue
  if [ -e "$SRC/$f" ]; then mkdir -p "$(dirname "$f")"; cp "$SRC/$f" "$f"; echo "synced $f"
  else rm -f "$f"; echo "removed $f"; fi
done < <(tr -d '\r' < "$SRC/.ignore/changed.txt")
# wslenv-guard: no-launch (the knob is for the container build, not a Windows binary)
export OPENPETE_CONTAINER_JOBS=${OPENPETE_CONTAINER_JOBS:-6}
if [ "${2:-}" = game ]; then
  # Local workaround: these unit tests are not listed in the ratchet fence.
  grep -q mod_material_link_test scripts/fences/ratchet_lib.py || sed -i '/"core\/mods\/sdk\/openpete_mod_abi.c",/a\    "tests/unit/mod_material_link_test.c",      # local: not wired upstream\n    "tests/unit/mod_material_link_vk.c",        # local: not wired upstream\n    "tests/unit/mod_shader_stamp_test.c",       # local: not wired upstream' scripts/fences/ratchet_lib.py
  scripts/container.sh game spyro-2
fi
scripts/container.sh windows spyro-2
D="$SRC/.ignore/openpete"
mkdir -p "$D"
cd build/container/windows-mingw
cp -u SpyroMP2.exe OpenAL32.dll spyro2-recomp.dll "$D/"
tar cf - --exclude=CMakeFiles --exclude='*.obj' --exclude='*.o' --exclude='*.a' --exclude='*.d' sdk games psyq 2>/dev/null | tar xf - -C "$D"
echo "staged into $D"
