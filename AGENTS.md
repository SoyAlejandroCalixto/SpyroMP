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

## Rules from the owner

- Never modify the real memory cards. `.build/` (the old port's local
  build, gitignored, about 6 GB) holds `card1.mcd`/`card2.mcd`: never delete
  it. Tests use the cards of the staged build in `.ignore/openpete/cards/`.
- Never send OS-level keystrokes or clicks (keybd_event, SendKeys, SendInput):
  they land in whatever window has focus, once the user's Discord. Drive the
  game only with the in-process inject scripts below.
- Never take, type or store the user's passwords; the user runs sudo.
- No launcher: the exe boots straight into the game, and every setting lives
  in the in-game menus.
- Stop only the processes you started. A build that fails with
  "Permission denied" means the user has the game open: ask them to close
  it, do not kill it.
- After every code change, rebuild without being asked (`build-mod.sh` for
  the mod, `build-engine.sh` for engine changes) so the staged build in
  `.ignore/openpete/` is always the latest, then test it.
- When getting the game to a given spot or situation would cost a lot of
  effort (reaching a level, an enemy, an item, a dialog by script), ask the
  user to do it instead: they can play there in minutes. Prepare what is
  needed first (a dump the mod writes on request, a log), then ask.
- Commit and push only when asked. `PLAN.md` is local and gitignored.
- `.ignore/` is scratch: put temporary work there, and nothing that cannot
  be lost.

## Layout

- `core/` engine (renderer, input, menus in `core/ui/openpete_menu.c`,
  mod loader and API). `games/spyro-2/` Spyro 2 glue and its RAM map.
- `mods/spyro-mp/` the multiplayer mod: `native/spyro_mp.c` (ghosts,
  title-screen entries, LOADING, settings polling), `native/spyro_mp_world.c`
  (gem and world sync), `native/spyro_mp_menu.c` (pause menu overlay and
  guidebook), `native/spyro_mp_net.cpp` (UDP sessions, room
  finder over HTTPS/WebSocket, memory card hand-off), `mod.toml` (settings).
- `scripts/dev/` our build, run and test scripts, with inject scripts in
  `scripts/dev/inject/`. Anything reusable goes here, in git.
- `.ignore/` (gitignored) is scratch space only: unpacked archives, copies,
  logs, screenshots, build output. Everything in it must be safe to delete;
  never keep the only copy of something useful there. Its notable contents,
  all recreatable: `.ignore/openpete/` (the staged Windows build that runs:
  `SpyroMP2.exe`, `sdk/`, `mods/`, test `cards/`, `screenshots/`) and
  `.ignore/disc/` (the user's Spyro 2 disc image, unpacked from the `.7z`
  there; if it is gone, ask the user for one).

## Building

The engine builds in a podman container inside WSL (distro `archlinux`),
from a clone of the engine at `~/openpete` in WSL, not from this checkout.
The scripts copy this checkout's changes into that clone.

- Engine (2 to 10 minutes, run it in the background), from Git Bash:
  `bash scripts/dev/build-engine.sh` (add `game` to also rebuild the
  recompiled game, needed only when game code changes). It copies every
  file changed against HEAD under `core games scripts cmake CMakeLists.txt`
  into `~/openpete`, builds Windows and stages the result into
  `.ignore/openpete/`. Log: `.ignore/engine-build.log`.
  After a merge, pull or checkout the clone does not have the new commits:
  pass the commit to copy from, `SYNC_BASE=HEAD~1 bash scripts/dev/build-engine.sh`
  (any commit the clone already matches).
- Mod only (seconds, no WSL): `bash scripts/dev/build-mod.sh`. A mod-only
  change needs only this; a mod API change needs both.
- First-time WSL setup: `scripts/dev/decomp-wsl.sh <disc .bin>` (run in WSL)
  extracts the game sources; it needs the PsyQ headers at `~/psyq/include47`.

Fences the container build enforces; run them locally first:

- `python scripts/fences/host_control_coverage.py tree .`: every menu row
  setter must belong to a registry row; a setter outside one needs a
  `/* host-control: exempt: <reason> */` comment.
- Other fences live in `scripts/fences/`; the build log names the one that
  failed.

## Running and testing without the user

