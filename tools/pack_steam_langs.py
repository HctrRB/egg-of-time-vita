#!/usr/bin/env python3
"""Extracts Localize/*/msg/ text files from Chrono Trigger (Steam) resources.bin
into a compact ARC1 resources.bin containing all 9 Steam languages (~2.7 MiB).

No game assets are stored in this repository; this tool operates solely on the
user's own Steam installation.
"""
from __future__ import annotations

import gzip
import pathlib
import struct
import sys
import zlib
from typing import BinaryIO, Sequence

ARC_MAGIC: bytes = b"ARC1"
LCG_SEED_BASE: int = 0x19000000
LCG_MULT: int = 0x41C64E6D
LCG_INC: int = 12345


def xor_mask(data: bytes, seed: int) -> bytes:
    """Applies/reverses the ARC1 LCG XOR keystream for a block at offset `seed`."""
    out = bytearray(data)
    state = (LCG_SEED_BASE + seed) & 0xFFFFFFFF
    for idx in range(len(out)):
        state = (state * LCG_MULT + LCG_INC) & 0xFFFFFFFF
        out[idx] ^= (state >> 24) & 0xFF
    return bytes(out)


def unpack_block(stream: BinaryIO, offset: int, size: int) -> tuple[bytes, bytes]:
    """Reads an ARC1 block and returns (unmasked_block_bytes, decompressed_payload)."""
    stream.seek(offset)
    masked = stream.read(size)
    if len(masked) != size or size < 4:
        raise ValueError(f"Short read at offset 0x{offset:x} (wanted {size}, got {len(masked)})")
    unmasked = xor_mask(masked, offset)
    expected_len = struct.unpack_from(">I", unmasked, 0)[0]
    payload = zlib.decompress(unmasked[4:], 16 + zlib.MAX_WBITS)
    if len(payload) != expected_len:
        raise ValueError(f"Length mismatch at 0x{offset:x}: header={expected_len}, actual={len(payload)}")
    return unmasked, payload


def pack_block(payload: bytes, offset: int) -> bytes:
    """Packs a payload into a masked ARC1 block positioned at `offset`."""
    gz = gzip.compress(payload, compresslevel=9, mtime=0)
    unmasked = struct.pack(">I", len(payload)) + gz
    return xor_mask(unmasked, offset)


def is_localize_msg(name: str) -> bool:
    """Returns True for Localize/<lang>/msg/... entries used by steam_text.c."""
    if not name.startswith("Localize/"):
        return False
    slash = name.find("/", 9)
    return slash > 9 and name[slash : slash + 5] == "/msg/"


def trim_resources(src_path: pathlib.Path, dst_path: pathlib.Path) -> tuple[int, list[str], int]:
    """Copies all Localize/*/msg/ entries from `src_path` into a compact ARC1 at `dst_path`."""
    if not src_path.is_file():
        raise FileNotFoundError(f"Source resources.bin not found: {src_path}")

    selected: list[tuple[str, bytes]] = []
    langs_seen: set[str] = set()

    with src_path.open("rb") as src:
        raw_hdr = src.read(16)
        if len(raw_hdr) != 16:
            raise ValueError("Source resources.bin is truncated (< 16 bytes)")
        hdr = xor_mask(raw_hdr, 0)
        magic, header_unk, list_off, list_size = struct.unpack("<4sIII", hdr)
        if magic != ARC_MAGIC:
            raise ValueError(f"Invalid ARC1 magic: {magic!r}")

        _, flist = unpack_block(src, list_off, list_size)
        count = struct.unpack_from("<I", flist, 0)[0]
        if count > (len(flist) - 4) // 12:
            raise ValueError("Corrupt ARC1 file list count")

        for i in range(count):
            name_off, off, sz = struct.unpack_from("<III", flist, 4 + 12 * i)
            end = flist.index(0, name_off)
            name = flist[name_off:end].decode("utf-8")
            if not is_localize_msg(name):
                continue
            unmasked_block, _ = unpack_block(src, off, sz)
            selected.append((name, unmasked_block))
            langs_seen.add(name.split("/")[1])

    if not selected:
        raise ValueError("No Localize/*/msg/ entries found in source resources.bin")

    selected.sort(key=lambda item: item[0])

    # Build output: 16-byte header + masked blocks + masked file list at end.
    body = bytearray(16)
    records: list[tuple[int, int, int]] = []
    names_blob = bytearray()
    names_base = 4 + 12 * len(selected)

    for name, unmasked_block in selected:
        block_off = len(body)
        body.extend(xor_mask(unmasked_block, block_off))
        name_off = names_base + len(names_blob)
        names_blob.extend(name.encode("utf-8") + b"\x00")
        records.append((name_off, block_off, len(unmasked_block)))

    list_payload = bytearray(struct.pack("<I", len(records)))
    for name_off, block_off, block_size in records:
        list_payload.extend(struct.pack("<III", name_off, block_off, block_size))
    list_payload.extend(names_blob)

    new_list_off = len(body)
    packed_list = pack_block(bytes(list_payload), new_list_off)
    body.extend(packed_list)

    new_hdr = struct.pack("<4sIII", ARC_MAGIC, header_unk, new_list_off, len(packed_list))
    body[0:16] = xor_mask(new_hdr, 0)

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    dst_path.write_bytes(body)

    # Round-trip verification of every packed entry.
    with dst_path.open("rb") as verify:
        vhdr = xor_mask(verify.read(16), 0)
        vmagic, _, vlist_off, vlist_size = struct.unpack("<4sIII", vhdr)
        if vmagic != ARC_MAGIC:
            raise ValueError("Verification failed: bad output magic")
        _, vflist = unpack_block(verify, vlist_off, vlist_size)
        vcount = struct.unpack_from("<I", vflist, 0)[0]
        if vcount != len(selected):
            raise ValueError(f"Verification failed: count {vcount} != {len(selected)}")
        for i in range(vcount):
            _, voff, vsz = struct.unpack_from("<III", vflist, 4 + 12 * i)
            unpack_block(verify, voff, vsz)

    return len(selected), sorted(langs_seen), len(body)


def main(argv: Sequence[str]) -> int:
    if len(argv) != 3:
        print(f"Usage: {argv[0]} <steam-resources.bin> <output-trimmed-resources.bin>", file=sys.stderr)
        return 2
    src = pathlib.Path(argv[1])
    dst = pathlib.Path(argv[2])
    count, langs, total_bytes = trim_resources(src, dst)
    print(f"Packed {count} files ({len(langs)} languages: {', '.join(langs)}) -> {dst} ({total_bytes:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
