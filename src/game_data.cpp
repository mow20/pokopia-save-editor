#include "game_data.hpp"

#include "i18n.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

namespace {
constexpr size_t kPaintItemCount = 4600;

struct GameData {
    std::vector<std::string> villager;
    std::vector<std::string> skill;
    std::vector<std::string> reaction;
    std::vector<std::string> dex;
    std::vector<std::string> habitat;
    std::vector<std::string> photoop;
    std::vector<std::string> photoframe;
    std::vector<std::string> photofilter;
    std::vector<std::string> area;
    std::vector<uint16_t> dex_rows;
    std::vector<uint16_t> recipes;
    std::vector<uint16_t> cooking;
    std::vector<uint16_t> residents;
    std::vector<uint8_t> paint;
};

GameData g_data;
// Directory of the last successful game_data_load (game_data_reload).
std::string g_dir;

const std::string& no_name() {
    static const std::string empty;
    return empty;
}

std::string join(const std::string& dir, const std::string& name) {
    if (name.empty()) return dir;
    if (dir.empty()) return name;
    return dir.back() == '/' ? dir + name : dir + "/" + name;
}

bool read_bytes(const std::string& path, std::vector<uint8_t>& out, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = trf("no se puede abrir {0}", {path});
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (file.bad()) {
        error = trf("lectura incompleta de {0}", {path});
        return false;
    }
    return true;
}

// ResourceUtil.GetStringList: BOM dropped, split on '\n', a single trailing
// empty line dropped and '\r' trimmed.
bool read_text(const std::string& path, std::vector<std::string>& out, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!read_bytes(path, bytes, error)) return false;
    size_t start = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        start = 3;
    out.clear();
    while (true) {
        size_t end = start;
        while (end < bytes.size() && bytes[end] != '\n') ++end;
        std::string line;
        if (end > start)
            line.assign(reinterpret_cast<const char*>(bytes.data()) + start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
        if (end == bytes.size()) break;
        start = end + 1;
    }
    if (!out.empty() && out.back().empty()) out.pop_back();
    if (out.empty()) {
        error = trf("tabla vacía: {0}", {path});
        return false;
    }
    return true;
}

// ResourceUtil.GetBinaryResourceAsUshort: little-endian pairs.
bool read_ushorts(const std::string& path, std::vector<uint16_t>& out, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!read_bytes(path, bytes, error)) return false;
    if (bytes.empty() || bytes.size() % 2 != 0) {
        error = trf("tabla binaria inválida: {0}", {path});
        return false;
    }
    out.resize(bytes.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<uint16_t>(bytes[2 * i] |
                                       (static_cast<uint16_t>(bytes[2 * i + 1]) << 8));
    }
    return true;
}

// ItemPaintInfo.ReadItems: 4600 bytes, only bits 0..2 and never 0x04.
bool check_paint(const std::vector<uint8_t>& paint, const std::string& path,
                 std::string& error) {
    if (paint.size() != kPaintItemCount) {
        error = trf("catálogo de pintura inválido ({0}): {1} bytes, se esperaban {2}",
                    {path, std::to_string(paint.size()), std::to_string(kPaintItemCount)});
        return false;
    }
    for (size_t i = 0; i < paint.size(); ++i) {
        const int value = paint[i];
        if ((value & ~7) != 0 || value == 4) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "0x%02X", value);
            error = trf("catálogo de pintura inválido ({0}): byte {1} = {2}",
                        {path, std::to_string(i), hex});
            return false;
        }
    }
    return true;
}

const std::vector<std::string>* string_table(GdTable table) {
    switch (table) {
        case GdTable::Villager: return &g_data.villager;
        case GdTable::Skill: return &g_data.skill;
        case GdTable::Reaction: return &g_data.reaction;
        case GdTable::Dex: return &g_data.dex;
        case GdTable::Habitat: return &g_data.habitat;
        case GdTable::PhotoOp: return &g_data.photoop;
        case GdTable::PhotoFrame: return &g_data.photoframe;
        case GdTable::PhotoFilter: return &g_data.photofilter;
        case GdTable::Area: return &g_data.area;
    }
    return nullptr;
}

std::string skill_label(int index) {
    const std::string& name = gd_name(GdTable::Skill, index);
    if (!name.empty()) return name;
    return trf("habilidad {0}", {std::to_string(index)});
}

struct FlagLabel {
    int id;
    const char* text;
};

