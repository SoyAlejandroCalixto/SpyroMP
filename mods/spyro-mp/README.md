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

`<build>/sdk` is the SDK the engine build stages beside `openpete.exe`; the
script writes the DLL and `mod.toml` into `<game dir>/mods/spyro-mp/`. Add
`spyro-mp` to `mods/enabled.txt`. The mod needs mod API 14 (the memory card
entries `card_image_copy` and `card_bind`).

## Room Setup

The Mods tab of the overlay (M) shows the mod's settings: mode (off, host,
join), player name, room key, max players, and the host address and UDP port
for a direct connection. Apply reloads the mod, which closes the session and
starts the new one. Environment variables override the settings for one run:
`SPYRO_MP_MODE`, `SPYRO_MP_NAME`, `SPYRO_MP_ROOM`, `SPYRO_MP_ADDR`,
`SPYRO_MP_PORT`, `SPYRO_MP_MAX`.

Tests: `SPYRO_MP_FAKE=<dx>` draws a ghost of your own Spyro dx units away;
`SPYRO_MP_DEBUG=1` logs the session state every few seconds.

## Files

- `native/spyro_mp.c` - entry point, per-tick publishing, ghost drawing.
- `native/spyro_mp_world.c` - world sync (gems, collected objects).
- `native/spyro_mp_net.cpp` - UDP host/client, room server, card transfer.
- `native/mod_plugins.h` - guest memory helpers over the mod API.

The game's addresses and how they were found are in the Spyro 2 RAM map of
the original kit (`kits/spyro2-ntsc/RAM_MAP.md` in Spyro-Recomp-Trilogy).
