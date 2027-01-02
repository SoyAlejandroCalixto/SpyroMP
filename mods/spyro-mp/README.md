# Spyro online (Spyro 2 NTSC-U)

Online multiplayer for Spyro 2: every player sees the others in the same
level (model, shadow, flame breath, name), and gems and other world changes
are shared. One player hosts; the others join the host's room and play on
the host's save without touching their own memory card.

## Build

The multiplayer is part of the game, not a mod the player manages. It is
written against the mod SDK and the engine always loads it from
`multiplayer/` beside the executable. The Mods tab does not list it, and
`mods/`, `enabled.txt` and `--mods` do not affect it. An older copy in
`mods/spyro-mp/` is ignored. With llvm-mingw on `PATH`:

```bash
mods/spyro-mp/build.sh <build>/sdk <game dir>
```

`<build>/sdk` is the SDK the engine build stages beside `SpyroMP2.exe`; the
script writes `multiplayer.dll`, `mod.toml` and the font into
`<game dir>/multiplayer/`. The player's settings are saved there too, in
`config.toml`. Leave that file out when sharing the folder: it holds the
player's name and room. It needs mod API 20: the memory card
entries (`card_image_copy`, `card_bind`), the menu pages (`menu_open`), the
pad filter (`pad_filter`, `pad_unfiltered`) and `moby_cull_append`, which
lets the remote Sparx join the frame's moby list.
The color pages need `player_part_colour`, `player_colour_class` and `menu_part_colour`. Characters
from other mods need `player_draw_hidden` (`docs/src/modding/characters.md`).
Use the matching engine build for room controls and text input. All players
in a room need protocol v13.

## Title screen

After Start, the memory card choice is skipped: card 1 is used without a
press. Under New Game and Load Game the title shows ROOM SETUP and SETTINGS;
down and cross open the settings menu on that page.

## Room Setup

The ROOM SETUP page of the settings menu shows the mod's settings: mode (off,
host, join), room key, max players and the host address for a
direct connection. Text rows are typed after Enter or cross. Apply saves them.
A host's room opens when gameplay starts. In join mode Apply never connects: the player joins with
JOIN TO SERVER on the title screen, which waits up to 30 seconds. Back cancels the attempt. Changing
the room during a game returns the guest to the title; changing only the name reconnects. The UDP port
has no row: set `port` under `[direct]` in `multiplayer/config.toml`. Environment variables override the settings for one run:
`SPYRO_MP_MODE`, `SPYRO_MP_NAME`, `SPYRO_MP_ROOM`, `SPYRO_MP_ADDR`,
`SPYRO_MP_PORT`, `SPYRO_MP_MAX`. The host can turn **Player Hits** off
for the room.

The room service only finds the room by its key. The game itself runs between
the players, through the host. Nobody has to open a port: each game asks its
router for one (UPnP) and gives it back at the end, and both sides send first
so that their routers let the other in. A room key needs 3 to 64 characters.
The host address joins by IP, without the room service. For tests,
`SPYRO_MP_SERVER` picks another room service (`test/local.mjs` in the
SpyroWorker repository) and `SPYRO_MP_UPNP=0` leaves the router alone.

## Customize

**Settings > Customize** holds the player name and a page of hue,
saturation and brightness for each of these: name, body, belly, wings, horns,
crest, tail tip and flame. The Spyro of the title screen previews his parts. Everyone in the room sees them, also while you move a slider.
Colours are saved on leaving a page and never restart the session. A new name
does, like the settings of Room Setup. The name has a plain colour, white at
first; the others turn the original one. Eyes and mouth keep theirs, and so do
the fireballs of the superflame, which are objects and not the breath.
`SPYRO_MP_COLOUR` sets them for one run: `hue,saturation,brightness` for body,
belly, wings, horns, crest, tail, flame and name, in that order, with `/`
between them.

## In a room

- Hold **Select** or **Tab** to see who's connected and which level each player is in.
- Press **R3** or **Enter** to open chat, **Enter** to send, or **Escape** to cancel.
  It also opens during dialogue, scenes, deaths, portals and loading.
- Rebind **Room Chat** and **Players** in **Settings > Controls**.
- Flame, charge, supercharge, unlocked headbash and underwater charge can
  push another Spyro. The hit itself leaves Sparx and lives intact. Hazards
  and falls still work as usual.

Tests: `SPYRO_MP_FAKE=<dx>` draws a ghost of your own Spyro dx units away;
`SPYRO_MP_DEBUG=1` logs the session state every few seconds.
`SPYRO_MP_HIT_LOG=1` logs native actions and received player hits.

## Files

- `native/spyro_mp.c` - entry point, per-tick publishing, ghost drawing.
- `native/spyro_mp_world.h` - what the rest of the mod uses of the world sync.
- `native/world/` - the world sync, for what every level has: objects, gems, progress,
  terrain, conversations. `world.h` lists its files.
- `native/levels/` - one file per level, with everything that only that level does.
- `native/actors/` - objects that several levels share, such as enemy shots, jars and sharks.
- `native/spyro_mp_net.cpp` - UDP host/client, room server, card transfer.
- `native/spyro_mp_interactions.c` - player contacts and knockback.
- `native/mod_plugins.h` - guest memory helpers over the mod API.

### Challenges with several players

`native/shared/challenge.c` decides, for any game, what each challenge of Spyro 2 solved by itself:
who did each target, who gets the zap and the scene, who runs the round, and when it starts over.
It knows no addresses and sends nothing by itself. `challenge.h` explains how to use it. A level lists
its challenges in its `LevelModule`, and `native/world/challenges.c` runs them and carries their
messages. `native/levels/skelos.c` is the example to copy. The other levels of Spyro 2 keep their own
code, which works and was tested. New challenges, and those of Spyro 3, start from the shared one.

`bash mods/spyro-mp/tests/run.sh` plays thousands of rooms of it over a bad network in seconds,
with deaths, exits, late joins and failed rounds. Run it after any change there.

### Adding or changing a level

Each file in `native/levels/` ends with a `LevelModule`: a table with the functions the world
sync calls for that level. `native/world/level.h` explains every member and its order in the
tick. All of them may be left out. To add a level, write its file, list its module in
`native/levels/levels.h` and `native/world/registry.c`, and `build.sh` compiles it by itself.

Keep level checks out of `native/world/`: `build.sh` stops if it finds one. When a level needs an
exception there, add a hook to `LevelModule`. Native functions that several levels override go through `world/natives.c`.

The game's addresses and how they were found are in the
[Spyro 2 RAM map](../../games/spyro-2/RAM_MAP.md).
