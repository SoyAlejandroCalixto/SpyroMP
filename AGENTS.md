# Notes for coding agents

SpyroMP aims to run all three original Spyro games natively with online
multiplayer, starting with Spyro 2. This repo is our MIT OpenPete fork
(upstream remote `upstream`). OpenPete's mod loader and SDK support mods.
The Spyro 2 online implementation lives in `mods/spyro-mp/`. The earlier
standalone PSXRecomp port is available via the `psxrecomp-port` tag.

## Owner rules

- Rebuild after code changes. Run `bash scripts/dev/build-mod.sh` for the
  multiplayer mod and `bash scripts/dev/build-engine.sh` for engine changes.
  Build both for mod API changes. Add `game` to the engine script when the
  recompiled game code changes.
- The owner handles in-game verification by default. For visual or gameplay
  requests, deliver the build and describe the change. Run brief automated
  checks when they are easy and materially useful. Avoid gameplay navigation
  and repeated inputs. Say which checks you ran.
- Start debugging with logs. If they lack the evidence needed, add targeted,
  opt-in diagnostics so the behavior can be verified from logs in future runs.
  Use read-only RAM inspection when useful. Never take screenshots of the
  owner's running game unless they are strictly necessary to diagnose or
  verify the issue and the evidence cannot be obtained through diagnostics.
- Never send OS-level clicks or keystrokes to the game. Use only its
  in-process injection if a scripted check is warranted. The owner authorizes
  stopping open Spyro game processes when needed, including to unblock a
  build. For other processes, stop only those you started.
- Protect real memory cards and save data. Tests use an isolated copy or fresh
  cards, never the active cards. The owner runs sudo and handles passwords.
- The executable boots straight into the game. Settings belong in the
  in-game menus. Commit and push only when asked.

## Workspace

- `core/` holds the engine. `games/spyro-2/` holds the game glue and RAM map.
  `mods/spyro-mp/` holds the multiplayer mod.
- `.build/SpyroMP 2/` holds the staged Windows executable, SDK, and mod.
  Build logs go to `.build/SpyroMP 2/logs/`.
- `.local/SpyroMP 2/` holds the owner's disc, cards and local configuration
  backups. The staged build reads its active cards there. Keep non-recreatable
  files out of the build tree. Preserve legacy cards if found.
- `.ignore/` is disposable exchange and scratch space for incoming assets,
  extraction, captures, and test runs. Move anything worth keeping out of it.
  `.local/cleanup-review/` holds material retained from the cleanup for review.
  `PLAN.md` is local and gitignored.
- Update `PLAN.md` as work progresses. Record completed work, verification
  results and any follow-up still pending.
- See [the development reference](scripts/dev/README.md) for WSL setup,
  troubleshooting, and optional in-process tests.

## Reverse engineering

Read `games/<game>/RAM_MAP.md` before reverse engineering or accessing game
memory. Record reusable discoveries there as soon as they are found, with
their provenance and runtime verification status. Correct entries that turn
out wrong. Create a map when a game first needs one.
