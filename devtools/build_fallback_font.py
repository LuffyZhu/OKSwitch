"""Build the bundled font using fonttools 4.60.1 and the upstream OFL files.

Usage: python devtools/build_fallback_font.py NotoSansSC[wght].ttf OFL.txt
The two inputs are from google/fonts, ofl/notosanssc. No network access.
"""
from hashlib import sha256
from pathlib import Path
import sys

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont


ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "romfs" / "fonts"
FONT_HASH = "a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da"
LICENSE_HASH = "1c05c68c34f9708415aada51f17e1b0092d2cea709bf4a94cd38114f9e73d7d9"


def checked(path, expected):
    data = path.read_bytes()
    if sha256(data).hexdigest() != expected:
        raise SystemExit(f"Unexpected upstream file: {path}")
    return data


def interface():
    chars = set()
    for tree, ext in (("source", "*.cpp"), ("include/okswitch", "*.hpp")):
        for source in (ROOT / tree).rglob(ext):
            chars.update(map(ord, source.read_text(encoding="utf-8-sig")))
    # Image-backed source markers have their own RomFS PNGs.
    return {c for c in chars if c >= 32} - set(map(ord, "🍉🎇💓💥"))


def selected_codepoints():
    chars = interface() | {0xFFFD}
    for start, last in [(32, 0x17F), (0x370, 0x4FF), (0x2000, 0x206F),
                        (0x2190, 0x21FF), (0x3000, 0x30FF), (0xFF01, 0xFFEE)]:
        chars.update(range(start, last + 1))
    # GB2312 plus common Traditional Chinese and Japanese characters.
    for codec, first, last in [("gb2312", 0xA1, 0xF7), ("big5", 0xA4, 0xC6), ("euc_jp", 0xB0, 0xCF)]:
        for hi in range(first, last + 1):
            for lo in range(0x40, 0xFF):
                value = bytes([hi, lo]).decode(codec, errors="ignore")
                if len(value) == 1 and ord(value) >= 0x80:
                    chars.add(ord(value))
    return chars


def verify(path):
    font = TTFont(path)
    cmap = font.getBestCmap()
    missing = interface().difference(cmap)
    if missing:
        raise SystemExit("Missing UI glyphs: " + "".join(map(chr, sorted(missing))))
    print(f"{path.name}: {len(cmap)} codepoints, {path.stat().st_size} bytes, UI coverage OK")
    font.close()


def build(upstream, license_path):
    checked(upstream, FONT_HASH)
    license_text = checked(license_path, LICENSE_HASH)
    font = TTFont(upstream, recalcTimestamp=False)
    options = subset.Options()
    options.hinting = False
    options.layout_features = []
    options.name_IDs = [0, 1, 2, 3, 4, 5, 6, 13, 14]
    sub = subset.Subsetter(options=options)
    sub.populate(unicodes=selected_codepoints())
    sub.subset(font)
    instantiateVariableFont(font, {"wght": 400}, inplace=True)
    # Rename the modified subset. Preserve upstream copyright and OFL metadata.
    names = font["name"]
    for name_id, value in {1: "OKSwitch CJK", 2: "Regular", 3: "OKSwitch CJK Regular 1.0",
                           4: "OKSwitch CJK Regular", 6: "OKSwitchCJK-Regular"}.items():
        names.removeNames(nameID=name_id)
        names.setName(value, name_id, 3, 1, 0x409)
    font.recalcTimestamp = False
    OUT.mkdir(exist_ok=True, parents=True)
    (OUT / "OFL.txt").write_bytes(license_text)
    path = OUT / "OKSwitchCJK.ttf"
    font.save(path)
    verify(path)


if __name__ == "__main__":
    if sys.argv[1:] == ["--verify"]:
        checked(OUT / "OFL.txt", LICENSE_HASH)
        verify(OUT / "OKSwitchCJK.ttf")
    elif len(sys.argv) == 3:
        build(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        raise SystemExit(__doc__)
