#!/bin/bash
# Wire a staged Windows build to the user's local disc and cards.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
STAGE="$ROOT/.build/SpyroMP 2"
DATA="$ROOT/.local/SpyroMP 2"
mkdir -p "$STAGE/disc" "$DATA/cards"
if [ -f "$DATA/disc/spyro2.bin" ]; then
  printf 'FILE "%s" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n' \
    "$(cygpath -am "$DATA/disc/spyro2.bin")" > "$STAGE/disc/spyro2.cue"
fi
if [ ! -e "$STAGE/openpete.toml" ]; then
  {
    printf 'card_dir = "%s"\n' "$(cygpath -am "$DATA/cards")"
    if [ -f "$DATA/config/openpete.toml" ]; then
      cat "$DATA/config/openpete.toml"
    fi
  } > "$STAGE/openpete.toml"
fi
if [ -d "$STAGE/multiplayer" ] && [ ! -e "$STAGE/multiplayer/config.toml" ]; then
  # Settings from when the multiplayer was a mod come first.
  for old in "$STAGE/mods/spyro-mp/config.toml" "$DATA/config/spyro-mp.toml"; do
    if [ -f "$old" ]; then cp "$old" "$STAGE/multiplayer/config.toml"; break; fi
  done
fi
