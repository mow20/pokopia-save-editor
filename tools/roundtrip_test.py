#!/usr/bin/env python3
"""Round-trip test for the CMNDAT writer used by the NRO.

Copies the real save to a temporary folder, edits coins and one item, rewrites
the file with the same header/zlib rules as src/save.cpp and re-reads it.
Never touches the original folder.
"""

from __future__ import annotations

import shutil
import struct
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pokopia_save import HEADER_SIZE, LAYOUTS, ITEM_SIZE, read_common  # noqa: E402


def write_common(src: Path, dst: Path, data: bytes, original_size: int) -> None:
    header = src.read_bytes()[:HEADER_SIZE]
    compressed = zlib.compress(data, 9)
    length = HEADER_SIZE + len(compressed)
    out = bytearray(max(length, original_size))
    out[:HEADER_SIZE] = header
    out[HEADER_SIZE:length] = compressed
    struct.pack_into("<i", out, 0x10, length)
    dst.write_bytes(out)


def main() -> int:
    source = Path(sys.argv[1] if len(sys.argv) > 1 else "D:/nx2-relink/pokopia/save")
    cmndat = source / "G00" / "CMNDAT.BIN"
    original_size = cmndat.stat().st_size
    save = read_common(cmndat)
    print(f"original: {original_size} B, coins={save.life_coins}, name={save.player_name!r}")

    data = bytearray(save.data)
    _size, _name, inv_off, coins_off, _obtained, _count = LAYOUTS[save.version]
    struct.pack_into("<i", data, coins_off, 123456)
    # First non-empty slot: set its count to 42.
    slot = next(i for i in range(130) if save.items[i].item_id)
    data[inv_off + slot * ITEM_SIZE + 4] = 42
    # Add a new item (gold, id 113) to the first empty slot and mark it
    # collected, like the picker does.
    empty = next(i for i in range(130) if save.items[i].item_id == 0)
    struct.pack_into("<I", data, inv_off + empty * ITEM_SIZE, 113)
    data[inv_off + empty * ITEM_SIZE + 4] = 7
    obtained = {0x0200017D: 0x402ED9, 0x02000258: 0x40D22B}.get(save.version)
    if obtained:
        data[obtained + 113] = 0x43

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp) / "save"
        shutil.copytree(source, root)
        write_common(cmndat, root / "G00" / "CMNDAT.BIN", data, original_size)
        reopened = read_common(root / "G00" / "CMNDAT.BIN")
        assert reopened.life_coins == 123456, reopened.life_coins
        assert reopened.player_name == save.player_name
        assert reopened.items[slot].count == 42
        assert reopened.items[empty].item_id == 113
        assert reopened.items[empty].count == 7
        assert bytes(reopened.data) == bytes(data)
        print(f"round-trip OK: {root / 'G00' / 'CMNDAT.BIN'} "
              f"({(root / 'G00' / 'CMNDAT.BIN').stat().st_size} B), coins=123456, "
              f"slot {slot} x42, new item 113 x7 in slot {empty}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
