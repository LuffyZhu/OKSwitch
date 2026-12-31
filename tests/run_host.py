"""Build and run the offline OKSwitch regression suite outside the Switch toolchain."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "tmp" / "host-tests"
WINDOWS = os.name == "nt"
# Each executable links only the production units it exercises. Some targets
# supply deliberately fake HTTP/clock implementations for deterministic tests.
TESTS = {
    "persistence": ("config/JsonStore media/PlaybackHistory media/YouTubeHistory", "jansson"),
    "catalog": ("media/CatalogLoader", "sdl2"),
    "search": ("media/SearchIndex", "sdl2"),
    "node_selector": ("net/NodeSelector", "sdl2"),
    "http_sample": ("net/HttpClient", "sdl2 libcurl"),
    "feed": ("media/YouTubeProvider ui/PosterCache config/JsonStore",
             "sdl2 jansson libavcodec libswscale libavutil mbedcrypto"),
    "text": ("ui/TextCache", "sdl2 SDL2_ttf"),
    "media_input": ("", "sdl2 libavformat libavcodec libavutil libcurl mbedcrypto"),
    "player": ("media/VideoPlayer", "sdl2 libavformat libavfilter libavcodec libswresample "
               "libswscale libavutil libcurl mbedcrypto"),
}


def windows_flags(args):
    if not shutil.which("cl.exe"):
        raise SystemExit("Run from an x64 Visual Studio Developer PowerShell.")
    def package(pattern):
        found = list(args.deps.glob(pattern))
        if len(found) != 1:
            raise SystemExit(f"Expected one {pattern} under {args.deps}, got {found}")
        return found[0]
    sdl = package("SDL2-[0-9]*")
    ttf = package("ttf-host/SDL2_ttf-*")
    ffmpeg = package("ffmpeg-*-shared")
    jansson = package("jansson-host")
    # SDL's VC zip layout is flat; Switch headers are included as <SDL2/...>.
    sdk = OUT / "sdk" / "SDL2"
    sdk.mkdir(parents=True, exist_ok=True)
    for package_dir in (sdl, ttf):
        for header in (package_dir / "include").glob("*.h"):
            shutil.copyfile(header, sdk / header.name)
    include = [sdk.parent, sdk, jansson / "include", ffmpeg / "include", args.network / "include"]
    libs = [sdl / "lib/x64", ttf / "lib/x64", jansson / "lib/Release",
            ffmpeg / "lib", args.network / "lib"]
    extra = [ffmpeg / "bin", *libs[:2], args.network / "bin"]
    os.environ["PATH"] = os.pathsep.join([*(str(d) for d in extra), os.environ["PATH"]])
    return ([f"/I{x}" for x in include], [f"/LIBPATH:{x}" for x in libs])


def build(name, flags):
    units, libraries = TESTS[name]
    sources = [ROOT / "tests" / (name + ".cpp"),
               *(ROOT / "source" / (x + ".cpp") for x in units.split())]
    output = OUT / (name + (".exe" if WINDOWS else ""))
    defines = ["SDL_MAIN_HANDLED", "NOMINMAX"]
    includes = [ROOT / "include"]
    if name == "player":
        includes.insert(0, ROOT / "tests" / "host")
        defines.append("AV_PIX_FMT_NVTEGRA=AV_PIX_FMT_NONE")
    if WINDOWS:
        filenames = {"sdl2": "SDL2"}
        libs = [filenames.get(x, x[3:] if x.startswith("lib") and x != "libcurl" else x)
                for x in libraries.split()]
        if "jansson" in libs:
            libs.append("advapi32")
        cmd = ["cl.exe", "/nologo", "/std:c++17", "/EHsc", "/utf-8", "/MD",
               "/D_CRT_SECURE_NO_WARNINGS", *(f"/D{x}" for x in defines),
               *(f"/I{x}" for x in includes), *flags[0], f"/Fe:{output}", *sources,
               "/link", *flags[1], *(x + ".lib" for x in libs)]
    else:
        pkgs = [x for x in libraries.split() if x != "mbedcrypto"]
        pkg_flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", *pkgs], text=True)
        cmd = [os.environ.get("CXX", "c++"), "-std=c++17", "-pthread", "-o", output,
               *(f"-D{x}" for x in defines), *(f"-I{x}" for x in includes),
               *sources, *shlex.split(pkg_flags)]
        if "mbedcrypto" in libraries:
            cmd.append("-lmbedcrypto")
    subprocess.run(cmd, cwd=OUT, check=True)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("targets", nargs="*", help=", ".join(TESTS))
    parser.add_argument("--deps", type=Path, default=ROOT / "tmp/verify-optimizations")
    parser.add_argument("--network", type=Path, default=Path(sys.prefix) / "Library",
                        help="Windows prefix containing libcurl and mbedcrypto")
    parser.add_argument("--latin-font", type=Path, help="Optional Latin-only font for fallback test")
    args = parser.parse_args()
    bad = set(args.targets) - TESTS.keys()
    if bad:
        parser.error("Unknown test " + ", ".join(sorted(bad)))
    args.deps, args.network = args.deps.resolve(), args.network.resolve()
    OUT.mkdir(parents=True, exist_ok=True)
    flags = windows_flags(args) if WINDOWS else None
    targets = args.targets or list(TESTS)
    for name in targets:
        print(f"\n=== {name} ===", flush=True)
        binary = build(name, flags)
        cmd = [binary]
        if name == "text" and args.latin_font:
            cmd.append(args.latin_font.resolve())
        if name == "http_sample":
            cmd = [sys.executable, ROOT / "tests/http_sample.py", binary]
        if name in ("media_input", "player"):
            cmd = [sys.executable, ROOT / "tests/media_input.py", binary]
            if name == "player":
                cmd.append("--player")
        subprocess.run(cmd, cwd=ROOT, timeout=130, check=True)
    print(f"\nPASS {len(targets)} host suites")


if __name__ == "__main__":
    main()
