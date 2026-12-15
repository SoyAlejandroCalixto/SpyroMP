"""Build cache layout and one-time downloads (framework sources, compiler
pack, libraries the framework builds with).

Nothing of the games is downloaded. Every download is pinned in catalog.DEPS
by SHA256 and comes from its original source.
"""
from __future__ import annotations

import hashlib
import io
import os
import shutil
import ssl
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path
from typing import Callable, Optional

from .catalog import DEPS, FRAMEWORK, FRAMEWORK_STAMP, OVERLAY_TOOLCHAIN, THIRD_PARTY

IS_WINDOWS = os.name == "nt"
Progress = Callable[[float, str], None]


def data_dir() -> Path:
    """Build cache: framework, toolchain, downloads and game projects.
    <repo>/.build unless SPYRO_BUILD_HOME says otherwise."""
    override = os.environ.get("SPYRO_BUILD_HOME")
    base = Path(override) if override else app_dir() / ".build"
    base.mkdir(parents=True, exist_ok=True)
    return base


def app_dir() -> Path:
    """Repository root (holds kits/)."""
    return Path(__file__).resolve().parent.parent


def framework_dir() -> Path:
    return data_dir() / "framework" / FRAMEWORK_STAMP


def python_exe() -> Path:
    return Path(sys.executable)


# ---------------------------------------------------------------- downloads

def _download(url: str, progress: Optional[Progress], label: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "psxrecomp-build"})
    ctx = ssl.create_default_context()
    with urllib.request.urlopen(req, context=ctx, timeout=60) as r:
        total = int(r.headers.get("Content-Length") or 0)
        buf = io.BytesIO()
        while True:
            chunk = r.read(1 << 16)
            if not chunk:
                break
            buf.write(chunk)
            if progress:
                frac = buf.tell() / total if total else 0.0
                mb = buf.tell() / 1e6
                progress(frac, f"{label} – {mb:.1f} MB")
        return buf.getvalue()


class DownloadError(RuntimeError):
    pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _download_to(url: str, dest: Path, progress: Optional[Progress], label: str) -> None:
    req = urllib.request.Request(url, headers={"User-Agent": "psxrecomp-build"})
    ctx = ssl.create_default_context()
    with urllib.request.urlopen(req, context=ctx, timeout=60) as r, open(dest, "wb") as out:
        total = int(r.headers.get("Content-Length") or 0)
        done = 0
        while True:
            chunk = r.read(1 << 16)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if progress:
                progress(done / total if total else 0.0, f"{label} – {done / 1e6:.1f} MB")


def fetch(dep_id: str, progress: Optional[Progress] = None, label: str = "") -> Path:
    """Download a pinned file from its original source into
    downloads/ and return its path. A file whose SHA256 does not match is
    never used. The caller deletes the file when done with it."""
    dep = DEPS[dep_id]
    folder = data_dir() / "downloads"
    folder.mkdir(parents=True, exist_ok=True)
    dest = folder / dep.file
    if dest.exists() and (not dep.sha256 or sha256_file(dest) == dep.sha256):
        return dest
    part = dest.with_name(dest.name + ".part")
    problems = []
    urls = [dep.url]
    for url in urls:
        try:
            _download_to(url, part, progress, label or dep.file)
        except Exception as exc:  # noqa: BLE001
            problems.append(f"{url}: {exc}")
            continue
        got = sha256_file(part)
        if dep.sha256 and got != dep.sha256:
            problems.append(f"{url}: checksum {got} instead of {dep.sha256}")
            continue
        part.replace(dest)
        return dest
    part.unlink(missing_ok=True)
    raise DownloadError(f"Could not download {dep.file}:\n" + "\n".join(problems))


def _extract_github_zip(blob: "bytes | Path", dest: Path) -> None:
    """GitHub source zips have one top folder; strip it."""
    src = blob if isinstance(blob, Path) else io.BytesIO(blob)
    with zipfile.ZipFile(src) as z:
        names = z.namelist()
        top = names[0].split("/")[0] + "/"
        for info in z.infolist():
            if not info.filename.startswith(top):
                continue
            rel = info.filename[len(top):]
            if not rel:
                continue
            target = dest / rel
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with z.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)
            mode = (info.external_attr >> 16) & 0o777
            if mode & 0o111 and not IS_WINDOWS:
                os.chmod(target, mode)


