# SpyroMP 2 development reference

## Building

The engine builds in a podman container inside WSL (distro `archlinux`),
from a clone of the engine at `~/openpete` in WSL, not from this checkout.
The scripts copy this checkout's changes into that clone.

- Engine (2 to 10 minutes, run it in the background), from Git Bash:
  `bash scripts/dev/build-engine.sh` (add `game` to also rebuild the
  recompiled game, needed only when game code changes). It copies every
  file changed against HEAD under `core games scripts cmake CMakeLists.txt`
  into `~/openpete`, builds Windows and stages the result into
  `.build/SpyroMP 2/`. Log: `.build/SpyroMP 2/logs/engine-build.log`.
  After a merge, pull or checkout the clone does not have the new commits:
  pass the commit to copy from, `SYNC_BASE=HEAD~1 bash scripts/dev/build-engine.sh`
  (any commit the clone already matches).
- Bundled mods (`mods/bundled.txt`, such as Crash): `bash scripts/dev/stage-mods.sh`. The two
  build scripts of this list run it too. It keeps each mod's `data/` and `config.toml`.
- Multiplayer only (seconds, no WSL): `bash scripts/dev/build-mod.sh`. A multiplayer-only
  change needs only this; a mod API change needs both.
- First-time WSL setup: `scripts/dev/decomp-wsl.sh <disc .bin>` (run in WSL)
  extracts the game sources; it needs the PsyQ headers at `~/psyq/include47`.

The container build enforces the following checks.

- `python scripts/fences/host_control_coverage.py tree .`: every menu row
  setter must belong to a registry row; a setter outside one needs a
  `/* host-control: exempt: <reason> */` comment.
- Other fences live in `scripts/fences/`; the build log names the one that
  failed.

## Optional automated testing

Prefer owner playtesting. Use the script only when a short automated check
is practical or the owner requests one.

`bash scripts/dev/run.sh <seconds> [inject script]` launches the staged game
with a virtual pad and inputs active without focus, with normal game settings
ignored. It uses a fresh sandbox in `.ignore/test-runs/` for test cards, logs,
and screenshots, and a copy of the SpyroMP mod. Networking defaults to off.
The optional `RUN_LOG` overrides the run log destination.
`RUN_MODS="mods/crash2"` copies mods into the run.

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
- `SPYRO_MP_LANGUAGE=spanish` (or english) overrides the language setting.
  `SPYRO_MP_TEST_TALK=<moby>[,<moby>...]` stands before each character in turn
  and queues its talk. Some also need `pad north` presses in the script.
- To check sound, point `ALSOFT_CONF` at a file with `[general]`,
  `drivers = wave`, `[wave]` and `file = <path>.wav`: the game records its
  output there, and it can be correlated with a decoded clip.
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

## Engine keys removed by default

OpenPete binds these development keys. SpyroMP leaves them unbound because a
stray press can change the camera, stop the engine or desync a room. The
actions still work. To use one again, add it to `openpete.toml` under
`[keys.host]`, for example `devui = "M"`. To ship it again, change its default
in `core/include/openpete_keymap.h`.

| Action | Old key | Effect |
| --- | --- | --- |
| `devui` | `M` | open or close the dev overlay |
| `freecam` | `F` | fly the camera while Spyro stands still |
| `teleport` | `T` | bring Spyro to the free camera |
| `camlock` | `G` | lock the view while the game runs |
| `interp_toggle` | `I` | toggle frame interpolation |
| `lod_toggle` | `L` | toggle the distant level detail |
| `pause` | `F7` | pause or resume the engine |
| `frame_step` | `F8` | advance one tick while paused |
| `bug_report` | `F9` | write a bug report zip |
| `rewind` | `Backspace` | hold to rewind, needs `--rewind` |
| `turbo` | `Tab` | hold to fast-forward |
| `fillpick` | `P` | toggle the fill-tag inspector |
| `fillpick_preview` | `H` | inspector: toggle the preview |
| `fillpick_fill` | `Y` | inspector: mark as fill |
| `fillpick_nofill` | `N` | inspector: mark as not fill |
| `fillpick_none` | `B` | inspector: clear the mark |
| `fillpick_undo` | `U` | inspector: undo |

The free camera is now the `/fc` chat command, allowed by the Freecam cheat.
The save-state keys act only while their cheat is on. OpenPete had them on `1`, `2` and `3`; they are now `F1`, `F2` and `F3`.

## Engine and mod facts that cost time to find

- If a test window takes 30 to 50 seconds to appear, SDL is waiting on its
  gamepad backends. Export `SDL_JOYSTICK_GAMEINPUT=0 SDL_JOYSTICK_WGI=0
  SDL_JOYSTICK_DIRECTINPUT=0` before launching. The virtual pad still works.
  Measured on 2026-12-25: 30 seconds down to 0.2.
- `build-engine.sh` copies only the files that differ from HEAD. A file put back
  to its committed version stays modified in `~/openpete`: copy it there by hand.
- Boot delays in exact steps of 5 s come from SDL's gamepad search, not from
  loading. The game leaves DirectInput out unless a connected pad needs it.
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

Scripted runs also read a physical controller. If one is connected, set
`SDL_GAMECONTROLLER_IGNORE_DEVICES=0x045e/0x028e` (its vendor and product IDs)
so its input cannot pause the game or leave the level mid-test.