`bash scripts/dev/run.sh <seconds> [inject script]` runs the staged game
with `--no-config` (the user's `openpete.toml` is ignored), a virtual pad
(`OPENPETE_INPUT_VGAMEPAD=1`), input live without focus
(`--pad-unfocused 1`) and `SPYRO_MP_DEBUG=1`. Log: `.ignore/run.log`.
Screenshots: `.ignore/openpete/screenshots/`.

- `scripts/dev/inject/new-game.inj` (run 100 s) gets from boot to playable
  Summer Forest; `settings.inj` opens the settings page.
- Inject format, one action per line, `<ms>ms <verb> ...`, `#` comments:
  `pad south 1` / `pad south 0` (press, release; south = cross, east, west,
  north, start, dpup, dpdown, dpleft, dpright), `keydown Return` /
  `keyup Return` (SDL key names), `text kappy` (typed text), `shot`,
  `close`. Mouse verbs: `move`, `rel`, `down`, `up`, `click2`, `wheel`.
  Parser: `core/input/host_mouse.c`.
- The inject clock's offset to the game varies by run (seen 10 to 16 s):
  do not rely on exact timing; repeat presses, or check the log's
  `title phase` lines to see where a press landed.
- At the Press Start screen only `pad south` (cross) worked in tests;
  `pad start` and `Return` did not register there.
- Screenshots are large PNGs: shrink them with PIL (at most about 1120x380
  combined) before reading them, or the read is refused.
- Two instances on one machine test multiplayer: one with
  `SPYRO_MP_MODE=host`, one with `SPYRO_MP_MODE=join SPYRO_MP_ADDR=127.0.0.1`,
  each with its own `RUN_LOG`. Mod environment overrides: `SPYRO_MP_MODE`
  (off, host, join), `SPYRO_MP_NAME`, `SPYRO_MP_ROOM`, `SPYRO_MP_ADDR`,
  `SPYRO_MP_PORT` (default 27542), `SPYRO_MP_MAX`. Test-only:
  `SPYRO_MP_FAKE=<dx>` (a ghost of our own Spyro dx units away, no second
  instance), `SPYRO_MP_WORLD_LOG=<file>` and `SPYRO_MP_WORLD_WATCH=<i,j>`
  (world-sync log), `SPYRO_MP_CARD_TEST_BLANK=1`, `SPYRO_MP_TEST_PAY=<entry>`
  (600 ticks into gameplay: pays that Moneybags entry and fakes one spawned
  gem pickup; the other instance's world log shows `dyn r1 pay m1`),
  `SPYRO_MP_PAUSE_LOG=1` (logs game state, level and the game's pause
  variables on each change).
- `python scripts/dev/read-ram.py --near [n]` reads the PSX RAM of the
  running game (the user's too, read only, no input sent) and lists the
  mobys closest to Spyro; without `--near` it dumps the 2 MB to a file.
  With the user standing at the spot, this is the quickest way to find a
  moby's index and type.
- Start in gameplay opens the mod's pause overlay (`spyro_mp_menu.c`,
  ImGui), never the game's pause. Screenshots include it.
- `RUN_ARGS="--skip-to-level glimmer" bash scripts/dev/run.sh ...` starts
  straight in a level (about 10 s), no inject script needed; it works for
  two instances in one session too.
- Room keys are global on the room-finder server: use a random key per
  test. `TEST` is already taken, and a host with a taken key gets
  "room key in use, choose another".
- Useful log lines: `session: host :27542`, `room "<KEY>" open`,
  `room settings changed: restarting the session`, `title phase <ph>,<sub>`.
- Anything visual the user should judge (look, timing) still needs their
  eyes: say what was not seen on screen.

## Engine and mod facts that cost time to find

- Mod settings: the in-game Apply writes `openpete.toml`, but a prebuilt mod
  (DLL, no `src/`) is never hot-reloaded; only its config is re-parsed. The
  mod polls its settings every 30 ticks (`poll_settings` in `spyro_mp.c`)
  and restarts the session when they change. Read settings through the mod
  API each time; never cache them at entry only.
- Menus: settings pages map through tables (`SET_MAIN`, `SET_VIS`,
  `SET_PREF`, `set_row`) in `core/ui/openpete_menu.c`; add a row to a table,
  not to the dispatch.
- The native flame renderer (`games/common/renderer/flame.c`) draws a flame
  only while its record's `m_IsFlameActive` (+0x98) is set; remote flames
  set it per ghost and restore the local value.
- Title screen phases, the memory card skip and the LOADING timing are in
  `games/spyro-2/RAM_MAP.md` and `draw_title_entries` in `spyro_mp.c`.
- The upstream project's own docs are in `docs/` (mkdocs) and its code is
  heavily commented: grep the header of a subsystem before guessing.
- Shell scripts must keep LF line endings: Python's `open(p, 'w')` on
  Windows writes CRLF, and WSL's bash then fails with
  "set: pipefail: invalid option name". Write with `newline='\n'`.
- Paths from Git Bash to WSL: pass `cygpath -m` (forward slashes) to
  `wslpath`; backslashes are lost on the way.
- New scripts that set `OPENPETE_*` variables must mention `WSLENV` (or carry
  the marker `wslenv-guard: no-launch`), or the engine build's wslenv fence
  fails.