// FunctionFlagInfo labels, translated; the numeric ids are the game's.
const FlagLabel kFlagLabels[] = {
    {3, TR_NOOP("Mesa de trabajo desbloqueada")},
    {7, TR_NOOP("PC del Centro Pokémon desbloqueado")},
    {18, TR_NOOP("Despertar en casa al cargar")},
    {27, TR_NOOP("Desafíos del PC desbloqueados")},
    {28, TR_NOOP("Link Play del PC desbloqueado")},
    {30, TR_NOOP("Tienda del PC desbloqueada")},
    {63, TR_NOOP("Mejora de inventario 1")},
    {64, TR_NOOP("Mejora de inventario 2")},
    {65, TR_NOOP("Mejora de inventario 3")},
    {66, TR_NOOP("Mejora de inventario 4")},
    {76, TR_NOOP("Menú de pausa desbloqueado")},
    {77, TR_NOOP("Patrones desbloqueados (requiere 79)")},
    {78, TR_NOOP("Varias zonas de pintura desbloqueadas (requiere 79)")},
    {79, TR_NOOP("Pintura desbloqueada")},
    {82, TR_NOOP("Salto desbloqueado")},
    {102, TR_NOOP("Mejora de PP 1")},
    {103, TR_NOOP("Mejora de PP 2")},
    {104, TR_NOOP("Mejora de PP 3")},
    {105, TR_NOOP("Mejora de PP 4")},
    {107, TR_NOOP("Barra secundaria desbloqueada")},
    {108, TR_NOOP("Sellos del PC desbloqueados")},
    {114, TR_NOOP("Tasación del PC desbloqueada")},
    {133, TR_NOOP("Nivel de entorno del PC desbloqueado")},
    {135, TR_NOOP("Opción Fabricar de la mesa de trabajo")},
};

const char* const kPaintColorNames[] = {
    TR_NOOP("Por defecto"), TR_NOOP("Blanco"), TR_NOOP("Rojo"), TR_NOOP("Azul"),
    TR_NOOP("Amarillo"), TR_NOOP("Verde"), TR_NOOP("Aguamarina"), TR_NOOP("Naranja"),
    TR_NOOP("Morado"), TR_NOOP("Marrón"), TR_NOOP("Cian"), TR_NOOP("Rosa palo"),
    TR_NOOP("Lima"), TR_NOOP("Beis"), TR_NOOP("Ciruela"), TR_NOOP("Azul marino"),
    TR_NOOP("Negro"), TR_NOOP("Gris"), TR_NOOP("Rosa"),
};

// The nine text tables of one language: <dir>/<code>/{villager,skill,...}.txt.
bool read_text_tables(const std::string& dir, const std::string& lang, GameData& data,
                      std::string& error) {
    const std::string text_dir = join(dir, lang);
    return read_text(join(text_dir, "villager.txt"), data.villager, error) &&
           read_text(join(text_dir, "skill.txt"), data.skill, error) &&
           read_text(join(text_dir, "reaction.txt"), data.reaction, error) &&
           read_text(join(text_dir, "dex.txt"), data.dex, error) &&
           read_text(join(text_dir, "habitat.txt"), data.habitat, error) &&
           read_text(join(text_dir, "photoop.txt"), data.photoop, error) &&
           read_text(join(text_dir, "photoframe.txt"), data.photoframe, error) &&
           read_text(join(text_dir, "photofilter.txt"), data.photofilter, error) &&
           read_text(join(text_dir, "area.txt"), data.area, error);
}
}  // namespace

bool game_data_load(const std::string& dir, std::string& error) {
    error.clear();
    g_data = GameData{};
    GameData data;
    const bool ok =
        read_text_tables(dir, i18n_code(i18n_lang()), data, error) &&
        read_ushorts(join(dir, "catalogue_dex.bin"), data.dex_rows, error) &&
        read_ushorts(join(dir, "catalogue_recipes.bin"), data.recipes, error) &&
        read_ushorts(join(dir, "catalogue_cooking.bin"), data.cooking, error) &&
        read_ushorts(join(dir, "catalogue_residents.bin"), data.residents, error) &&
        read_bytes(join(dir, "item_paint.bin"), data.paint, error) &&
        check_paint(data.paint, join(dir, "item_paint.bin"), error);
    if (!ok) return false;
    g_data = std::move(data);
    g_dir = dir;
    return true;
}

bool game_data_reload(std::string& error) {
    error.clear();
    if (g_dir.empty()) {
        error = tr("no hay datos del juego cargados");
        return false;
    }
    // Only the text tables change with the language: read them aside and swap
    // on success, so a partial reload never leaves half a language loaded.
    GameData text;
    if (!read_text_tables(g_dir, i18n_code(i18n_lang()), text, error)) return false;
    g_data.villager = std::move(text.villager);
    g_data.skill = std::move(text.skill);
    g_data.reaction = std::move(text.reaction);
    g_data.dex = std::move(text.dex);
    g_data.habitat = std::move(text.habitat);
    g_data.photoop = std::move(text.photoop);
    g_data.photoframe = std::move(text.photoframe);
    g_data.photofilter = std::move(text.photofilter);
    g_data.area = std::move(text.area);
    return true;
}

