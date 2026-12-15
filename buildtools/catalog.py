"""Static facts about the supported games and the pinned framework."""
from __future__ import annotations

from dataclasses import dataclass, field


@dataclass(frozen=True)
class DiscVersion:
    region: str          # "PAL" | "NTSC-U"
    serial: str          # "SCES-02104"
    bin_size: int
    bin_sha1: str
    needs_sbi: bool      # LibCrypt-protected pressing
    kit: str = ""        # kit folder for this pressing ("" = the edition's kit)


@dataclass(frozen=True)
class Edition:
    """One regional version of a game. Built, installed, configured and saved
    on its own (own folder, own memory cards); the library shows the editions
    of a game on one card. PAL editions keep the plain game id ("spyro1"), so
    installs from before NTSC support stay valid."""
    id: str              # "spyro1" | "spyro1-ntsc"
    game: str            # base game id: "spyro1"
    region: str          # "PAL" | "NTSC"
    number: int
    title: str
    subtitle: str
    year: int
    exe: str             # product executable basename (no .exe)
    kit: str             # folder under kits/
    versions: tuple = field(default_factory=tuple)


# Base games, in library order.
GAME_IDS = ("spyro1", "spyro2", "spyro3")

EDITIONS: tuple[Edition, ...] = (
    Edition("spyro1", "spyro1", "PAL", 1, "Spyro the Dragon", "The first adventure", 1998, "Spyro1", "spyro1",
            (DiscVersion("PAL", "SCES-01438", 732391632,
                         "52bba2f6a7eec6ac7dc4d08de13a01b0bbce30b6", False),)),
    Edition("spyro1-ntsc", "spyro1", "NTSC", 1, "Spyro the Dragon", "The first adventure", 1998,
            "Spyro1NTSC", "spyro1-ntsc",
            (DiscVersion("NTSC-U", "SCUS-94228", 661547040,
                         "cf3ce6bedeb89dfbc40990336180f3b9b0f40d9f", False),)),
    Edition("spyro2", "spyro2", "PAL", 2, "Spyro 2: Gateway to Glimmer", "Ripto attacks", 1999, "Spyro2", "spyro2",
            (DiscVersion("PAL", "SCES-02104", 747300960,
                         "c394b2d061b7ea6f693275f92a622191db57c7e5", True),)),
    Edition("spyro2-ntsc", "spyro2", "NTSC", 2, "Spyro 2: Ripto's Rage!", "Ripto attacks", 1999,
            "Spyro2NTSC", "spyro2-ntsc",
            (DiscVersion("NTSC-U", "SCUS-94425", 565371408,
                         "b3a28f8c5ec02dfbd1f9bd47adbe1d75186a5d3f", False),)),
    Edition("spyro3", "spyro3", "PAL", 3, "Spyro: Year of the Dragon", "The stolen dragon eggs", 2000,
            "Spyro3", "spyro3",
            (DiscVersion("PAL", "SCES-02835", 747418560,
                         "f1b46e4025b55d7a9791fd5a5fc5eadb167d723c", True),)),
    # Two NTSC pressings with the same serial: v1.1 (Greatest Hits /
    # Collector's Edition) and the original v1.0. Either one builds the same
    # edition; which one it was is only recorded, never shown.
    Edition("spyro3-ntsc", "spyro3", "NTSC", 3, "Spyro: Year of the Dragon", "The stolen dragon eggs", 2000,
            "Spyro3NTSC", "spyro3-ntsc",
            (DiscVersion("NTSC-U", "SCUS-94467", 664806912,
                         "81eae747fbd9b2ff75ae5b3e24287bb25fcb516a", False),
             DiscVersion("NTSC-U", "SCUS-94467", 597250416,
                         "9df489e2420988494691c9193fe74dec4b1dbfcd", False, kit="spyro3-ntsc-v10"))),
)

EDITIONS_BY_ID = {e.id: e for e in EDITIONS}

# Framework sources, pinned. Downloaded once as GitHub source archives into
# the data folder; nothing of the games is ever downloaded.
FRAMEWORK = {
    "psxrecomp": ("mstan/psxrecomp", "d880ed91fc31f834769d7f5bf4b3b4b55df7c013", "psxrecomp"),
    "recomp-ui": ("RetroPortingToolKit/recomp-ui", "544c5c3a593951616d91e779c2fca62dcf683f80", "recomp-ui"),
    "recomp-net": ("RetroPortingToolKit/recomp-net", "c28e2391e2f2cb639c08b2ff24bb030248b8cd4f",
                   "psxrecomp/lib/recomp-net"),
    "rbengine": ("RetroPortingToolKit/rbengine", "28a2a472986a7d692d0378a22e756b0936413507",
                 "psxrecomp/lib/retcomm-rbengine"),
}
FRAMEWORK_STAMP = "-".join(v[1][:8] for v in FRAMEWORK.values())

# ------------------------------------------------------------------ downloads
# Every file the build downloads, pinned by name and SHA256, from its original
# source. A new framework pin or toolchain version needs new hashes here.
TOOLCHAIN_VERSION = "v1.0.14"


@dataclass(frozen=True)
class Dep:
    file: str      # file name (also in the framework's third_party/)
    sha256: str
    url: str       # original source


