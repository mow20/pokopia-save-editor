#!/usr/bin/env python3
"""Build romfs/items/{es,en}.txt (one name per item id, 6000 ids) from the
game's own language archive.

Pokopia keeps its localized text in two files of its RomFS:

    LI_C0_R.IDX   32 bytes per entry: offset, raw size, packed size, flag
    LD_C0_R.BIN   the packed data (zlib blocks; see decompress())

The archive this was verified against has 12897 entries (3.0.0). Its item
table is one entry with 6000 records of 56 bytes; the name of an item is the
u16 at record+34, an index into the per-language table of 4000 names (the
Spanish table is the one whose second string is "regalo de Bulbasaur", the
English one "Bulbasaur's gift"). 2.0.1 has 4600 items and a smaller archive;
the same text files work for it because the ids it uses were already stable
(PokoHex's 2.0.1 table was compared with this dump: same id -> name).

Rules:
- The archive is read from an nx2-relink `romfs.bin` or from a folder that
  already contains LI_C0_R.IDX and LD_C0_R.BIN.
- A name that is already in romfs/items/<lang>.txt is kept: the ids that
  PokoHex named are trusted (the dump only differs in five plurals) and the
  tool only fills empty slots and the new 4600..5999 ids.
- Any other archive shape is refused; nothing is written half-way.

Usage:
    python tools/build_item_names.py --romfs-bin "D:/.../romfs.bin"
    python tools/build_item_names.py --game-dir "D:/.../romfs"
"""

from __future__ import annotations

import argparse
import mmap
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "romfs" / "items"

ITEM_COUNT = 6000
ITEM_VERSION = 3
ITEM_STRIDE = 56
ITEM_NAME_AT = 34
NAME_COUNT = 4000
NAME_VERSION = 2
NAME_STRIDE = 32
MAX_ENTRY = 64 * 1024 * 1024


class ArchiveError(Exception):
    pass


def u32(data: bytes, at: int) -> int:
    return struct.unpack_from("<I", data, at)[0]


def u64(data: bytes, at: int) -> int:
    return struct.unpack_from("<Q", data, at)[0]


def romfs_entries(image: mmap.mmap):
    """(name, offset, size) of every file in a RomFS image."""
    head = struct.unpack_from("<10Q", image, 0)
    if head[0] != 0x50:
        raise ArchiveError("the RomFS header is not 0x50 bytes")
    dirs, dirs_size, files, files_size, data_at = head[3], head[4], head[7], head[8], head[9]
    out = []
    stack = [(0, "")]
    while stack:
        at, path = stack.pop()
        if at + 24 > dirs_size:
            continue
        _parent, sibling, child, first, _link, name_len = struct.unpack_from("<6I", image, dirs + at)
        name = bytes(image[dirs + at + 24:dirs + at + 24 + name_len]).decode("utf-8", "replace")
        here = f"{path}/{name}" if name else path
        if sibling != 0xFFFFFFFF:
            stack.append((sibling, path))
        if child != 0xFFFFFFFF:
            stack.append((child, here))
        entry = first
        while entry != 0xFFFFFFFF and entry + 32 <= files_size:
            _parent, sibling, offset, size, _link, file_name_len = struct.unpack_from(
                "<IIQQII", image, files + entry)
            file_name = bytes(
                image[files + entry + 32:files + entry + 32 + file_name_len]
            ).decode("utf-8", "replace")
            out.append((f"{here}/{file_name}", data_at + offset, size))
            entry = sibling
    return out


def read_from_romfs(path: Path):
    with path.open("rb") as handle:
        with mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as image:
            wanted = {"LI_C0_R.IDX": None, "LD_C0_R.BIN": None}
            for name, offset, size in romfs_entries(image):
                base = name.rsplit("/", 1)[-1]
                if base in wanted:
                    wanted[base] = bytes(image[offset:offset + size])
            if any(value is None for value in wanted.values()):
                raise ArchiveError(f"{path} does not contain LI_C0_R.IDX and LD_C0_R.BIN")
            return wanted["LI_C0_R.IDX"], wanted["LD_C0_R.BIN"]


def read_from_folder(path: Path):
    index = (path / "LI_C0_R.IDX").read_bytes()
    data = (path / "LD_C0_R.BIN").read_bytes()
    return index, data


