#!/usr/bin/env python3
"""Read-only probe for Pokemon Pokopia save folders (G00/B00/S00).

Format reverse-engineered from berichan/PokoHex (GPLv3) and verified against a
real 2.0.1 save copied from the switch2 nx2-relink port. The 3.0.0 layout was
verified against `testsave-v3` (G00) and its 2.0.1 backup (B00).

Layout of a save folder:
    G00/CMNDAT.BIN     common save: zlib, header 0x130, player, inventory, coins
    G00/STGDATnn.BIN   per-area map save (huge, not handled here)
    G00/SCSHDAT.BIN    photo data
    B00/...            rolling backup of the same files
    S00/SYDAT.BIN      system/metadata (opaque)

Usage:
    python tools/pokopia_save.py "D:/nx2-relink/pokopia/save"
    python tools/pokopia_save.py <folder> --items
"""

from __future__ import annotations

import argparse
import struct
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path

MAGIC = 0x31227687
HEADER_SIZE = 0x130
SUPPORTED_VERSIONS = {
    0x02000046: "1.0.4",
    0x0200017D: "2.0.1",
    0x02000258: "3.0.0",
}

# Offsets inside the decompressed CMNDAT payload, per version. The 3.0.0
# layout was derived from a real save (testsave-v3) against the game's own
# update: the obtained table grows from 4.600 to 6.000 ids and the reactions
# from 128 to 255, which moves every structure after the villagers.
LAYOUTS = {
    # version: (data_size, player_name_off, inventory_off, life_coins_off, obtained_off, obtained_count)
    0x02000046: (0x3EF3DC, 0x3ECF92, 0x3ED7C1, 0, 0, 0),
    0x0200017D: (0x470CED, 0x46E0E5, 0x46ECEA, 0x46D080, 0x402ED9, 4600),
    0x02000258: (0x47BAA5, 0x478A9A, 0x479AA2, 0x477A35, 0x40D22B, 6000),
}

INVENTORY_COUNT = 130
ITEM_SIZE = 5
ITEM_ID_MASK = 0x1FFF
PLAYER_NAME_SIZE = 25
PLAYER_NAME_COUNT = 9


class SaveError(Exception):
    pass


def read_names(text_path: Path) -> list[str]:
    """Item names are one per line, indexed by item id 0..5999. The table is
    extracted from the game archive by tools/build_item_names.py; ids that
    the archive leaves without a name stay empty."""
    raw = text_path.read_text(encoding="utf-8-sig", errors="replace")
    return raw.splitlines()


@dataclass
class Item:
    index: int
    raw: bytes

    @property
    def item_id(self) -> int:
        return struct.unpack_from("<I", self.raw)[0] & ITEM_ID_MASK

    @property
    def count(self) -> int:
        return self.raw[4]

    @property
    def paint_bits(self) -> int:
        value = struct.unpack_from("<I", self.raw)[0]
        color1 = (value >> 13) & 0xFF
        color2 = (value >> 21) & 0x1F
        color3 = (value >> 26) & 0x1F
        return color1, color2, color3

    def __bool__(self) -> bool:
        return self.item_id != 0


@dataclass
class CommonSave:
    path: Path
    header: bytes
    version: int
    data: bytearray
    items: list[Item] = field(default_factory=list)

    @property
    def game_version(self) -> str:
        return SUPPORTED_VERSIONS.get(self.version, f"0x{self.version:08X}")

    @property
    def life_coins(self) -> int | None:
        offset = LAYOUTS[self.version][3]
        if not offset:
            return None
        return struct.unpack_from("<i", self.data, offset)[0]

    @property
    def player_name(self) -> str:
        offset = LAYOUTS[self.version][1]
        for i in range(PLAYER_NAME_COUNT):
            base = offset + i * PLAYER_NAME_SIZE
            chunk = bytes(self.data[base:base + PLAYER_NAME_SIZE])
            if chunk[0] == 0:
                continue
            end = chunk.find(b"\x00")
            if end < 0:
                raise SaveError("player name is not NUL-terminated")
            return chunk[:end].decode("utf-8", errors="replace")
        return ""

    def non_empty_items(self) -> list[Item]:
        return [item for item in self.items if item]


def read_common(path: Path) -> CommonSave:
    raw = path.read_bytes()
    if len(raw) < HEADER_SIZE:
        raise SaveError(f"{path}: file too small")
    magic, version, kind, _unk = struct.unpack_from("<IIII", raw, 0)
    if magic != MAGIC:
        raise SaveError(f"{path}: bad magic 0x{magic:08X}")
    if kind != 0x40001:
        raise SaveError(f"{path}: unsupported payload kind 0x{kind:X}")
    if version not in LAYOUTS:
        raise SaveError(f"{path}: unsupported version 0x{version:08X}")

    data_size, _name_off, inv_off, _coins_off, _obtained_off, _obtained_count = LAYOUTS[version]
    length = struct.unpack_from("<i", raw, 0x10)[0]
    if not HEADER_SIZE < length <= len(raw):
        raise SaveError(f"{path}: bad compressed length {length}")

    payload = zlib.decompress(raw[HEADER_SIZE:length])
    if len(payload) != data_size:
        raise SaveError(f"{path}: expected {data_size} bytes, got {len(payload)}")

    data = bytearray(payload)
    save = CommonSave(path=path, header=raw[:HEADER_SIZE], version=version, data=data)
    save.items = [
        Item(i, bytes(data[inv_off + i * ITEM_SIZE: inv_off + (i + 1) * ITEM_SIZE]))
        for i in range(INVENTORY_COUNT)
    ]
    return save


def find_save_root(path: Path) -> Path:
    path = path.resolve()
    if path.is_file():
        path = path.parent
    if path.name.upper() in ("G00", "B00"):
        path = path.parent
    if not (path / "G00" / "CMNDAT.BIN").is_file():
        raise SaveError(f"{path}: no G00/CMNDAT.BIN (select the folder with G00/S00)")
    if not (path / "S00").is_dir():
        raise SaveError(f"{path}: no S00 folder (select the folder with G00/S00)")
    return path


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Inspect a Pokopia save folder")
    parser.add_argument("save", type=Path)
    parser.add_argument("--slot", choices=("G00", "B00"), default="G00")
    parser.add_argument("--items", action="store_true", help="list every non-empty slot")
    parser.add_argument("--names", type=Path,
                        default=Path(__file__).resolve().parents[1] / "romfs" / "items" / "es.txt")
    args = parser.parse_args(argv)

    root = find_save_root(args.save)
    common = read_common(root / args.slot / "CMNDAT.BIN")
    print(f"folder      : {root}")
    print(f"slot        : {args.slot}")
    print(f"game version: {common.game_version}")
    print(f"player      : {common.player_name!r}")
    coins = common.life_coins
    print(f"life coins  : {coins if coins is not None else 'not editable in this version'}")

    names: list[str] = []
    if args.names.is_file():
        names = read_names(args.names)

    items = common.non_empty_items()
    print(f"inventory   : {len(items)} non-empty slots of {INVENTORY_COUNT}")
    limit = len(items) if args.items else min(len(items), 15)
    for item in items[:limit]:
        name = names[item.item_id] if item.item_id < len(names) else ""
        print(f"  slot {item.index:3d}: id {item.item_id:4d}  x{item.count:3d}  {name}")
    if not args.items and len(items) > limit:
        print(f"  ... {len(items) - limit} more (use --items)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv[1:]))
    except SaveError as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