FRAMEWORK_SHA256 = {
    "psxrecomp": "2bb21e9d4c22e59284d94ca2680cc9149d8cd81c02e246e33bba9b4978b2e650",
    "recomp-ui": "84882dabd925cc995f43e84c00118bf9098bfefe72a787c03fa684d1e4e10895",
    "recomp-net": "4e79a951da231fc3216613dc201f7659cd2f7ba970a41c49360df253c5d73837",
    "rbengine": "d15734e40d71fa8e0d81e179e121eb9086c49fb2ce57d9e68695dd320c51f20f",
}

DEPS: dict[str, Dep] = {
    "toolchain": Dep(f"cmake-clang-v1-windows-x64-{TOOLCHAIN_VERSION}.zip",
                     "28da9742385e7ff875b3d9311e8ed89dbdc84f27b6ecba2bc0d0acc11f6d2b4d",
                     "https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/"
                     f"{TOOLCHAIN_VERSION}/cmake-clang-v1-windows-x64.zip"),
    # Libraries the framework would otherwise fetch while building; the app puts
    # them into psxrecomp/third_party/ (file names and hashes as in its
    # deps.manifest, so the framework takes them instead of downloading).
    "SDL3": Dep("SDL3-3.4.10.tar.gz", "12b34280415ec8418c864408b93d008a20a6530687ee613d60bfbd20411f2785",
                "https://github.com/libsdl-org/SDL/releases/download/release-3.4.10/SDL3-3.4.10.tar.gz"),
    "psx_zlib": Dep("zlib-1.3.1.tar.gz", "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23",
                    "https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz"),
    "psx_openxr_sdk": Dep("OpenXR-SDK-b76b80adaf65ac3ad6cc1ce61974fb29a5d02352.tar.gz",
                          "fb8962fe83ca8a5987ebb3d717aa297ea355540449fa230b25307824eab800f4",
                          "https://github.com/KhronosGroup/OpenXR-SDK/archive/"
                          "b76b80adaf65ac3ad6cc1ce61974fb29a5d02352.tar.gz"),
    "psx_libwebp": Dep("libwebp-4fa21912338357f89e4fd51cf2368325b59e9bd9.tar.gz",
                       "923f3382a47a2af185c3240c954cf004428b237bd7317413a95146d01eb4b94b",
                       "https://codeload.github.com/webmproject/libwebp/tar.gz/"
                       "4fa21912338357f89e4fd51cf2368325b59e9bd9"),
}
# The overlay toolchain PSXRecomp bundles with each game (an interpreter and
# TinyCC for translating level code while playing). PSXRecomp would download
# these itself on every build; the build puts them into the
# project's download cache first (.cache/overlay-toolchain, under the names
# below), where PSXRecomp checks the SHA256 and takes them. Pins and names as
# in the framework's tools/release_stage.py TOOLCHAIN_PINS.
DEPS.update({
    "overlay_python_win": Dep("python-3.13.1-embed-amd64.zip",
                              "7b7923ff0183a8b8fca90f6047184b419b108cb437f75fc1c002f9d2f8bcec16",
                              "https://www.python.org/ftp/python/3.13.1/python-3.13.1-embed-amd64.zip"),
    "overlay_tcc_win": Dep("tcc-0.9.27-win64-bin.zip",
                           "34a721949a2583fdff725312da092fa0f5f1f284b702e6f811c6954714faabb2",
                           "https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27-win64-bin.zip"),
    "overlay_python_linux": Dep("cpython-3.13.1-20250115-x86_64-linux-install_only_stripped.tar.gz",
                                "56817aa976e4886bec1677699c136cb01c1cdfe0495104c0d8ef546541864bbb",
                                "https://github.com/astral-sh/python-build-standalone/releases/download/"
                                "20250115/cpython-3.13.1%2B20250115-x86_64-unknown-linux-gnu-"
                                "install_only_stripped.tar.gz"),
    "overlay_tcc_src": Dep("tcc-0.9.27.tar.bz2",
                           "de23af78fca90ce32dff2dd45b3432b2334740bb9bb7b05bf60fdbfc396ceb9c",
                           "https://download.savannah.gnu.org/releases/tinycc/tcc-0.9.27.tar.bz2"),
    "overlay_musl": Dep("musl-1.2.5.tar.gz",
                        "a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4",
                        "https://musl.libc.org/releases/musl-1.2.5.tar.gz"),
})
# dep id -> file name PSXRecomp looks for in its download cache, per platform
OVERLAY_TOOLCHAIN = {
    "windows": {"overlay_python_win": "python-3.13.1-embed-amd64.zip",
                "overlay_tcc_win": "tcc-0.9.27-win64-bin.zip"},
    "linux": {"overlay_python_linux": "cpython-3.13.1+20250115-x86_64-unknown-linux-gnu-install_only_stripped.tar.gz",
              "overlay_tcc_src": "tcc-0.9.27.tar.bz2",
              "overlay_musl": "musl-1.2.5.tar.gz"},
}
for _name, (_repo, _sha, _rel) in FRAMEWORK.items():
    DEPS["framework:" + _name] = Dep(f"{_name}-{_sha}.zip", FRAMEWORK_SHA256[_name],
                                     f"https://codeload.github.com/{_repo}/zip/{_sha}")
THIRD_PARTY = ("SDL3", "psx_zlib", "psx_openxr_sdk", "psx_libwebp")