class Archive:
    def __init__(self, index: bytes, data: bytes):
        if not index or len(index) % 32:
            raise ArchiveError("the game archive index is invalid")
        self.index = index
        self.data = data
        self.count = len(index) // 32

    def size(self, entry: int):
        offset, raw, packed, flag = struct.unpack_from("<qqqq", self.index, entry * 32)
        if flag not in (0, 1):
            raise ArchiveError(f"entry {entry}: unsupported flag {flag}")
        size = raw if flag == 0 else packed
        if raw < 0 or raw > MAX_ENTRY or packed < 0 or packed > MAX_ENTRY:
            raise ArchiveError(f"entry {entry}: invalid size")
        if flag == 0 and packed != raw:
            raise ArchiveError(f"entry {entry}: raw size mismatch")
        if offset < 0 or offset + size > len(self.data):
            raise ArchiveError(f"entry {entry}: data outside the archive")
        return raw, size, flag, offset

    def read(self, entry: int) -> bytes:
        raw, size, flag, offset = self.size(entry)
        if size == 0:
            return b""
        chunk = self.data[offset:offset + size]
        if flag == 0:
            return chunk
        return self._decompress(chunk, raw)

    @staticmethod
    def _decompress(chunk: bytes, raw: int) -> bytes:
        if len(chunk) < 12:
            raise ArchiveError("a compressed entry is too short")
        block, count, raw_size = struct.unpack_from("<iii", chunk, 0)
        if block not in (0x10000, 0x20000, 0x80000):
            raise ArchiveError(f"unsupported block size {block}")
        if count != (raw + block - 1) // block or raw_size != raw:
            raise ArchiveError("a compressed entry has a bad header")
        header = 12 + count * 4
        at = (header + 127) & ~127
        out = bytearray()
        for i in range(count):
            slot = struct.unpack_from("<i", chunk, 12 + i * 4)[0]
            expected = min(block, raw - len(out))
            if slot <= 0 or slot > len(chunk) - at:
                raise ArchiveError("a compressed block is outside its entry")
            if slot == expected:
                out += chunk[at:at + slot]
            else:
                if slot <= 4:
                    raise ArchiveError("a compressed block is too short")
                length = struct.unpack_from("<i", chunk, at)[0]
                if length != slot - 4:
                    raise ArchiveError("a compressed block length is invalid")
                piece = zlib.decompress(chunk[at + 4:at + slot])
                if len(piece) != expected:
                    raise ArchiveError("a compressed block has the wrong size")
                if zlib.adler32(piece) & 0xFFFFFFFF != struct.unpack_from(">I", chunk, at + slot - 4)[0]:
                    raise ArchiveError("a compressed block checksum is invalid")
                out += piece
            at = (at + slot + 127) & ~127
        if at != len(chunk) or len(out) != raw:
            raise ArchiveError("a compressed entry has a bad length")
        return bytes(out)


def find_tables(archive: Archive):
    items = []
    names = {}
    for entry in range(archive.count):
        raw, _size, _flag, _offset = archive.size(entry)
        if raw < 100_000 or raw > 700_000:
            continue
        data = archive.read(entry)
        if len(data) < 64:
            continue
        count, version = struct.unpack_from("<ii", data, 0)
        if (count, version) == (ITEM_COUNT, ITEM_VERSION) and len(data) == 64 + ITEM_COUNT * ITEM_STRIDE:
            items.append(entry)
        elif count == NAME_COUNT and version == NAME_VERSION and len(data) >= 64 + NAME_COUNT * NAME_STRIDE:
            second = name_at(data, 1)
            if second.startswith("Bulbasaur"):
                names["en"] = entry
            elif second.startswith("regalo de Bulbasaur"):
                names["es"] = entry
    if len(items) != 1:
        raise ArchiveError(f"expected one 6000-item table, found {len(items)}")
    missing = {"en", "es"} - names.keys()
    if missing:
        raise ArchiveError(f"missing name table(s): {', '.join(sorted(missing))}")
    return items[0], names


def name_at(table: bytes, index: int) -> str:
    field = 64 + index * NAME_STRIDE
    offset = field + u32(table, field)
    if offset >= len(table):
        raise ArchiveError(f"name {index} is outside its table")
    end = table.find(b"\0", offset)
    if end < 0:
        raise ArchiveError(f"name {index} is not terminated")
    return table[offset:end].decode("utf-8")


def item_names(item_table: bytes, names: list[str]) -> list[str]:
    out = []
    for item in range(ITEM_COUNT):
        index = struct.unpack_from("<H", item_table, 64 + item * ITEM_STRIDE + ITEM_NAME_AT)[0]
        out.append(names[index] if 0 < index < len(names) else "")
    return out


def existing_names(path: Path) -> list[str]:
    if not path.is_file():
        return []
    return path.read_text(encoding="utf-8").splitlines()


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Build the item name tables from the game archive")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--romfs-bin", type=Path, help="nx2-relink romfs.bin image")
    source.add_argument("--game-dir", type=Path, help="folder with LI_C0_R.IDX and LD_C0_R.BIN")
    args = parser.parse_args(argv)

    try:
        if args.romfs_bin:
            index, data = read_from_romfs(args.romfs_bin)
        else:
            index, data = read_from_folder(args.game_dir)
        archive = Archive(index, data)
        if archive.count != 12897:
            raise ArchiveError(
                f"the game archive has {archive.count} entries, not the 12897 of 3.0.0; "
                "this tool only knows that layout")
        item_entry, name_entries = find_tables(archive)
        item_table = archive.read(item_entry)
        extracted = {}
        for language, entry in name_entries.items():
            table = archive.read(entry)
            extracted[language] = item_names(item_table, [name_at(table, i) for i in range(NAME_COUNT)])
    except (ArchiveError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    OUT.mkdir(parents=True, exist_ok=True)
    for language in ("es", "en"):
        path = OUT / f"{language}.txt"
        old = existing_names(path)
        merged = []
        kept = filled = 0
        for item in range(ITEM_COUNT):
            previous = old[item] if item < len(old) else ""
            fresh = extracted[language][item]
            if previous:
                merged.append(previous)
                kept += 1
            else:
                merged.append(fresh)
                if fresh:
                    filled += 1
        with path.open("w", encoding="utf-8", newline="\n") as handle:
            handle.write("\n".join(merged) + "\n")
        unnamed = sum(1 for name in merged if not name)
        print(f"{path.relative_to(ROOT)}: {ITEM_COUNT} ids, {ITEM_COUNT - unnamed} named "
              f"({kept} kept, {filled} filled from the archive), {unnamed} without a name")
    print(f"item table entry {item_entry}; name tables es {name_entries['es']}, en {name_entries['en']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
