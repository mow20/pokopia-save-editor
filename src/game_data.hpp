#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Read-only game tables from romfs/data, ported from PokoHex's resources.
// Pure data: no SDL or libnx dependency, so it also builds on the host.

enum class GdTable {
    Villager,
    Skill,
    Reaction,
    Dex,
    Habitat,
    PhotoOp,
    PhotoFrame,
    PhotoFilter,
    Area,
};

// Loads every table from dir ("romfs:/data" on the console, "romfs/data" in
// tests). The nine text tables come from <dir>/<language>/ (the language of
// i18n_lang(), "es" or "en"); the binary tables stay in dir itself. A failed
// load leaves nothing loaded and sets error.
bool game_data_load(const std::string& dir, std::string& error);

// Re-reads only the text tables for the current language (the binary tables
// and the dir of the last successful game_data_load are kept). On failure the
// previously loaded names stay in place and error is set.
bool game_data_reload(std::string& error);

// "" / 0 when out of range or when nothing is loaded.
const std::string& gd_name(GdTable table, int index);
int gd_table_size(GdTable table);

// Little-endian ushort tables, indexed like PokoHex; 0 when out of range.
uint16_t dex_row(int index);
uint16_t recipe_item(int index);
const std::vector<uint16_t>& cooking_table();
uint16_t resident_of_dex(int index);
// item_paint.bin flags: low two bits are the color count, bit 2 = patterns.
uint8_t item_paint_flags(uint16_t item);

// Catalogue visibility and names (PokoHex CatalogueInfo). item_names is the
// item table of the current language (romfs/items/<code>.txt, one name per
// item id), loaded by the caller.
enum class CatType { Pokedex, Habitats, Crafting, Cooking };
bool catalogue_is_public(CatType type, int index,
                         const std::vector<std::string>& item_names);
std::vector<int> catalogue_entries(CatType type,
                                   const std::vector<std::string>& item_names);
std::string catalogue_name(CatType type, int index,
                           const std::vector<std::string>& item_names);
uint16_t catalogue_item(CatType type, int index);
std::vector<int> cooking_variants(int item);
std::string catalogue_title(CatType type);
// state: 2 = complete, 1 = seen/discovered, anything else = unknown.
std::string catalogue_status(CatType type, int state);
std::string catalogue_action(CatType type, bool all = false);

// Reaction / skill / photo visibility and names (PokoHex IsPublic/GetName).
bool reaction_is_public(int index);
bool skill_is_public(int index);
bool skill_can_use_wheel(int index);
bool photo_op_is_public(int index);
std::string photo_op_name(int index);
bool photo_style_is_public(int index, bool filter = false);
std::string photo_style_name(int index, bool filter = false);

// Function flags (250 bits in the save) with Spanish labels.
constexpr int kFunctionFlagCount = 250;
bool function_flag_is_known(int index);
std::string function_flag_name(int index);

// Item paint: 18 colors plus "default", 100 patterns, Spanish color names.
constexpr int kPaintColorCount = 18;
constexpr int kPaintPatternCount = 100;
int paint_color_count(uint16_t item);
bool paint_allows_pattern(uint16_t item);
std::string paint_color_name(int color);

// Display names with PokoHex's fallbacks ("Habitante 0032", "Zona 6").
std::string villager_name(int index);
std::string area_name(int index);
