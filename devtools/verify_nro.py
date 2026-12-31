"""Verify the NRO metadata and every bundled file before packaging an offline build."""
import argparse
import hashlib
from pathlib import Path
import re
import struct
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
FILES = {
    "cacert.pem", "fonts/OKSwitchCJK.ttf", "fonts/OFL.txt",
    "images/youtube-logo.png", "images/emoji-1f349.png", "images/emoji-1f387.png",
    "images/emoji-1f493.png", "images/emoji-1f4a5.png",
}
NONE = 0xFFFFFFFF


def require(condition, message):
    if not condition:
        raise ValueError(message)


def region(data, offset, size):
    require(offset >= 0 and size >= 0 and offset + size <= len(data), "truncated NRO section")
    return data[offset:offset + size]


def verify_romfs(data):
    header = struct.unpack_from("<10Q", data)
    require(header[0] == 0x50, "invalid RomFS header")
    dirs = region(data, header[3], header[4])
    files = region(data, header[7], header[8])
    visited_dirs, visited_files, names = set(), set(), set()
    todo = [(0, 0, "")]
    while todo:
        parent, index, prefix = todo.pop()
        require(index not in visited_dirs, "repeated RomFS directory")
        visited_dirs.add(index)
        owner, sibling, child, file, _, length = struct.unpack_from("<6I", dirs, index)
        require(owner == parent, "invalid directory parent")
        name = region(dirs, index + 24, length).decode()
        if sibling != NONE:
            todo.append((parent, sibling, prefix))
        if index:
            require(prefix + name in ("fonts", "images"), "unexpected RomFS directory")
            prefix += name + "/"
        else:
            require(name == "", "invalid root directory")
        if child != NONE:
            todo.append((index, child, prefix))
        while file != NONE:
            require(file not in visited_files, "repeated RomFS file")
            visited_files.add(file)
            owner, nxt, offset, size, _, length = struct.unpack_from("<IIQQII", files, file)
            require(owner == index, "invalid file parent")
            path = prefix + region(files, file + 32, length).decode()
            require(path in FILES and path not in names, "unexpected or duplicate RomFS file")
            names.add(path)
            payload = region(data, header[9] + offset, size)
            require(payload == (ROOT / "romfs" / path).read_bytes(), f"stale asset {path}")
            file = nxt
    require(names == FILES, f"missing assets {sorted(FILES - names)}")
    require(len(visited_dirs) == 3, "unexpected number of RomFS directories")


def verify(data):
    require(data[16:20] == b"NRO0", "no NRO header")
    end = struct.unpack_from("<I", data, 24)[0]
    marker, rev, *offsets = struct.unpack_from("<4sI6Q", data, end)
    require(marker == b"ASET" and rev == 0, "no supported asset section")
    assets = data[end:]
    require(offsets[-2] + offsets[-1] == len(assets), "unexpected trailing data")
    icon, nacp, romfs = (region(assets, *offsets[i:i+2]) for i in range(0, 6, 2))
    require(icon == (ROOT / "icon.jpg").read_bytes(), "stale application icon")
    require(len(nacp) == 0x4000 and nacp.startswith(b"OKSwitch\0"), "wrong NACP")
    version = nacp[0x3060:0x3070].split(b"\0", 1)[0].decode("ascii")
    makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
    expected = re.search(r"^APP_VERSION\s*:=\s*(\d+\.\d+\.\d+)\s*$", makefile, re.M)
    require(expected and expected[1] == version, "version does not match Makefile")
    require(data.find(version.encode() + b"\0", 0, end) >= 0, "missing updater version")
    verify_romfs(romfs)
    return version


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nro", type=Path, nargs="?", default=ROOT / "OKSwitch.nro")
    parser.add_argument("--package", action="store_true", help="write a local SD-card zip under output/")
    args = parser.parse_args()
    data = args.nro.read_bytes()
    version = verify(data)
    digest = hashlib.sha256(data).hexdigest()
    print(f"OKSwitch {version}, {len(data)} bytes, {len(FILES)} RomFS assets verified")
    print(f"SHA-256 {digest}")
    if args.package:
        base = ROOT / "output" / ("OKSwitch-" + version)
        name = "switch/OKSwitch.nro"
        (base / "switch").mkdir(parents=True, exist_ok=True)
        (base / name).write_bytes(data)
        archive = base.parent / (base.name + ".zip")
        with ZipFile(archive, "w", compression=ZIP_DEFLATED, compresslevel=6) as package:
            package.write(base / name, name)
        with ZipFile(archive) as package:
            require(package.namelist() == [name] and package.read(name) == data, "archive mismatch")
        (base / "SHA256SUMS.txt").write_text(f"{digest}  {name}\n", encoding="ascii")
        print(archive)


if __name__ == "__main__":
    main()
