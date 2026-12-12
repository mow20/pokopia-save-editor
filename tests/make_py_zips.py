#!/usr/bin/env python3
"""Writes reference ZIPs with Python's zipfile for the host tests.

Usage: python3 tests/make_py_zips.py <out-dir>

  py-deflate.zip     deflate entries of 65.537 and 131.073 bytes (zeros and
                     pseudo-random), the sizes that broke the 0.2.0 reader.
  py-descriptor.zip  same data written to a non-seekable stream, so every
                     entry uses a data descriptor (flag bit 3): must be
                     rejected with a specific error.
"""

from __future__ import annotations

import io
import random
import sys
import zipfile
from pathlib import Path


class NoSeek(io.RawIOBase):
    def __init__(self, target):
        self.target = target

    def writable(self):
        return True

    def seekable(self):
        return False

    def write(self, data):
        return self.target.write(data)


def entries() -> list[tuple[str, bytes]]:
    rng = random.Random(1234)
    return [
        ("zeros-65537.bin", bytes(65537)),
        ("zeros-131073.bin", bytes(131073)),
        ("random-65537.bin", bytes(rng.getrandbits(8) for _ in range(65537))),
        ("text-131073.bin", (b"PokoEdit " * 20000)[:131073]),
    ]


def main(argv: list[str]) -> int:
    out = Path(argv[1])
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out / "py-deflate.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in entries():
            archive.writestr(name, data)
    with zipfile.ZipFile(out / "py-deflate.zip") as archive:
        assert archive.testzip() is None
    with open(out / "py-descriptor.zip", "wb") as raw:
        with zipfile.ZipFile(NoSeek(raw), "w", zipfile.ZIP_DEFLATED) as archive:
            for name, data in entries():
                archive.writestr(name, data)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
