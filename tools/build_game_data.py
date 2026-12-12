#!/usr/bin/env python3
"""Build romfs/data from PokoHex's text and byte resources.

PokoHex is GPLv3; these tables come from its resources. The nine text tables
are written per language, one name per line (index = id):

  romfs/data/es/<table>.txt  Spanish, English line as fallback
  romfs/data/en/<table>.txt  English, Spanish line as fallback

The binary tables are language-neutral and stay in romfs/data. The old
single-language romfs/data/<table>.txt files are removed.
"""

from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]
RES = ROOT / "reference" / "PokoHex" / "PokoHex.Core" / "Resources"
OUT = ROOT / "romfs" / "data"
LANGS = ("es", "en")

TABLES = [
    "villager",
    "skill",
    "reaction",
    "dex",
    "habitat",
    "photoop",
    "photoframe",
    "photofilter",
    "area",
]
BINARIES = [
    "catalogue_dex.bin",
    "catalogue_recipes.bin",
    "catalogue_cooking.bin",
    "catalogue_residents.bin",
    "item_paint.bin",
]

# 3.0.0 adds 14 move emotes (reaction ids 117..130). The names come from the
# game's own text table (LD_C0_R.BIN, block 2539) and match the move names of
# the skill table; PokoHex's 2.0.1 table only reaches id 95. Keep them here so
# `make gamedata` does not drop them when rebuilding from the reference clone.
REACTION_300_COUNT = 255
REACTION_300_FIRST = 117
REACTION_300_NAMES = {
    "en": ["Leafage", "Rototiller", "Water Gun", "Rock Smash", "Cut", "Strength",
           "Surf", "Glide", "Rollout", "Magnet Rise", "Surf 2", "Glide 2",
           "Rollout 2", "Magnet Rise 2"],
    "es": ["Follaje", "Arar", "Pistola Agua", "Golpe Roca", "Corte", "Fuerza",
           "Surf", "Planeo", "Rodar", "Levitón", "Surf 2", "Planeo 2",
           "Rodar 2", "Levitón 2"],
}
# PokoHex's 2.0.1 reaction table stops at 95, but the game already names these
# ten classic emotes (recovered from the 3.0.0 LD_C0_R.BIN text table).
REACTION_EXTRA_FIRST = 97
REACTION_EXTRA_NAMES = {
    "en": ["Hug", "Heart Cheeks", "Clasp Knees", "Show Off", "Good Grief!",
           "Air Guitar", "Serenade ♪", "Breakdance", "Sulk",
           "Downward Peace Signs"],
    "es": ["Abrazo", "Mejillas de corazón", "Rodillas abrazadas", "Presumir",
           "¡Qué desastre!", "Guitarra imaginaria", "Serenata ♪", "Breakdance",
           "Mohín", "Signos de paz invertidos"],
}


def apply_300_reactions(names: list[str], lang: str) -> list[str]:
    if len(names) < REACTION_300_COUNT:
        names = names + [""] * (REACTION_300_COUNT - len(names))
    for index, name in enumerate(REACTION_EXTRA_NAMES[lang]):
        names[REACTION_EXTRA_FIRST + index] = name
    for index, name in enumerate(REACTION_300_NAMES[lang]):
        names[REACTION_300_FIRST + index] = name
    return names


def read_table(lang: str, table: str) -> list[str]:
    """Same parse as ResourceUtil.GetStringList: BOM dropped, split on '\\n',
    one trailing empty line dropped and '\\r' trimmed (the sources are CRLF
    and carry no other trailing whitespace)."""
    path = RES / "text" / lang / f"text_{table}_{lang}.txt"
    if not path.is_file():
        return []
    text = path.read_text(encoding="utf-8-sig", errors="replace")
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]
    return [line.rstrip() for line in lines]


def build_names(primary: str, fallback: str, table: str) -> list[str]:
    """One name per id in `primary`, with `fallback` for the empty slots."""
    first = read_table(primary, table)
    second = read_table(fallback, table)
    count = max(len(first), len(second))
    names = []
    for i in range(count):
        name = first[i] if i < len(first) else ""
        if not name and i < len(second):
            name = second[i]
        names.append(name)
    return names


def write_names(path: Path, names: list[str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        for name in names:
            handle.write(name + "\n")


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    for table in TABLES:
        names = {
            "es": build_names("es", "en", table),
            "en": build_names("en", "es", table),
        }
        for lang in LANGS:
            if table == "reaction":
                names[lang] = apply_300_reactions(names[lang], lang)
            out = OUT / lang / f"{table}.txt"
            write_names(out, names[lang])
            filled = sum(1 for name in names[lang] if name)
            print(f"{out.relative_to(ROOT)}: {len(names[lang])} ids, {filled} con nombre")
        # Drop the pre-1.0.0 single-language table, now replaced by es/ and en/.
        stale = OUT / f"{table}.txt"
        if stale.is_file():
            stale.unlink()

    for name in BINARIES:
        src = RES / "byte" / name
        if not src.is_file():
            raise SystemExit(f"falta {src}")
        shutil.copyfile(src, OUT / name)
        print(f"{(OUT / name).relative_to(ROOT)}: {src.stat().st_size} bytes")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