const std::string& gd_name(GdTable table, int index) {
    const std::vector<std::string>* names = string_table(table);
    if (!names || index < 0 || static_cast<size_t>(index) >= names->size()) return no_name();
    return (*names)[index];
}

int gd_table_size(GdTable table) {
    const std::vector<std::string>* names = string_table(table);
    return names ? static_cast<int>(names->size()) : 0;
}

uint16_t dex_row(int index) {
    if (index < 0 || static_cast<size_t>(index) >= g_data.dex_rows.size()) return 0;
    return g_data.dex_rows[index];
}

uint16_t recipe_item(int index) {
    if (index < 0 || static_cast<size_t>(index) >= g_data.recipes.size()) return 0;
    return g_data.recipes[index];
}

const std::vector<uint16_t>& cooking_table() { return g_data.cooking; }

uint16_t resident_of_dex(int index) {
    if (index < 0 || static_cast<size_t>(index) >= g_data.residents.size()) return 0;
    return g_data.residents[index];
}

uint8_t item_paint_flags(uint16_t item) {
    if (static_cast<size_t>(item) >= g_data.paint.size()) return 0;
    return g_data.paint[item];
}

bool catalogue_is_public(CatType type, int index,
                         const std::vector<std::string>& item_names) {
    if (index <= 0) return false;
    switch (type) {
        case CatType::Pokedex:
            return static_cast<size_t>(index) < g_data.dex_rows.size() &&
                   static_cast<size_t>(index) < g_data.dex.size() &&
                   g_data.dex_rows[index] != 0xFFFF && !g_data.dex[index].empty();
        case CatType::Habitats:
            return static_cast<size_t>(index) < g_data.habitat.size() &&
                   !g_data.habitat[index].empty();
        case CatType::Crafting:
            return static_cast<size_t>(index) < g_data.recipes.size() &&
                   g_data.recipes[index] != 0 &&
                   static_cast<size_t>(g_data.recipes[index]) < item_names.size() &&
                   !item_names[g_data.recipes[index]].empty();
        case CatType::Cooking:
            if (index > 0xFFFF || static_cast<size_t>(index) >= item_names.size() ||
                item_names[index].empty())
                return false;
            for (uint16_t value : g_data.cooking)
                if (value == static_cast<uint16_t>(index)) return true;
            return false;
    }
    return false;
}

std::vector<int> catalogue_entries(CatType type,
                                   const std::vector<std::string>& item_names) {
    int count = 0;
    switch (type) {
        case CatType::Pokedex: count = 1024; break;
        case CatType::Habitats: count = gd_table_size(GdTable::Habitat); break;
        case CatType::Crafting: count = 1500; break;
        case CatType::Cooking: count = static_cast<int>(item_names.size()); break;
    }
    std::vector<int> ids;
    for (int i = 1; i < count; ++i)
        if (catalogue_is_public(type, i, item_names)) ids.push_back(i);
    return ids;
}

std::string catalogue_name(CatType type, int index,
                           const std::vector<std::string>& item_names) {
    switch (type) {
        case CatType::Pokedex: {
            const uint16_t resident = resident_of_dex(index);
            if (resident > 0) {
                const std::string& name = gd_name(GdTable::Villager, resident);
                if (!name.empty()) return name;
            }
            return gd_name(GdTable::Dex, index);
        }
        case CatType::Habitats: return gd_name(GdTable::Habitat, index);
        case CatType::Crafting: {
            const uint16_t item = catalogue_item(type, index);
            return static_cast<size_t>(item) < item_names.size() ? item_names[item]
                                                                 : std::string();
        }
        case CatType::Cooking:
            return index >= 0 && static_cast<size_t>(index) < item_names.size()
                       ? item_names[index]
                       : std::string();
    }
    return std::string();
}

uint16_t catalogue_item(CatType type, int index) {
    if (type == CatType::Cooking)
        return index >= 0 && index <= 0xFFFF ? static_cast<uint16_t>(index) : 0;
    if (type == CatType::Crafting && index >= 0 &&
        static_cast<size_t>(index) < g_data.recipes.size())
        return g_data.recipes[index];
    return 0;
}

std::vector<int> cooking_variants(int item) {
    std::vector<int> ids;
    if (item < 0 || item > 0xFFFF) return ids;
    for (size_t i = 1; i < g_data.cooking.size(); ++i)
        if (g_data.cooking[i] == static_cast<uint16_t>(item))
            ids.push_back(static_cast<int>(i));
    return ids;
}

std::string catalogue_title(CatType type) {
    switch (type) {
        case CatType::Pokedex: return tr("Pokédex");
        case CatType::Habitats: return tr("Hábitats");
        case CatType::Crafting: return tr("Fabricación");
        case CatType::Cooking: return tr("Cocina");
    }
    return std::string();
}

