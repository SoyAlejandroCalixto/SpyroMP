# Spyro online (Spyro 2 NTSC-U)

Online multiplayer for Spyro 2: every player sees the others in the same
level (model, shadow, flame breath, name), and gems and other world changes
are shared. One player hosts; the others join the host's room and play on
the host's save without touching their own memory card.

## Build

The mod is part C++ and links Winsock and WinHTTP, so it ships as a
prebuilt DLL (a mod with no `src/` loads `.build/spyro-2/spyro-mp.dll` as
it is). With llvm-mingw on `PATH`:

```bash
mods/spyro-mp/build.sh <build>/sdk <game dir>/mods
```

`<build>/sdk` is the SDK the engine build stages beside `SpyroMP2.exe`; the
script writes the DLL and `mod.toml` into `<game dir>/mods/spyro-mp/`. Add
`spyro-mp` to `mods/enabled.txt`. The mod needs mod API 20: the memory card
entries (`card_image_copy`, `card_bind`), the menu pages (`menu_open`), the
pad filter (`pad_filter`, `pad_unfiltered`) and `moby_cull_append`, which
lets the remote Sparx join the frame's moby list.
The color pages need `player_part_colour`, `player_colour_class` and `menu_part_colour`.
Use the matching engine build for room controls and text input. All players
in a room need protocol v13.

## Title screen

After Start, the memory card choice is skipped: card 1 is used without a
press. Under New Game and Load Game the title shows ROOM SETUP and SETTINGS;
down and cross open the settings menu on that page.

## Room Setup

The ROOM SETUP page of the settings menu shows the mod's settings: mode (off,
host, join), room key, max players and the host address for a
direct connection. Text rows are typed after Enter or cross. Apply saves them;
within a second the mod sees the change, closes the session and starts the new one. The Mods tab
of the overlay (M) shows the same settings and the UDP port. Environment variables override the settings for one run:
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

- Hold **Select** to see who's connected and which level each player is in.
- Press **T** to open chat, **Enter** to send, or **Escape** to cancel.
- Rebind **Room Chat** and **Players** in **Settings > Controls**.
- Flame, charge, supercharge, unlocked headbash and underwater charge can
  push another Spyro. The hit itself leaves Sparx and lives intact. Hazards
  and falls still work as usual.

Tests: `SPYRO_MP_FAKE=<dx>` draws a ghost of your own Spyro dx units away;
`SPYRO_MP_DEBUG=1` logs the session state every few seconds.
`SPYRO_MP_HIT_LOG=1` logs native actions and received player hits.

## Files

- `native/spyro_mp.c` - entry point, per-tick publishing, ghost drawing.
- `native/spyro_mp_world.c` - world sync (gems, collected objects).
- `native/spyro_mp_net.cpp` - UDP host/client, room server, card transfer.
- `native/spyro_mp_interactions.c` - player contacts and knockback.
- `native/mod_plugins.h` - guest memory helpers over the mod API.

The game's addresses and how they were found are in the
[Spyro 2 RAM map](../../games/spyro-2/RAM_MAP.md).
