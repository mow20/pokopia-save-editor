#!/usr/bin/env python3
"""Validate a PokoEdit full-save ZIP against the original save folder.

Usage: python tools/verify_zip.py <backup.zip> <save-dir>

Checks with Python's zipfile (independent of the C++ reader): CRC of every
entry, content identical to the save, no .tmp/.old entries, folder entries
present in the save, every G00/B00/S00 file archived and, for manifests of
format 2 (PokoEdit >= 0.2.1), that the inventory (path, size, CRC-32)
matches the ZIP exactly.
"""

from __future__ import annotations

import sys
import zipfile
from pathlib import Path

MANIFEST = "PokoEdit-backup.txt"  # never restored
PARTS = ("G00", "B00", "S00")


def parse_inventory(text: str) -> tuple[int, str, dict[str, tuple[int, int]]]:
    fmt, complete, files = 0, "", {}
    for line in text.splitlines():
        if line.startswith("format: "):
            fmt = int(line[8:])
        elif line.startswith("complete: "):
            complete = line[10:]
        elif line.startswith("file: "):
            size, crc, name = line[6:].split(" ", 2)
            files[name] = (int(size), int(crc, 16))
    return fmt, complete, files


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(__doc__.strip())
        return 2
    zip_path = Path(argv[1])
    save_dir = Path(argv[2])
    failures = 0
    with zipfile.ZipFile(zip_path) as archive:
        bad = archive.testzip()
        infos = archive.infolist()
        print(f"zip: {zip_path.name} ({zip_path.stat().st_size} B), {len(infos)} entradas")
        if bad:
            print(f"FAIL: CRC incorrecto en {bad}")
            failures += 1
        for info in infos:
            if info.flag_bits & 0x08:
                print(f"FAIL: descriptor de datos en {info.filename} (PokoEdit no lo admite)")
                failures += 1
        files = {i.filename: i for i in infos if not i.is_dir() and i.filename != MANIFEST}
        dirs = [i.filename for i in infos if i.is_dir()]
        if MANIFEST in archive.namelist():
            text = archive.read(MANIFEST).decode("utf-8")
            print("manifiesto:")
            for line in text.splitlines():
                if not line.startswith(("file: ", "dir: ")):
                    print(f"  {line}")
            fmt, complete, inventory = parse_inventory(text)
            if fmt >= 2:
                listed = {name: (i.file_size, i.CRC) for name, i in files.items()}
                if listed != inventory:
                    diff = sorted(set(listed.items()) ^ set(inventory.items()))[:3]
                    print(f"FAIL: el inventario no coincide con el ZIP, por ejemplo {diff}")
                    failures += 1
                else:
                    print(f"inventario: {len(inventory)} ficheros coinciden (complete: {complete})")
            else:
                print("(manifiesto sin inventario: backup de PokoEdit 0.2.0)")
        else:
            print("(sin manifiesto: backup anterior a PokoEdit 0.2.0 o externo)")
        for name in dirs:
            if not (save_dir / name).is_dir():
                print(f"FAIL: carpeta del ZIP que no está en el save: {name}")
                failures += 1
        for name in files:
            if name.endswith((".tmp", ".old")):
                print(f"FAIL: entrada temporal incluida: {name}")
                failures += 1
            source = save_dir / name
            if not source.is_file():
                print(f"FAIL: falta en el save: {name}")
                failures += 1
                continue
            if archive.read(name) != source.read_bytes():
                print(f"FAIL: contenido distinto: {name}")
                failures += 1
        expected = {
            str(path.relative_to(save_dir)).replace("\\", "/")
            for part in PARTS
            if (save_dir / part).is_dir()
            for path in (save_dir / part).rglob("*")
            if path.is_file() and path.suffix not in (".tmp", ".old")
        }
        missing = expected - set(files)
        if missing:
            print(f"FAIL: faltan {len(missing)} ficheros, por ejemplo {sorted(missing)[:3]}")
            failures += 1
        print("OK" if failures == 0 else f"{failures} fallo(s)")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
