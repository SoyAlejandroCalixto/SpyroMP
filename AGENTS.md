# Notes for coding agents

This repository is SpyroMP 2: the OpenPete engine (MIT, upstream
https://github.com/tyscorp/openpete, remote `upstream`) with the Spyro 2
online multiplayer mod in `mods/spyro-mp`. Engine changes are fine; this is
our own fork. The earlier PSXRecomp port is kept only as the git tag
`psxrecomp-port`.

## Reverse engineering knowledge: RAM maps

Each game keeps a guide to what lives where in its memory and code, for
example `games/spyro-2/RAM_MAP.md` for Spyro 2 NTSC-U. It lists addresses
(game state, level, player, objects, collectables, progress, title screen),
the game functions we call or hook, and how each fact was found.

- Read the game's RAM map before any reverse engineering or before touching
  game memory. Use what is there instead of finding it again with dumps,
  diffs or tracing.
- Whenever you learn something valuable that will likely be reused (an
  address, a struct layout or field, a function and what it does, a value's
  meaning, a reliable method or tool to find things), write it into that
  game's RAM map right away, not at the end of the task. Say how it was found
  and whether it was seen in a running game or taken from an outside source
  (cheat codes, wikis) and not yet checked.
- When a fact turns out wrong, fix or remove it in the map.
- A game without a RAM map gets one (`games/<game>/RAM_MAP.md`) the first
  time something is learned about it.
