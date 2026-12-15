#!/usr/bin/env python3
"""Build one of the Spyro games from your own disc image.

    python build.py <path-to.cue> [--kit spyro2-ntsc] [--no-verify] [--clean]

The disc is identified by its boot serial and checked against the known
pressing (size + SHA-1). The framework (PSXRecomp, pinned in
buildtools/catalog.py) is fetched once into .build/framework/, the kit is
copied to .build/games/<edition>/project/, the game code is generated from
the disc there and compiled. The executable ends up in
.build/games/<edition>/project/build-release/.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

from buildtools import discs, tools
from buildtools.catalog import EDITIONS_BY_ID


def log(msg: str) -> None:
    print(f"[build] {msg}", flush=True)


def progress(frac: float, msg: str) -> None:
    print(f"\r[build] {msg} ({frac * 100:5.1f}%)   ", end="", flush=True)


def ensure_toolchain(fw: Path) -> str:
    """cmake + clang pack, pinned; returns its bin dir ('' = use the system's)."""
    work = tools.data_dir() / "tools"
    work.mkdir(parents=True, exist_ok=True)
    base = [sys.executable, str(fw / "psxrecomp" / "psxrecomp_cli.py"), "ensure-toolchain",
            "--project-root", str(work), "--json-progress"]

    def run(argv):
        import json
        out = subprocess.run(argv, cwd=work, capture_output=True, text=True, encoding="utf-8",
                             errors="replace")
        bin_dir = ""
        for line in out.stdout.splitlines():
            s = line.strip()
            if s.startswith("{") and '"result"' in s:
                try:
                    bin_dir = json.loads(s).get("toolchain_bin", "") or bin_dir
                except ValueError:
                    pass
        return (bin_dir if out.returncode == 0 else ""), out

    bin_dir, out = run(base + ["--no-download"])
    if bin_dir:
        return bin_dir
    if tools.IS_WINDOWS:
        pack = tools.fetch("toolchain", progress, "Compiler")
        print()
        bin_dir, out = run(base + ["--from-zip", str(pack)])
    else:
        return ""   # Linux: system compiler
    if not bin_dir:
        sys.exit("toolchain install failed:\n" + "\n".join((out.stdout + out.stderr).splitlines()[-12:]))
    return bin_dir


def run_cli(argv: list[str], cwd: Path, toolchain_bin: str) -> None:
    env = dict(os.environ, PYTHONUNBUFFERED="1", PYTHONIOENCODING="utf-8")
    if toolchain_bin:
        # The toolchain's own DLLs must win over e.g. Git's.
        env["PATH"] = toolchain_bin + os.pathsep + env.get("PATH", "")
        env["PSXRECOMP_TOOLCHAIN_DIR"] = str(Path(toolchain_bin).parent)
    log("$ " + " ".join(argv))
    rc = subprocess.call(argv, cwd=cwd, env=env)
    if rc != 0:
        sys.exit(f"step failed (exit {rc})")


def write_settings(product: Path, cue: str) -> None:
    """Boot straight into the game (no per-game launcher) from this disc."""
    settings = product / "settings.toml"
    if settings.exists():
        return
    product.mkdir(parents=True, exist_ok=True)
    settings.write_text(
        "[launcher]\nskip_launcher = true\n\n"
        f"[disc]\npath = \"{Path(cue).as_posix()}\"\n", encoding="utf-8")


MULTIPLAYER_INI = """# Spyro 2 multiplayer (phase 1). Environment variables SPYRO_MP_MODE,
# SPYRO_MP_ADDR, SPYRO_MP_PORT, SPYRO_MP_NAME, SPYRO_MP_MAX override these.
mode = off            # off | host | join
address = 127.0.0.1   # host to join (join only)
port = 27542          # UDP; the host must be reachable on it
name = Spyro
max_players = 8       # 1..24 (host only)
"""


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cue", help="the disc image's .cue file")
    ap.add_argument("--kit", help="kit folder under kits/ (default: from the disc)")
    ap.add_argument("--no-verify", action="store_true", help="skip the SHA-1 check of the image")
    ap.add_argument("--clean", action="store_true", help="delete the game's project folder first")
    ap.add_argument("--skip-generate", action="store_true", help="reuse generated/ (kit-only changes)")
    ap.add_argument("--debug-tools", action="store_true",
                    help="build with PSX_DEBUG_TOOLS=ON (GP0 ring, frame capture) for reverse engineering")
    a = ap.parse_args()

    cue = str(Path(a.cue).resolve())
    chk = discs.identify(cue)
    if not chk.ok:
        sys.exit(f"disc: {chk.message}")
    log(f"disc: {chk.title} ({chk.region}, {chk.serial})")
    if not a.no_verify:
        chk = discs.verify(chk, lambda f: progress(f, "verifying image"))
        print()
        if not chk.ok:
            sys.exit(f"disc: {chk.message}")
    edition = EDITIONS_BY_ID[chk.game_id]
    kit = a.kit or chk.kit or edition.kit

    fw = tools.ensure_framework(progress)
    print()
    toolchain_bin = ensure_toolchain(fw) if tools.IS_WINDOWS else ""

    proj = tools.data_dir() / "games" / edition.id / "project"
    if a.clean and proj.exists():
        for linked in ("psxrecomp", "recomp-ui"):
            lp = proj / linked
            if lp.is_symlink():
                lp.unlink()
            elif lp.exists() and tools.IS_WINDOWS:
                try:
                    os.rmdir(lp)
                except OSError:
                    pass
        shutil.rmtree(proj)
    shutil.copytree(tools.app_dir() / "kits" / kit, proj, dirs_exist_ok=True)
    tools.link_dir(fw / "psxrecomp", proj / "psxrecomp")
    tools.link_dir(fw / "recomp-ui", proj / "recomp-ui")
    toml = proj / "game.toml"
    toml.write_text(toml.read_text(encoding="utf-8").replace("@DISC@", Path(cue).as_posix()), encoding="utf-8")
    tools.ensure_overlay_toolchain(proj)

    cli = str(proj / "psxrecomp" / "psxrecomp_cli.py")
    t0 = time.time()
    if not a.skip_generate or not (proj / "generated").exists():
        run_cli([sys.executable, cli, "generate", "--config", "game.toml", "--project-root", ".",
                 "--disc", cue], proj, toolchain_bin)
    run_cli([sys.executable, cli, "rebuild", "--config", "game.toml", "--project-root", ".",
             "--build-dir", "build-release", "--no-pgo",
             *(["--no-toolchain-download"] if toolchain_bin else []),
             f"--cmake-extra=-DPSX_DEBUG_TOOLS={'ON' if a.debug_tools else 'OFF'}"], proj, toolchain_bin)

    product = proj / "build-release"
    exe = product / (edition.exe + (".exe" if tools.IS_WINDOWS else ""))
    if not exe.exists():
        sys.exit(f"no executable at {exe}")
    for big in (proj / "disc").glob("*.bin"):   # copy of the disc made by generate
        big.unlink(missing_ok=True)
    write_settings(product, cue)
    if (tools.app_dir() / "kits" / kit / "spyro_mp.c").exists() and not (product / "multiplayer.ini").exists():
        (product / "multiplayer.ini").write_text(MULTIPLAYER_INI, encoding="utf-8")
    log(f"done in {time.time() - t0:.0f}s: {exe}")


if __name__ == "__main__":
    main()
