"""Maintainer tool. Regenerate the four bundled OTFs with fonttools 4.69.1.
Usage: python tools/subset_cjk.py NotoSansCJK-Regular.ttc trimmed-resources.bin
Only unordered character sets are used. No text files are exported.
"""
import argparse
import struct
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from pack_steam_langs import ARC_MAGIC, is_localize_msg, unpack_block, xor_mask

REGIONS = {"ja": "JP", "ko": "KR", "zh-Hans": "SC", "zh-Hant": "TC"}


def repertoires(path):
    chars = {lang: set() for lang in REGIONS}
    with path.open("rb") as stream:
        magic, _, offset, size = struct.unpack("<4sIII", xor_mask(stream.read(16), 0))
        if magic != ARC_MAGIC:
            raise ValueError("Expected Steam ARC1")
        _, index = unpack_block(stream, offset, size)
        for i in range(struct.unpack_from("<I", index)[0]):
            name, pos, length = struct.unpack_from("<III", index, 4 + 12 * i)
            key = index[name:index.index(0, name)].decode()
            if is_localize_msg(key):
                lang = key.split("/")[1]
                if lang in chars:
                    _, data = unpack_block(stream, pos, length)
                    chars[lang].update(ord(c) for c in data.decode("utf-8-sig") if c.isprintable())
    return chars


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("collection", type=Path)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    out = Path(__file__).resolve().parents[1] / "res/vita/fonts"
    out.mkdir(exist_ok=True)
    for lang, chars in repertoires(args.archive).items():
        region = REGIONS[lang]
        font = TTFont(args.collection, fontNumber=["JP", "KR", "SC", "TC"].index(region),
                      recalcTimestamp=False)
        if font["name"].getDebugName(6) != f"NotoSansCJK{region.lower()}-Regular" or len(chars) < 500:
            raise ValueError(f"Check collection and Steam language data for {lang}")
        available = set(font.getBestCmap())
        if chars - available:
            print(lang, "absent from source:", sorted(hex(c) for c in chars - available))
        chars.update(range(32, 256))
        chars.update(range(0x3000, 0x3100))
        chars.update(range(0xff01, 0xfff0))
        options = subset.Options()
        options.layout_features = []
        options.hinting = False
        options.drop_tables += ["GSUB", "GPOS", "GDEF", "vhea", "vmtx", "VORG", "BASE"]
        sub = subset.Subsetter(options=options)
        sub.populate(unicodes=chars)
        sub.subset(font)
        family = f"Egg UI {region}"
        ps = f"EggUI{region}-Regular"
        for record in font["name"].names:
            value = {1: family, 2: "Regular", 3: ps, 4: family + " Regular", 6: ps}.get(record.nameID)
            if value:
                record.string = value.encode(record.getEncoding())
        cff = font["CFF "].cff
        cff.fontNames[0] = ps
        cff.topDictIndex[0].FamilyName = family
        cff.topDictIndex[0].FullName = family + " Regular"
        path = out / f"{lang}.otf"
        font.save(path)
        with TTFont(path) as check:
            if chars & available != set(check.getBestCmap()):
                raise ValueError(f"Subset cmap mismatch for {lang}")
        print(lang, len(chars & available), path.stat().st_size)


if __name__ == "__main__":
    main()
