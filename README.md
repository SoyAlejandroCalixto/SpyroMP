# Spyro recomp (source)

Native PC builds of the PlayStation Spyro games through static recompilation
([PSXRecomp](https://github.com/mstan/psxrecomp)), from **your own** disc
images. No game data or game code is included.

## Layout

- `kits/<edition>/` – one PSXRecomp project per game and region
  (`spyro1`, `spyro1-ntsc`, `spyro2`, `spyro2-ntsc`, `spyro3`, `spyro3-ntsc`,
  `spyro3-ntsc-v10`). `kits/common/` holds the shared game-side sources
  (in-game menu, save-state UI, widescreen, border crop) that every kit copies.
- `buildtools/` – disc identification, pinned framework/toolchain downloads
  (SHA256-checked) and the patches applied to the framework.
- `build.py` – builds one game from a `.cue`.

## Build

Needs Python 3.10+. On Windows the pinned cmake + clang pack is downloaded;
on Linux the system compiler is used.

```
python build.py path/to/game.cue
```

The disc is identified by its serial and verified (size + SHA-1). Output:
`.build/games/<edition>/project/build-release/<Exe>`.

Options: `--clean` (fresh project), `--skip-generate` (reuse generated C
after kit-only changes), `--no-verify`, `--kit <folder>`,
`SPYRO_BUILD_HOME=<dir>` to move the `.build` cache.

## Spyro 2 multiplayer (NTSC-U, work in progress)

Phase 1: several Spyros in the same level see each other. One player hosts
(their game is the server, no dedicated server); the others join over UDP.
Configure `multiplayer.ini` next to `Spyro2NTSC.exe` (`mode = host|join`,
`address`, `port`, `name`, `max_players` 1–24), or the `SPYRO_MP_*`
environment variables. Sources: `kits/spyro2-ntsc/spyro_mp*.{c,cpp,h}`.
`tools/` holds the reverse-engineering helpers (debug-server client, MIPS
xref/disassembler).

## Supported discs

| Kit | Game | Serial |
|---|---|---|
| spyro1 | Spyro the Dragon (PAL) | SCES-01438 |
| spyro1-ntsc | Spyro the Dragon (NTSC-U) | SCUS-94228 |
| spyro2 | Spyro 2: Gateway to Glimmer (PAL, `.sbi` required) | SCES-02104 |
| spyro2-ntsc | Spyro 2: Ripto's Rage! (NTSC-U) | SCUS-94425 |
| spyro3 | Spyro: Year of the Dragon (PAL, `.sbi` required) | SCES-02835 |
| spyro3-ntsc | Spyro: Year of the Dragon (NTSC-U v1.1) | SCUS-94467 |
| spyro3-ntsc-v10 | Spyro: Year of the Dragon (NTSC-U v1.0) | SCUS-94467 |

## License

PolyForm Noncommercial 1.0.0 – see `LICENSE` (keep its `Required Notice`).
