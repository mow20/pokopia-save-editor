# PokoEdit — Pokémon Pokopia save editor for Switch 2

**English | [Español](README.es.md)**

PokoEdit is a native save editor for **Pokémon Pokopia** on Nintendo Switch 2.
It runs as an NRO from hbmenu (libnx/libounce + SDL2) and edits the save
directly on the microSD card. It is inspired by
[PokoHex](https://github.com/berichan/PokoHex) and PKForge.

> **Public repository: source only.** The game-derived tables
> (`romfs/data/`, `romfs/items/`) and the PokoHex reference checkout are not
> included. The project builds and runs without them, but the inventory shows
> `#ID` and the tabs that need the tables are disabled. See
> [Game data](#game-data-not-included) to generate them from your own dump.
> The original UI translations (`romfs/lang/en/`) are included, and zlib is
> vendored in `tests/third_party/zlib` for the tests.

## Features

- **Life Coins, inventory and player name** from `G00/CMNDAT.BIN`.
- **130-slot inventory**: 120 main slots + 10 secondary slots (`B1`–`B10`),
  quantities **1..99**, item picker with search, and **item paint** (colors
  and patterns) from the slot menu.
- **Villagers**: friendship, thank points, gift level and home (read-only),
  with search and area filter.
- **Abilities**: moves, reactions, the 8 + 24-slot wheel, Dive, liquid
  absorption and food upgrades.
- **Catalogue**: Pokédex, habitats, crafting and cooking; complete one entry
  or a whole section.
- **Flags**: 249 function flags.
- **Photo Ops**: reset a challenge, with the 3.0.0 `SCSHDAT.BIN` format
  (two banks of 187 + 135 records of 234 bytes).
- **Backups and restore**: verified `CMNDAT` copies and full save ZIPs.
- **Save versions 2.0.1 and 3.0.0** for the full feature set. 1.0.4 loads
  with the basic fields only.
- **3.0.0 specifics**: 6,000 item ids, 255 reactions and the new offsets.
- **Item names** from the game's own 3.0.0 language archive: 3,920 named ids;
  the remaining ids are unused or DLC entries absent from the dump and show
  as `#ID`.
- **English by default**; Spanish is available in Settings.
- No map editor: that PokoHex feature was intentionally not ported.

## Requirements

- Nintendo Switch 2 with **kaiHEN 20261128.1** (v5 chain) and hbmenu.
- A microSD card with the game's save.
- The game must be **closed** while editing.

The NRO does not link `libkaihen`: it uses libnx/libounce, SDL2 and file
services, so it runs like KaiDump or Checkpoint on the v5 chain.

## Install and run

1. Copy `PokoEdit.nro` to `sdmc:/switch/PokoEdit/PokoEdit.nro` (USB Tool, FTP
   or MTP).
2. Open hbmenu on the console. In the v5 chain this is usually
   Zelda → hold **R** + **A** twice, but use whatever entrypoint your setup
   uses.
3. In PokoEdit, navigate to the save folder (the one containing `G00` and
   `S00`) and press **A**.
4. Edit and press **+** to save. The app writes a verified backup to
   `sdmc:/switch/PokoEdit/backups/` before replacing anything.

Always test on a **disposable copy** of the save first. Basic editing has
been tested on hardware with a disposable copy; keep a backup of the real
save on the PC as well.

## Controls

All screens have a hint bar at the bottom (each hint is also a touch button)
and a status line at the top (green = done, amber = warning, red = error).
The left stick works like the D-pad.

| Screen | Controls |
|---|---|
| Browser | `↑↓` move, `L/R` page, `A` open / enter a save folder, `X` open the current folder, `B` up, `Y` shortcuts, `−` Settings, `+` exit |
| Coins | `←→` ±100, `↑↓` ±1,000, `L/R` ±10,000, `X/Y` ±1,000, `A` exact value |
| Inventory | `↑↓` move, `L/R` page, `←→` quantity ±1 in 1..99 (hold for ±10; a stored value above 99 is kept and can be lowered), `R3` = 99, `A` opens the item picker on an empty slot or the slot menu (change item, exact quantity, 99, **Paint…**, clear, **undo slot changes**), `Y` clear, `X` search/filter, `B` clear filter / back. Changed slots show an amber dot |
| Item picker | `↑↓` move, `L/R` page, `ZL/ZR` first/last, `X` search (accent-insensitive; multiple words must all match; a number matches IDs and names; `#123` is an exact ID), `Y` named/unnamed, `B` clear search / cancel. Unnamed IDs ask for a second `A` |
| Villagers | `↑↓` move, `L/R` page, `←→` friendship ±1 (hold to accelerate), `A` options (exact value, max 170, name conversation, undo villager changes), `X` search, `Y` area, `B` clear filter |
| Abilities | `←→` / `Y` switch view (Moves, Reactions, Wheels), `↑↓` move, `L/R` page, `A` learn a move, unlock a food upgrade, Dive or liquid absorption, learn a reaction or change a wheel slot, `X` learn every reaction, `B` back to Moves |
| Catalogue | `←→` / `Y` switch section (Pokédex, Habitats, Crafting, Cooking), `↑↓` move, `L/R` page, `A` complete the entry (Pokédex/Habitats can also be marked seen/discovered), `X` complete the whole section or search, `B` clear search |
| Photo Ops | `A` load `SCSHDAT.BIN` or open the challenge options (reset, undo all resets), `←→` / `Y` switch between challenges and frames/filters, `↑↓` move, `L/R` page. Reset asks for confirmation and writes `SCSHDAT.BIN` and/or `CMNDAT.BIN` as needed |
| Flags | `↑↓` move, `L/R` page, `A` toggle (the first time only warns), `X` search, `Y` known/all, `B` clear search |
| Backups | `↑↓` move, `L/R` page, `A` inspect and restore (CMNDAT in place; ZIP by folder rename), `X` full backup, `Y` refresh |
| Global editor | `ZL/ZR` tab, `+` save, `−` ZIP backup, `B` back |

- **Unsaved changes**: the header shows `• N unsaved change(s)` and changed
  tabs show `•`. `B` with changes asks: `A` keep editing, `+` save, `B` exit
  without saving.
- **Save confirmation**: `+` shows the list of changes before writing (and can
  be disabled in Settings). The change indicator, `B`, the confirmation and
  the save all use the same byte comparison; if the edited data is back to the
  original, `+` writes nothing.
- **Progress**: save, backup, inspect and restore show the current step and
  return to the result screen when done.
- **Touch**: tap a row to select it; tap again or double-tap to act as `A`
  (Backups only on double-tap). Swipe scrolls lists and text.

## Backups and restore

- Backups are written to `sdmc:/switch/PokoEdit/backups/`:
  - `CMNDAT-YYYYMMDD-HHMMSS.BIN` for a single save file.
  - `save-YYYYMMDD-HHMMSS.zip` for the full save (`G00`, `B00` and `S00`),
    verified before replacing anything.
- Restore a `CMNDAT` in place from **Backups**, or restore a ZIP by renaming
  folders: the old save is kept as `<save>-old-<date>`.
- To restore manually, unzip into a **new folder** and point the game/launcher
  at it. Never unzip over the existing save folder.
- If a save folder has a photo transaction journal
  (`backups/photo-pair-journal-<hash>.txt`, or the legacy global
  `photo-pair-journal.txt`), PokoEdit blocks editing and restoring that folder
  until the `CMNDAT`/`SCSHDAT` pair is restored from a complete ZIP and the
  journal is removed from the PC. This prevents writing a mixed pair.

## Build from source

You need devkitPro with libnx/libounce, SDL2 and the Switch 2 portlibs. The
workspace used for development sets `DEVKITPRO` to `toolchain/devkitPro`.

```powershell
. .\env-nx2.ps1          # sets DEVKITPRO and checks the SDK versions
cd pokopia-save-editor-public
make -j8                 # produces PokoEdit.nro
```

The NRO does not use `libkaihen`; it only links SDL2, file services and libnx.
The build works without `romfs/data` and `romfs/items`: the app starts, but
the inventory shows `#ID` and the catalogue/villager/ability tabs are
disabled. Tests that need the game tables skip themselves.

## Game data (not included)

`romfs/data/` (catalogue, paint and the villager/habitat/ability names) and
`romfs/items/` (item names) are derived from Pokémon Pokopia and are not
published here. To generate them from your own dump:

- **Item names:** `python tools/build_item_names.py --romfs-bin <path>/romfs.bin`
  (needs `LI_C0_R.IDX` and `LD_C0_R.BIN` from the 3.0.0 dump; `--game-dir
  <folder>` is also accepted). It writes `romfs/items/{es,en}.txt` with 6,000
  ids.
- **Game tables:** clone PokoHex (GPLv3) into `reference/PokoHex` and run
  `make gamedata`. It writes `romfs/data/{es,en}` and the catalogue/paint
  binaries.

`reference/` and the test saves (`test-save/`, `testsave-v3/`) are not
published; tests that depend on them skip if they are missing.

## Tests

```bash
bash tests/run-all-tests.sh
```

On Windows without a native `g++`, run the suite in Docker `gcc:13`:

```powershell
docker run --rm -v "C:\Users\Ander\Documents\Swich\pokopia-save-editor-public:/work" -w /work gcc:13 bash -lc "bash tests/run-all-tests.sh"
```

The suite covers:

- **Host**: save read/write, ZIP backup/restore, manifests, `fsync` errors,
  recovery, journals and malicious ZIP paths.
- **UI**: navigation, search, diff, dialogs, touch, `settings.ini`.
- **i18n**: translations, placeholders and number formatting.
- **Features**: villagers, abilities, flags, catalogue, paint and photos on
  2.0.1/3.0.0 synthetic payloads.
- **Photo Ops**: 2.0.1 and 3.0.0 `SCSHDAT.BIN`, two banks and the journal.
- **Game data / feature diff**: only when `romfs/data`, `romfs/items` and the
  test saves are present; skipped otherwise.

There is also a Python reference parser:

```bash
python tools/pokopia_save.py "D:/nx2-relink/pokopia/save" --items
```

## Status

PokoEdit 0.9.0. The editor supports save versions **2.0.1** (payload
`0x0200017D`) and **3.0.0** (payload `0x02000258`). 1.0.4 loads with the
basic fields only. The map editor is not included.

This is a fan tool. Pokémon and Pokopia are trademarks of Nintendo,
Creatures, GAME FREAK and The Pokémon Company. Not affiliated.

## License

PokoEdit is distributed under the **GNU General Public License v3.0**; see
[LICENSE](LICENSE). The save format and name tables are based on PokoHex
(GPLv3) by berichan, and the UI is inspired by PKForge (GPLv3).
