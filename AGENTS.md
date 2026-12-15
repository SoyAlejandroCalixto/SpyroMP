# Notes for coding agents

## Reverse engineering knowledge: RAM maps

Each game kit keeps a guide to what lives where in the game's memory and code,
for example `kits/spyro2-ntsc/RAM_MAP.md` for Spyro 2 NTSC-U. It lists
addresses (game state, level, player, objects, collectables, progress), the
game functions we call or hook, and how each fact was found.

- Read the kit's RAM map before any reverse engineering or before touching
  game memory. Use what is there instead of finding it again with dumps,
  diffs or tracing.
- Whenever you learn something valuable that will likely be reused (an
  address, a struct layout or field, a function and what it does, a value's
  meaning, a reliable method or tool to find things), write it into that
  kit's RAM map right away, not at the end of the task. Say how it was found
  and whether it was seen in a running game or taken from an outside source
  (cheat codes, wikis) and not yet checked.
- When a fact turns out wrong, fix or remove it in the map.
- A kit without a RAM map gets one (`kits/<kit>/RAM_MAP.md`) the first time
  something is learned about its game.
