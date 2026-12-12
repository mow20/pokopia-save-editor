// Host tests for the pure game data module (src/game_data.cpp).
// Built and run by tests/run-game-data-tests.sh.

#include "game_data.hpp"

#include "i18n.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(condition, message)                                           \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                   \
        }                                                                   \
    } while (0)

const char* const kDataDir = "romfs/data";
const char* const kSourceDir = "reference/PokoHex/PokoHex.Core/Resources/text";

std::vector<uint8_t> read_bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                std::istreambuf_iterator<char>());
}

void write_bytes(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::string> read_lines(const fs::path& path) {
    std::vector<uint8_t> bytes = read_bytes(path);
    std::vector<std::string> lines;
    size_t start = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        start = 3;
    while (true) {
        size_t end = start;
        while (end < bytes.size() && bytes[end] != '\n') ++end;
        std::string line;
        if (end > start)
            line.assign(reinterpret_cast<const char*>(bytes.data()) + start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        if (end == bytes.size()) break;
        start = end + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

// Line count of a PokoHex source table (es, or en when it is longer).
int source_size(const std::string& table) {
    int best = 0;
    for (const char* lang : {"es", "en"}) {
        const fs::path path =
            fs::path(kSourceDir) / lang / ("text_" + table + "_" + lang + ".txt");
        if (!fs::is_regular_file(path)) continue;
        const int lines = static_cast<int>(read_lines(path).size());
        if (lines > best) best = lines;
    }
    return best;
}

bool load_data() {
    std::string error;
    const bool ok = game_data_load(kDataDir, error);
    if (!ok) std::fprintf(stderr, "FAIL load: %s\n", error.c_str());
    CHECK(ok, "romfs/data loads");
    CHECK(error.empty(), "a good load leaves no error");
    return ok;
}

struct TableSource {
    GdTable table;
    const char* name;
};

const TableSource kTables[] = {
    {GdTable::Villager, "villager"}, {GdTable::Skill, "skill"},
    {GdTable::Reaction, "reaction"}, {GdTable::Dex, "dex"},
    {GdTable::Habitat, "habitat"},   {GdTable::PhotoOp, "photoop"},
    {GdTable::PhotoFrame, "photoframe"}, {GdTable::PhotoFilter, "photofilter"},
    {GdTable::Area, "area"},
};

void test_load_and_sizes() {
    if (!load_data()) return;
    for (const TableSource& entry : kTables) {
        const int size = gd_table_size(entry.table);
        // 3.0.0 has 255 reaction slots; build_game_data.py pads the 2.0.1 source
        // table with the 14 move emotes (ids 117-130), so reaction is the only
        // generated table that is longer than the reference clone.
        const int expected = entry.table == GdTable::Reaction ? 255 : source_size(entry.name);
        CHECK(size == expected, "table size matches the source file");
    }
    CHECK(gd_table_size(GdTable::Dex) == 1024, "dex table has 1024 ids");
    CHECK(gd_table_size(GdTable::Habitat) == 501, "habitat table has 501 ids");
    CHECK(gd_table_size(GdTable::Villager) == 1050, "villager table has 1050 ids");
    CHECK(gd_table_size(GdTable::Area) == 32, "area table has 32 ids");
}

void test_names() {
    if (!load_data()) return;
    CHECK(gd_name(GdTable::Villager, 32) == "Bulbasaur", "villager 32");
    CHECK(gd_name(GdTable::Skill, 1) == "Follaje", "skill 1");
    CHECK(gd_name(GdTable::Habitat, 1) == "árbol con herbazal verde", "habitat 1");
    CHECK(gd_name(GdTable::Area, 1) == "Estepa Estéril", "area 1");
    CHECK(gd_name(GdTable::PhotoOp, 1) == "Una voz que invita al sueño", "photo op 1");
    CHECK(gd_name(GdTable::PhotoFrame, 1) == "Notas musicales", "photo frame 1");
    CHECK(gd_name(GdTable::PhotoFilter, 1) == "Saturación alta", "photo filter 1");
    CHECK(gd_name(GdTable::Reaction, 6) == "¡Yujuuu!", "reaction 6");
    CHECK(gd_name(GdTable::Dex, 1) == "Bulbasaur", "dex 1");

    CHECK(gd_name(GdTable::Villager, -1).empty(), "negative index has no name");
    CHECK(gd_name(GdTable::Villager, 5000).empty(), "index past the table has no name");

    CHECK(villager_name(32) == "Bulbasaur", "villager name from the table");
    CHECK(villager_name(1) == "Habitante 0001", "villager fallback");
    CHECK(area_name(0) == "Sin casa", "area 0 is no house");
    CHECK(area_name(6) == "Zona 6", "area fallback");
    CHECK(photo_op_name(4) == "Foto 4", "photo op fallback");
    CHECK(photo_style_name(0) == "Ninguno", "photo style 0");
    CHECK(photo_style_name(63) == "Marco 63", "photo frame fallback");
    CHECK(photo_style_name(9, true) == "Filtro 9", "photo filter fallback");

    CHECK(reaction_is_public(6), "reaction 6 is public");
    CHECK(!reaction_is_public(1), "empty reaction 1 is not public");
    CHECK(!reaction_is_public(0), "reaction 0 is not public");
    CHECK(!reaction_is_public(110), "reaction 110 is not public");
    CHECK(skill_is_public(1) && skill_is_public(10) && skill_is_public(13), "public skills");
    CHECK(!skill_is_public(0) && !skill_is_public(7) && !skill_is_public(14), "private skills");
    CHECK(skill_can_use_wheel(6) && skill_can_use_wheel(12) && skill_can_use_wheel(13),
          "wheel skills");
    CHECK(!skill_can_use_wheel(10), "skill 10 is not on the wheel");
    CHECK(photo_style_is_public(0), "photo style 0 is always public");
    CHECK(photo_style_is_public(1), "photo frame 1 is public");
    CHECK(!photo_style_is_public(63), "empty photo frame is not public");
    CHECK(photo_style_is_public(0, true), "filters keep index 0 public");

    CHECK(paint_color_count(42) == 1, "item 42 has one color");
    CHECK(paint_color_count(291) == 3, "item 291 has three colors");
    CHECK(!paint_allows_pattern(42), "item 42 has no patterns");
    CHECK(paint_color_count(300) == 2 && paint_allows_pattern(300), "item 300 has patterns");
    CHECK(item_paint_flags(4600) == 0, "item past the paint table has no flags");
    CHECK(paint_color_count(4599) == 0, "unpainted item");
    CHECK(paint_color_name(0) == "Por defecto", "color 0");
    CHECK(paint_color_name(1) == "Blanco", "color 1");
    CHECK(paint_color_name(16) == "Negro", "color 16");
    CHECK(paint_color_name(18) == "Rosa", "color 18");
    CHECK(paint_color_name(19) == "Desconocido (19)", "color 19 is unknown");

    CHECK(function_flag_is_known(3) && function_flag_is_known(54) &&
              function_flag_is_known(135),
          "known function flags");
    CHECK(!function_flag_is_known(1) && !function_flag_is_known(249), "unknown function flags");
    CHECK(function_flag_name(3) == "Mesa de trabajo desbloqueada", "flag 3 label");
    CHECK(function_flag_name(56) == "Surf desbloqueada", "flag 56 uses the skill name");
    CHECK(function_flag_name(71) == "Follaje: mejora de comida", "flag 71 uses skill 1");
    CHECK(function_flag_name(1) == "función 1", "unknown flag label");
}

std::vector<std::string> read_items() {
    return read_lines("romfs/items/es.txt");
}

std::vector<std::string> read_items_en() {
    return read_lines("romfs/items/en.txt");
}

void test_catalogue() {
    if (!load_data()) return;
    const std::vector<std::string> items = read_items();
    CHECK(items.size() == 6000, "items es has 6000 ids");
    // Filled from the game's 3.0.0 archive: these were unnamed with PokoHex.
    CHECK(items[58] == "lazo", "item 58 is named");
    CHECK(items[2656] == "televisión retro", "item 2656 is named");
    // The names PokoHex already had are kept, even the older plural.
    CHECK(items[481] == "semillas de flores marinas", "old plural name kept");

    const CatType types[] = {CatType::Pokedex, CatType::Habitats, CatType::Crafting,
                             CatType::Cooking};
    const int expected[] = {374, 257, 921, 34};
    for (int t = 0; t < 4; ++t) {
        const std::vector<int> ids = catalogue_entries(types[t], items);
        CHECK(static_cast<int>(ids.size()) == expected[t], "catalogue entry count");
        int previous = 0;
        for (int id : ids) {
            CHECK(id > previous, "catalogue ids are ascending");
            CHECK(catalogue_is_public(types[t], id, items), "listed id is public");
            CHECK(!catalogue_name(types[t], id, items).empty(), "listed id has a name");
            previous = id;
        }
    }
    CHECK(catalogue_is_public(CatType::Pokedex, 1, items), "pokedex 1 is public");
    CHECK(!catalogue_is_public(CatType::Pokedex, 10, items), "pokedex 10 is unused");
    CHECK(!catalogue_is_public(CatType::Pokedex, 0, items), "catalogue id 0 is not public");
    CHECK(!catalogue_is_public(CatType::Habitats, 0, items), "habitat 0 is not public");

    CHECK(resident_of_dex(1) == 32, "dex 1 resident");
    CHECK(catalogue_name(CatType::Pokedex, 1, items) == "Bulbasaur", "pokedex name");
    CHECK(dex_row(1) == 19, "dex row 1");
    CHECK(recipe_item(1) == 1052, "recipe 1 item");
    CHECK(catalogue_item(CatType::Crafting, 1) == 1052, "crafting item id");
    CHECK(catalogue_item(CatType::Cooking, 22) == 22, "cooking item id is the index");
    CHECK(catalogue_item(CatType::Pokedex, 1) == 0, "pokedex has no item id");
    CHECK(catalogue_name(CatType::Crafting, 1, items) == "suelo de ladrillo en arco",
          "crafting name");
    CHECK(catalogue_name(CatType::Cooking, 22, items) == "ensalada básica", "cooking name");
    CHECK(catalogue_name(CatType::Habitats, 1, items) == "árbol con herbazal verde",
          "habitat name");
    CHECK(catalogue_name(CatType::Pokedex, 5000, items).empty(),
          "out of range catalogue name");

    CHECK(catalogue_title(CatType::Pokedex) == "Pokédex", "pokedex title");
    CHECK(catalogue_title(CatType::Habitats) == "Hábitats", "habitats title");
    CHECK(catalogue_title(CatType::Crafting) == "Fabricación", "crafting title");
    CHECK(catalogue_title(CatType::Cooking) == "Cocina", "cooking title");
    CHECK(catalogue_status(CatType::Pokedex, 2) == "Registrado", "pokedex registered");
    CHECK(catalogue_status(CatType::Pokedex, 1) == "Visto", "pokedex seen");
    CHECK(catalogue_status(CatType::Pokedex, 0) == "No visto", "pokedex unseen");
    CHECK(catalogue_status(CatType::Habitats, 2) == "Construido", "habitat built");
    CHECK(catalogue_status(CatType::Habitats, 1) == "Descubierto", "habitat discovered");
    CHECK(catalogue_status(CatType::Habitats, 0) == "No descubierto", "habitat unknown");
    CHECK(catalogue_status(CatType::Crafting, 2) == "Aprendida", "recipe learned");
    CHECK(catalogue_status(CatType::Crafting, 0) == "No aprendida", "recipe unknown");
    CHECK(catalogue_status(CatType::Cooking, 2) == "Conocida", "dish known");
    CHECK(catalogue_status(CatType::Cooking, 0) == "Desconocida", "dish unknown");
    CHECK(catalogue_action(CatType::Pokedex) == "Registrar", "pokedex action");
    CHECK(catalogue_action(CatType::Pokedex, true) == "Registrar todo", "pokedex all");
    CHECK(catalogue_action(CatType::Habitats) == "Marcar construido", "habitat action");
    CHECK(catalogue_action(CatType::Habitats, true) == "Marcar todo construido",
          "habitat all");
    CHECK(catalogue_action(CatType::Crafting) == "Aprender", "crafting action");
    CHECK(catalogue_action(CatType::Crafting, true) == "Aprender todo", "crafting all");
    CHECK(catalogue_action(CatType::Cooking) == "Marcar conocida", "cooking action");
    CHECK(catalogue_action(CatType::Cooking, true) == "Marcar todo conocido", "cooking all");
}

void test_cooking() {
    if (!load_data()) return;
    const std::vector<uint16_t>& table = cooking_table();
    CHECK(table.size() == 101, "cooking table has 101 ids");
    CHECK(table[1] == 22, "cooking 1 is item 22");
    const std::vector<int> variants = cooking_variants(22);
    CHECK(variants.size() == 1 && variants[0] == 1, "item 22 has one variant");
    const std::vector<int> late = cooking_variants(829);
    CHECK(late.size() == 1 && late[0] == 59, "item 829 has one variant");
    CHECK(cooking_variants(-1).empty(), "negative item has no variants");
    CHECK(cooking_variants(70000).empty(), "item past a ushort has no variants");

    bool consistent = true;
    for (size_t i = 1; i < table.size(); ++i) {
        const std::vector<int> ids = cooking_variants(table[i]);
        bool found = false;
        for (int id : ids) {
            if (id < 1 || static_cast<size_t>(id) >= table.size() ||
                table[static_cast<size_t>(id)] != table[i])
                consistent = false;
            if (static_cast<size_t>(id) == i) found = true;
        }
        if (!found) consistent = false;
    }
    CHECK(consistent, "every cooking row is its own variant");

    // Every public cooking entry is in the table and has a name.
    const std::vector<std::string> items = read_items();
    bool public_ok = true;
    for (int id : catalogue_entries(CatType::Cooking, items)) {
        bool in_table = false;
        for (uint16_t value : table)
            if (value == static_cast<uint16_t>(id)) in_table = true;
        if (!in_table || id <= 0 || static_cast<size_t>(id) >= items.size() ||
            items[id].empty())
            public_ok = false;
    }
    CHECK(public_ok, "public cooking entries come from the table");
}

void test_paint_validation() {
    const fs::path temp = fs::temp_directory_path() / "pokeedit-game-data-test";
    std::error_code ec;
    fs::remove_all(temp, ec);
    ec.clear();
    fs::copy(kDataDir, temp, fs::copy_options::recursive, ec);
    CHECK(!ec, "copy of romfs/data into a temp dir");

    const std::vector<uint8_t> good = read_bytes("romfs/data/item_paint.bin");
    CHECK(good.size() == 4600, "item_paint.bin has 4600 bytes");

    std::string error;
    CHECK(game_data_load(temp.string(), error), "plain copy loads");
    CHECK(error.empty(), "plain copy has no error");

    std::vector<uint8_t> paint(4599, 0);
    write_bytes(temp / "item_paint.bin", paint);
    error.clear();
    CHECK(!game_data_load(temp.string(), error), "short paint table is rejected");
    CHECK(!error.empty(), "short paint table reports an error");
    CHECK(gd_table_size(GdTable::Villager) == 0, "a failed load leaves no tables");

    paint.assign(4600, 0);
    paint[5] = 4;
    write_bytes(temp / "item_paint.bin", paint);
    error.clear();
    CHECK(!game_data_load(temp.string(), error), "paint flag 0x04 is rejected");
    CHECK(error.find("pintura") != std::string::npos, "paint error names the table");

    paint[5] = 0xF8;
    write_bytes(temp / "item_paint.bin", paint);
    CHECK(!game_data_load(temp.string(), error), "paint bits above 2 are rejected");

    write_bytes(temp / "item_paint.bin", good);
    CHECK(game_data_load(temp.string(), error), "the repaired copy loads again");
    CHECK(gd_table_size(GdTable::Villager) == 1050, "tables are back after a good load");

    fs::remove_all(temp, ec);
}

void test_missing_dir() {
    std::string error;
    CHECK(!game_data_load("no-such-pokopia-data", error), "missing dir fails");
    CHECK(!error.empty(), "missing dir reports an error");
    CHECK(gd_table_size(GdTable::Villager) == 0, "no tables after a missing dir");
    CHECK(gd_name(GdTable::Dex, 1).empty(), "no names after a missing dir");
    CHECK(dex_row(1) == 0, "no dex rows after a missing dir");
    CHECK(item_paint_flags(1) == 0, "no paint flags after a missing dir");
}

// The text tables follow i18n_lang(): <dir>/es or <dir>/en. The binary tables
// stay in dir and survive a language reload.
void test_language() {
    std::string error;
    i18n_set_lang(Lang::En);
    const bool en_ok = game_data_load(kDataDir, error);
    CHECK(en_ok, "the English text tables load");
    if (en_ok) {
        CHECK(gd_name(GdTable::Skill, 1) == "Leafage", "English skill 1");
        CHECK(gd_name(GdTable::Habitat, 1) == "tree-shaded tall grass", "English habitat 1");
        CHECK(gd_name(GdTable::Area, 1) == "Withered Wasteland", "English area 1");
        CHECK(gd_name(GdTable::Villager, 32) == "Bulbasaur",
              "villager 32 is written the same in both languages");
        CHECK(villager_name(1) == "Habitante 0001",
              "the generated fallbacks are not translated yet");
        const std::vector<std::string> items = read_items_en();
        CHECK(items.size() == 6000, "items en has 6000 ids");
        CHECK(items[58] == "ribbon", "English item 58 is named");
        CHECK(items[2656] == "retro television", "English item 2656 is named");
        CHECK(catalogue_name(CatType::Crafting, 1, items) == "arched tiling",
              "English crafting name");
        CHECK(catalogue_name(CatType::Cooking, 22, items) == "simple salad",
              "English cooking name");
        CHECK(paint_color_count(42) == 1, "the binary tables load in English too");
    }

    i18n_set_lang(Lang::Es);
    error.clear();
    CHECK(game_data_reload(error), "reload back to Spanish");
    CHECK(error.empty(), "a good reload leaves no error");
    CHECK(gd_name(GdTable::Skill, 1) == "Follaje", "Spanish skill 1 after the reload");
    CHECK(gd_name(GdTable::Area, 1) == "Estepa Estéril", "Spanish area 1 after the reload");
    CHECK(paint_color_count(42) == 1, "the binary tables survive a reload");

    i18n_set_lang(Lang::En);
    error.clear();
    CHECK(game_data_reload(error), "reload to English");
    CHECK(gd_name(GdTable::Skill, 1) == "Leafage", "English skill 1 after the reload");
    CHECK(gd_name(GdTable::Area, 1) == "Withered Wasteland",
          "English area 1 after the reload");

    i18n_set_lang(Lang::Es);
    error.clear();
    CHECK(game_data_reload(error), "back to Spanish");
    CHECK(gd_name(GdTable::Skill, 1) == "Follaje", "the suite ends in Spanish");
}

}  // namespace

int main() {
    // The app defaults to English; these cases cover the Spanish tables.
    i18n_set_lang(Lang::Es);
    test_load_and_sizes();
    test_names();
    test_catalogue();
    test_cooking();
    test_paint_validation();
    test_missing_dir();
    test_language();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d game_data test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all game_data tests passed\n");
    return 0;
}
