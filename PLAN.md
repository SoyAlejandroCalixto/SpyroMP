# Spyro 2 Online: project plan

Multiplayer mod for Spyro 2 NTSC-U (SCUS-94425), in the spirit of sm64coopdx:
each player runs their own recompiled game; one player hosts and acts as the
server (UDP star, 30 Hz, 1–24 players). Spyro 1 and 3 come after Spyro 2 and
reuse the shared network/UI code; each game only needs its own addresses and
render hook.

Status legend: [x] done, [~] in progress, [ ] not started.

## Phase 1: ghost Spyros  [x]

Other players' Spyros move and turn in the same level, no collisions.
Direct IP or LAN.

- [x] Publish Spyro's state each frame (`0x80069FF0`, 64 bytes) and draw remote
      players by redirecting `DrawSpyro` (`0x80041DBC`) to a RAM stub that runs
      it once per remote player (`spyro_mp.c`).
- [x] UDP star, host is a player, room limit, auto-reconnect (`spyro_mp_net.cpp`).
- [x] Settings in `multiplayer.ini` next to the exe (or `SPYRO_MP_*` env vars).
- [ ] Sparx, shadow and name tag on remote Spyros.
- [ ] Test the `.ini` inline-comment fix (only env vars were tested).

## Quality of life (done alongside phase 1)  [~]

- [x] Fork cleanup: launcher, Flatpak, CI and packaging removed; `build.py` builds
      straight from the disc image into `.build/`.
- [x] Title: memory card choice skipped and never shown; card messages read
      "Loading..."; "Options" entry under the New/Load row opens the menu.
- [x] Menu in the Spyro 2 pixel font, Spyro-style list; Game and Assists pages,
      port, Wobble fix, PGXP and borders rows removed; borders always hidden.
- [x] Controls page: rebind keys and gamepad buttons (`keybinds.ini`, `input.ini`).
- [x] OSD toasts muted; FPS counter shows only the number.
- [ ] **Multiplayer page in the menu** (next step): mode (off/host/join), IP,
      port, name, max players, written to `multiplayer.ini`, reconnect on change.
      Needs: the extra-page hook generalised to several pages, text entry for IP
      and name (keyboard; something usable on a pad).
- [ ] Persist the Show FPS toggle.

Rejected or parked (with reasons, so they are not re-litigated):
- Widescreen on the title screen: works, but the 2D frame is stretched ×1.33 and
  off-camera scenery shows at the sides. Reverted.
- In-game frame generation: the framework's image-based frame generation is
  retired (stubs); its replacement interpolates source geometry and needs a
  per-game scene provider (very high cost). FSR 3 needs DX12/Vulkan plus motion
  vectors and depth, which a PS1 game does not have; the Vulkan backend is
  unfinished. Use AMD Fluid Motion Frames or Lossless Scaling meanwhile. The
  realistic in-game option, if ever wanted: our own optical-flow pass on the
  OpenGL present (high debt, maintained by us alone).

## Phase 2: rooms with a key  [ ]

Find a game by a room key instead of an IP.

- [ ] Free Cloudflare Worker as a meeting point: `hash(key) -> [rooms: name,
      IP:port, players/limit]`. No game data goes through it.
- [ ] UDP hole punching. 10–20 % of networks (symmetric NAT, CGNAT) cannot punch:
      those need an open port on the host, or Tailscale/ZeroTier.
- [ ] Menu UI: create room (key, limit), join by key, room list.

## Phase 3: shared world  [ ]

The host owns the world state and syncs it.

- [ ] Gems, enemies, keys and other collectables (reverse engineering of where
      Spyro 2 keeps each one).
- [ ] Rules for level changes: players in different levels, who loads what.
- [ ] Save data: whose progress counts.

## Phase 4: interaction  [ ]

- [ ] Hits between players (charge, flame).
- [ ] Name tags over heads.
- [ ] Chat.

## Later: other games

- [ ] Spyro 3: closest to Spyro 2 (evolved engine); extra work for the other
      playable characters (models and animations).
- [ ] Spyro 1: older engine, more reverse engineering.
- [ ] PAL versions: another table of addresses per game.

## Open points

- `SpyroMenu-Pixel.ttf` (the menu font) has an unclear licence: its download page
  says a free download does not always allow redistribution. Check before
  publishing a build.
- Keep the `LICENSE` "Required Notice" (PolyForm Noncommercial, Copyright 2026
  leoncon99). No commercial use.

## Building and testing

```
python build.py .ignore/disc/spyro2.cue --no-verify --skip-generate --debug-tools
```

The exe and its settings files land in
`.build/games/spyro2-ntsc/project/build-release/`. Two instances on one PC:

```
$env:SPYRO_MP_MODE="host"; .\Spyro2NTSC.exe
$env:SPYRO_MP_MODE="join"; $env:SPYRO_MP_ADDR="127.0.0.1"; .\Spyro2NTSC.exe
```

Over the internet the host opens UDP port 27542.