def ensure_framework(progress: Optional[Progress] = None) -> Path:
    """Assemble psxrecomp + recomp-ui (+ psxrecomp submodules) at the pins."""
    from . import framework_patches
    root = framework_dir()
    marker = root / ".complete"
    if marker.exists():
        framework_patches.apply(root)   # also upgrades an already downloaded framework
        ensure_third_party(root, progress)
        return root
    tmp = root.with_name(root.name + ".partial")
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    local = os.environ.get("SPYRO_FRAMEWORK_SRC")  # developer/offline override
    items = list(FRAMEWORK.items())
    for i, (name, (repo, sha, rel)) in enumerate(items):
        dest = tmp / rel
        dest.mkdir(parents=True, exist_ok=True)
        base = i / len(items)

        def sub(frac: float, msg: str, base=base) -> None:
            if progress:
                progress(base + frac / len(items), msg)

        if local:
            src = Path(local) / rel
            shutil.copytree(src, dest, dirs_exist_ok=True,
                            ignore=shutil.ignore_patterns(".git", "build", "__pycache__"))
            sub(1.0, f"{name} kopiert")
        else:
            archive = fetch("framework:" + name, sub, f"Framework: {name}")
            _extract_github_zip(archive, dest)
            archive.unlink(missing_ok=True)
    framework_patches.apply(tmp)
    shutil.rmtree(root, ignore_errors=True)
    tmp.rename(root)
    marker.write_text(FRAMEWORK_STAMP)
    ensure_third_party(root, progress)
    return root


def ensure_third_party(root: Path, progress: Optional[Progress] = None) -> None:
    """Put the libraries the framework builds with into its third_party/, so
    building needs no download. Best effort: if one is missing the framework
    still tries its own download, as before."""
    folder = root / "psxrecomp" / "third_party"
    if not folder.is_dir():
        return
    for dep_id in THIRD_PARTY:
        dep = DEPS[dep_id]
        target = folder / dep.file
        if target.exists() and sha256_file(target) == dep.sha256:
            continue
        try:
            archive = fetch(dep_id, progress, dep.file)
            shutil.copyfile(archive, target)
            archive.unlink(missing_ok=True)
        except Exception:  # noqa: BLE001
            target.unlink(missing_ok=True)


def ensure_overlay_toolchain(project: Path, progress: Optional[Progress] = None) -> None:
    """Put the overlay toolchain archives into the project's download cache, so
    PSXRecomp takes them (it checks the SHA256) instead of downloading them again. Kept once in downloads/overlay-toolchain/ for every game. Best
    effort: if one is missing, PSXRecomp still tries its own download."""
    shared = data_dir() / "downloads" / "overlay-toolchain"
    cache = project / ".cache" / "overlay-toolchain"
    for dep_id, name in OVERLAY_TOOLCHAIN["windows" if IS_WINDOWS else "linux"].items():
        dep = DEPS[dep_id]
        keep = shared / name
        try:
            if not (keep.exists() and sha256_file(keep) == dep.sha256):
                archive = fetch(dep_id, progress, dep.file)
                shared.mkdir(parents=True, exist_ok=True)
                shutil.move(str(archive), keep)
            cache.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(keep, cache / name)
        except Exception:  # noqa: BLE001
            (cache / name).unlink(missing_ok=True)


def link_dir(target: Path, link: Path) -> None:
    """Directory link without admin rights: junction on Windows, symlink elsewhere."""
    if link.is_symlink() or link.exists():
        if link.is_symlink() or _is_junction(link):
            link.unlink() if link.is_symlink() else os.rmdir(link)
        else:
            shutil.rmtree(link)
    link.parent.mkdir(parents=True, exist_ok=True)
    if IS_WINDOWS:
        import _winapi
        _winapi.CreateJunction(str(target), str(link))
    else:
        link.symlink_to(target, target_is_directory=True)


def _is_junction(p: Path) -> bool:
    try:
        return bool(os.readlink(p)) and not p.is_symlink()
    except (OSError, ValueError):
        return False
