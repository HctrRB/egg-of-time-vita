"""Build regional 1-bit Fusion Pixel tables from the official proportional TTF ZIPs.
Requires Pillow and fontTools. Run after subset_cjk.py to match the bundled repertoire.
"""
from io import BytesIO
from pathlib import Path
import struct
import sys
import zipfile

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

VERSION = "2026.11.10"
OUT = Path(__file__).resolve().parents[2] / "res/vita/fonts"


def bitmap(font, cp, size):
    # The native baseline leaves one row for descenders and one for the shadow.
    image = Image.new("L", (size + 8, size + 8))
    ImageDraw.Draw(image).text((4, size + 2), chr(cp), font=font, anchor="ls", fill=255)
    bounds = image.getbbox()
    if not bounds or bounds[0] < 4 or bounds[1] < 4 or max(bounds[2:]) > size + 3:
        return 0
    return sum((image.getpixel((x + 4, y + 4)) >= 128) << (y * (size - 1) + x)
               for y in range(size - 1) for x in range(size - 1))


def main(folder):
    licenses = {}
    regions = {"ja": "ja", "ko": "ko", "zh-Hans": "zh_hans", "zh-Hant": "zh_hant"}
    for lang, suffix in regions.items():
        with TTFont(OUT / f"{lang}.otf") as fallback:
            codes = sorted(cp for cp in fallback.getBestCmap() if 0x3001 <= cp <= 0xD7AF)
        masks = {}
        for size in (10, 8):
            with zipfile.ZipFile(folder / f"fusion-pixel-font-{size}px-proportional-ttf-v{VERSION}.zip") as z:
                for name in z.namelist():
                    if name.endswith(".txt"):
                        licenses[name] = z.read(name).decode("utf-8-sig")
                data = z.read(f"fusion-pixel-{size}px-proportional-{suffix}.ttf")
            with TTFont(BytesIO(data)) as face:
                available = face.getBestCmap()
            font = ImageFont.truetype(BytesIO(data), size)
            # Keep one representative for identical masks. Use the outline
            # fallback for its lookalikes (e.g. the two forms of 撃 and 擊).
            seen = set()
            masks[size] = {}
            # Prefer katakana at 10px as the fallback merges be and pe.
            for cp in sorted(codes, key=lambda c: size == 10 and 0x3040 <= c < 0x30A0):
                if cp not in available:
                    continue
                bits = bitmap(font, cp, size)
                if bits and bits not in seen:
                    masks[size][cp] = bits
                    seen.add(bits)
        # Fixed records: BMP key, 9x9 ink, 7x7 ink. Zero masks select Noto.
        with (OUT / f"{lang}.bin").open("wb") as out:
            out.write(b"FP01")
            for cp in codes:
                out.write(struct.pack("<H", cp))
                for size, length in ((10, 11), (8, 7)):
                    out.write(masks[size].get(cp, 0).to_bytes(length, "little"))
        print(lang, len(codes), [sum(bool(v) for v in m.values()) for m in masks.values()])
    with (OUT / "Pixel-Licenses.txt").open("w", encoding="utf-8", newline="\n") as out:
        print(f"Egg UI bitmap subsets derived from Fusion Pixel {VERSION} (8px and 10px).", file=out)
        print("https://github.com/TakWolf/fusion-pixel-font/releases/tag/" + VERSION, file=out)
        for name, text in sorted(licenses.items()):
            print("\n" + name + "\n" + "\n".join(line.rstrip() for line in text.splitlines()), file=out)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