std::string catalogue_status(CatType type, int state) {
    switch (type) {
        case CatType::Pokedex:
            return state == 2 ? tr("Registrado") : state == 1 ? tr("Visto") : tr("No visto");
        case CatType::Habitats:
            return state == 2 ? tr("Construido")
                              : state == 1 ? tr("Descubierto") : tr("No descubierto");
        case CatType::Crafting:
            return state == 2 ? tr("Aprendida") : tr("No aprendida");
        case CatType::Cooking:
            return state == 2 ? tr("Conocida") : tr("Desconocida");
    }
    return std::string();
}

std::string catalogue_action(CatType type, bool all) {
    switch (type) {
        case CatType::Pokedex: return all ? tr("Registrar todo") : tr("Registrar");
        case CatType::Habitats:
            return all ? tr("Marcar todo construido") : tr("Marcar construido");
        case CatType::Crafting: return all ? tr("Aprender todo") : tr("Aprender");
        case CatType::Cooking: return all ? tr("Marcar todo conocido") : tr("Marcar conocida");
    }
    return std::string();
}

bool reaction_is_public(int index) {
    return index >= 1 && static_cast<size_t>(index) < g_data.reaction.size() &&
           !g_data.reaction[index].empty();
}

bool skill_is_public(int index) {
    return (index >= 1 && index <= 6) || (index >= 10 && index <= 13);
}

bool skill_can_use_wheel(int index) {
    return (index >= 1 && index <= 6) || index == 12 || index == 13;
}

bool photo_op_is_public(int index) {
    return index > 0 && static_cast<size_t>(index) < g_data.photoop.size() &&
           !g_data.photoop[index].empty();
}

std::string photo_op_name(int index) {
    const std::string& name = gd_name(GdTable::PhotoOp, index);
    if (!name.empty()) return name;
    return trf("Foto {0}", {std::to_string(index)});
}

bool photo_style_is_public(int index, bool filter) {
    const std::vector<std::string>& names = filter ? g_data.photofilter : g_data.photoframe;
    return index >= 0 && static_cast<size_t>(index) < names.size() &&
           (index == 0 || !names[index].empty());
}

std::string photo_style_name(int index, bool filter) {
    if (index == 0) return tr("Ninguno");
    const std::string& name = gd_name(filter ? GdTable::PhotoFilter : GdTable::PhotoFrame, index);
    if (!name.empty()) return name;
    if (filter) return trf("Filtro {0}", {std::to_string(index)});
    return trf("Marco {0}", {std::to_string(index)});
}

bool function_flag_is_known(int index) {
    switch (index) {
        case 54:
        case 56:
        case 57:
        case 71:
        case 72:
        case 73:
        case 74:
        case 125:
        case 148:
        case 153:
            return true;
        default:
            break;
    }
    for (const FlagLabel& label : kFlagLabels)
        if (label.id == index) return true;
    return false;
}

std::string function_flag_name(int index) {
    switch (index) {
        case 54: return tr("Absorción de líquidos");
        case 56: return trf("{0} desbloqueada", {skill_label(10)});
        case 57: return trf("{0} desbloqueada", {skill_label(11)});
        case 71: return trf("{0}: mejora de comida", {skill_label(1)});
        case 72: return trf("{0}: mejora de comida", {skill_label(5)});
        case 73: return trf("{0}: mejora de comida", {skill_label(3)});
        case 74: return trf("{0}: mejora de comida", {skill_label(4)});
        case 125: return trf("{0}: efecto de comida extra", {skill_label(4)});
        case 148: return tr("Buceo desbloqueado");
        case 153: return trf("{0}: mejora de comida", {skill_label(10)});
        default: break;
    }
    for (const FlagLabel& label : kFlagLabels)
        if (label.id == index) return tr(label.text);
    return trf("función {0}", {std::to_string(index)});
}

int paint_color_count(uint16_t item) {
    if (static_cast<size_t>(item) >= g_data.paint.size()) return 0;
    return g_data.paint[item] & 3;
}

bool paint_allows_pattern(uint16_t item) {
    return static_cast<size_t>(item) < g_data.paint.size() && (g_data.paint[item] & 4) != 0;
}

std::string paint_color_name(int color) {
    if (color < 0 || color > kPaintColorCount)
        return trf("Desconocido ({0})", {std::to_string(color)});
    return tr(kPaintColorNames[color]);
}

std::string villager_name(int index) {
    const std::string& name = gd_name(GdTable::Villager, index);
    if (!name.empty()) return name;
    char text[32];
    std::snprintf(text, sizeof(text), "%04d", index);
    return trf("Habitante {0}", {text});
}

std::string area_name(int index) {
    if (index == 0) return tr("Sin casa");
    const std::string& name = gd_name(GdTable::Area, index);
    if (!name.empty()) return name;
    return trf("Zona {0}", {std::to_string(index)});
}
