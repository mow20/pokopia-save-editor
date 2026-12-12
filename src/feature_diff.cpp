#include "feature_diff.hpp"

#include <algorithm>
#include <cstring>

#include "features.hpp"
#include "game_data.hpp"
#include "i18n.hpp"

// The diff runs on every frame (main.cpp's current_diff) over a 4.6 MB payload,
// so each region is memcmp'ed first and only the entries of changed regions are
// walked. The order is fixed: villagers, abilities, flags, catalogue (Pokédex,
// Hábitats, Fabricación, Cocina) and photos.

namespace {

struct Region {
    size_t offset;
    size_t size;
};

constexpr size_t kMaxVillagerLines = 20;

// The feature offsets are version-dependent (features_set_version), so the
// sizes are refreshed on every call instead of being compile-time constants.
size_t kVillagerRecordsSize = 0;
size_t kVillagerHomesSize = 0;
size_t kPokedexSize = 0;
size_t kHabitatSize = 0;
size_t kRecipeSize = 0;
size_t kCookingSize = 0;
size_t kPhotoHistorySize = 0;
size_t kPhotoStylesSize = 0;

void refresh_sizes() {
    kVillagerRecordsSize =
        static_cast<size_t>(features::kVillagerCount) * features::kVillagerSize;
    kVillagerHomesSize =
        static_cast<size_t>(features::kVillagerCount) * features::kVillagerHomeSize;
    kPokedexSize = static_cast<size_t>(features::kPokedexCount);
    kHabitatSize =
        static_cast<size_t>(features::kHabitatCount) * features::kHabitatStride;
    kRecipeSize =
        static_cast<size_t>(features::kRecipeCount) * features::kRecipeStride;
    kCookingSize = static_cast<size_t>(features::kCookingCount);
    kPhotoHistorySize = static_cast<size_t>(features::kPhotoHistorySize);
    kPhotoStylesSize =
        static_cast<size_t>(features::kPhotoFrameCount) + features::kPhotoFilterCount;
}

// Every region the lines below report: the payload has to hold all of them.
std::vector<Region> regions() {
    return {
        {0, kVillagerRecordsSize},
        {features::kVillagerHomeOffset, kVillagerHomesSize},
        {features::kPlayerAbilitiesOffset, features::kPlayerAbilitiesSize},
        {features::kFunctionFlagsOffset, features::kFunctionFlagsSize},
        {features::kPokedexOffset, kPokedexSize},
        {features::kHabitatOffset, kHabitatSize},
        {features::kRecipeOffset, kRecipeSize},
        {features::kCookingOffset, kCookingSize},
        {features::kPhotoHistoryOffset, kPhotoHistorySize},
        {features::kPhotoStyleOffset, kPhotoStylesSize},
    };
}

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8));
}

bool region_changed(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                    size_t offset, size_t size) {
    return std::memcmp(before.data() + offset, after.data() + offset, size) != 0;
}

std::string bool_text(bool value) { return value ? tr("sí") : tr("no"); }

// ---------- Villagers ----------

void villager_lines(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                    int index, std::vector<std::string>& lines) {
    const size_t offset = static_cast<size_t>(index) * features::kVillagerSize;
    const std::string name = villager_name(index);
    const uint16_t friendship_before = read_u16(before.data() + offset + 0x11);
    const uint16_t friendship_after = read_u16(after.data() + offset + 0x11);
    const bool conversation_before = before[offset + 0xC4] != 0;
    const bool conversation_after = after[offset + 0xC4] != 0;

    if (friendship_before != friendship_after) {
        lines.push_back(trf("Habitante {0}: amistad {1} → {2}",
                            {name, std::to_string(friendship_before),
                             std::to_string(friendship_after)}));
    }
    if (conversation_before != conversation_after) {
        lines.push_back(trf("Habitante {0}: conversación del nombre: {1} → {2}",
                            {name, bool_text(conversation_before),
                             bool_text(conversation_after)}));
    }

    // Everything else in the record (and its separate home record) is read-only.
    bool other = false;
    for (size_t i = 0; i < features::kVillagerSize && !other; ++i) {
        if (i == 0x11 || i == 0x12) continue;
        const bool differs = before[offset + i] != after[offset + i];
        if (i == 0xC4)
            other = differs && conversation_before == conversation_after;
        else
            other = differs;
    }
    const size_t home =
        features::kVillagerHomeOffset + static_cast<size_t>(index) * features::kVillagerHomeSize;
    if (!other && std::memcmp(before.data() + home, after.data() + home,
                              features::kVillagerHomeSize) != 0)
        other = true;
    if (other) lines.push_back(trf("Habitante {0}: otros datos internos cambian", {name}));
}

void villager_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                      std::vector<std::string>& lines) {
    int changed = 0;
    int shown = 0;
    int emitted = 0;
    bool full = false;
    for (int index = 0; index < features::kVillagerCount; ++index) {
        const size_t offset = static_cast<size_t>(index) * features::kVillagerSize;
        const size_t home = features::kVillagerHomeOffset +
                            static_cast<size_t>(index) * features::kVillagerHomeSize;
        if (std::memcmp(before.data() + offset, after.data() + offset,
                        features::kVillagerSize) == 0 &&
            std::memcmp(before.data() + home, after.data() + home,
                        features::kVillagerHomeSize) == 0)
            continue;
        ++changed;
        if (full || emitted >= static_cast<int>(kMaxVillagerLines)) continue;
        std::vector<std::string> group;
        villager_lines(before, after, index, group);
        if (emitted + static_cast<int>(group.size()) > static_cast<int>(kMaxVillagerLines)) {
            full = true;
            continue;
        }
        emitted += static_cast<int>(group.size());
        ++shown;
        for (std::string& line : group) lines.push_back(std::move(line));
    }
    if (changed > shown)
        lines.push_back(trf("… y {0} habitantes más", {std::to_string(changed - shown)}));
}

// ---------- Player abilities ----------

std::string skill_display(int index) {
    const std::string& name = gd_name(GdTable::Skill, index);
    if (!name.empty()) return name;
    return trf("Movimiento {0}", {std::to_string(index)});
}

std::string reaction_display(int index) {
    const std::string& name = gd_name(GdTable::Reaction, index);
    if (!name.empty()) return name;
    return trf("Reacción {0}", {std::to_string(index)});
}

void abilities_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                       std::vector<std::string>& lines) {
    const size_t base = features::kPlayerAbilitiesOffset;
    bool other = false;

    for (int index = 0; index < features::kSkillCount; ++index) {
        const size_t slot = base + static_cast<size_t>(index) * features::kSkillSize;
        const uint8_t old_byte = before[slot + 4];
        const uint8_t new_byte = after[slot + 4];
        if ((old_byte & 1) != (new_byte & 1)) {
            if ((new_byte & 1) != 0)
                lines.push_back(trf("Movimiento {0}: aprendido", {skill_display(index)}));
            else
                lines.push_back(trf("Movimiento {0}: olvidado", {skill_display(index)}));
        }
        if (((old_byte ^ new_byte) & 0xFE) != 0) other = true;
        for (size_t i = 0; i < features::kSkillSize; ++i) {
            if (i == 4) continue;
            if (before[slot + i] != after[slot + i]) {
                other = true;
                break;
            }
        }
    }

    const size_t skill_wheel = base + features::kSkillCount * features::kSkillSize;
    const size_t reactions = skill_wheel + features::kSkillWheelCount;
    for (int index = 0; index < features::kReactionCount; ++index) {
        const size_t at = reactions + static_cast<size_t>(index);
        const uint8_t old_byte = before[at];
        const uint8_t new_byte = after[at];
        if ((old_byte & 1) != (new_byte & 1)) {
            if ((new_byte & 1) != 0)
                lines.push_back(trf("Reacción {0}: aprendida", {reaction_display(index)}));
            else
                lines.push_back(trf("Reacción {0}: olvidada", {reaction_display(index)}));
        }
        if (((old_byte ^ new_byte) & 0xFE) != 0) other = true;
    }

    for (int slot = 0; slot < features::kSkillWheelCount; ++slot) {
        const uint8_t old_value = before[skill_wheel + slot];
        const uint8_t new_value = after[skill_wheel + slot];
        if (old_value == new_value) continue;
        lines.push_back(trf("Rueda de movimientos, hueco {0}: {1} → {2}",
                            {std::to_string(slot + 1),
                             old_value != 0 ? skill_display(old_value) : std::string("—"),
                             new_value != 0 ? skill_display(new_value) : std::string("—")}));
    }

    const size_t reaction_wheel = reactions + features::kReactionCount;
    for (int slot = 0; slot < features::kReactionWheelCount; ++slot) {
        const size_t at = reaction_wheel + static_cast<size_t>(slot) * 2;
        const uint8_t old_id = before[at];
        const uint8_t new_id = after[at];
        if (old_id != new_id) {
            lines.push_back(trf("Rueda de reacciones, hueco {0}: {1} → {2}",
                                {std::to_string(slot + 1),
                                 old_id != 0 ? reaction_display(old_id) : std::string("—"),
                                 new_id != 0 ? reaction_display(new_id) : std::string("—")}));
        } else if (before[at + 1] != after[at + 1]) {
            lines.push_back(trf("Rueda de reacciones, hueco {0}: datos internos cambian",
                                {std::to_string(slot + 1)}));
        }
    }

    // Skill use counters and other read-only ability bytes.
    if (other) lines.push_back(tr("Habilidades: otros datos internos cambian"));
}

// ---------- Function flags ----------

void flags_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                   std::vector<std::string>& lines) {
    const size_t base = features::kFunctionFlagsOffset;
    for (int index = 1; index < features::kFunctionFlagCount; ++index) {
        const uint8_t mask = static_cast<uint8_t>(1u << (index & 7));
        const bool old_value = (before[base + (index >> 3)] & mask) != 0;
        const bool new_value = (after[base + (index >> 3)] & mask) != 0;
        if (old_value == new_value) continue;
        lines.push_back(trf("Flag {0} ({1}): {2} → {3}",
                            {std::to_string(index), function_flag_name(index),
                             bool_text(old_value), bool_text(new_value)}));
    }
    // Bit 0 of the first byte and bits 250..255 have no flag.
    if (((before[base] ^ after[base]) & 0x01) != 0 ||
        ((before[base + 31] ^ after[base + 31]) & 0xFC) != 0)
        lines.push_back(tr("Flags: otros bits cambian"));
}

// ---------- Catalogue ----------

int pokedex_state(uint8_t value) {
    return (value & 3) == 3 ? 2 : (value & 8) != 0 ? 1 : 0;
}

int habitat_state(uint8_t value) {
    return (value & 2) != 0 ? 2 : (value & 1) != 0 ? 1 : 0;
}

int crafting_state(uint8_t value) { return (value & 2) != 0 ? 2 : 0; }

int cooking_state(const std::vector<uint8_t>& payload, int item) {
    const std::vector<uint16_t>& cooking = cooking_table();
    const size_t count = std::min<size_t>(cooking.size(), features::kCookingCount);
    for (size_t variant = 1; variant < count; ++variant) {
        if (cooking[variant] == static_cast<uint16_t>(item) &&
            (payload[features::kCookingOffset + variant] & 1) != 0)
            return 2;
    }
    return 0;
}

const char* catalogue_status_text(CatType type, int state) {
    switch (type) {
        case CatType::Pokedex:
            return state == 2 ? tr("registrado") : state == 1 ? tr("visto") : tr("no visto");
        case CatType::Habitats:
            return state == 2 ? tr("construido")
                              : state == 1 ? tr("descubierto") : tr("no descubierto");
        case CatType::Crafting: return state == 2 ? tr("aprendida") : tr("no aprendida");
        case CatType::Cooking: return state == 2 ? tr("conocido") : tr("desconocido");
    }
    return "";
}

struct CatalogueChanges {
    std::vector<int> ids;
    std::vector<int> before_states;
    std::vector<int> after_states;
    bool other = false;
};

void add_catalogue_change(CatalogueChanges& changes, int id, int before_state,
                          int after_state) {
    if (before_state == after_state) {
        changes.other = true;
        return;
    }
    changes.ids.push_back(id);
    changes.before_states.push_back(before_state);
    changes.after_states.push_back(after_state);
}

std::string catalogue_name_or_id(CatType type, int id,
                                 const std::vector<std::string>& item_names) {
    std::string name = catalogue_name(type, id, item_names);
    if (name.empty()) name = trf("N.º {0}", {std::to_string(id)});
    return name;
}

void emit_catalogue(CatType type, CatalogueChanges& changes,
                    const std::vector<std::string>& item_names,
                    std::vector<std::string>& lines) {
    const std::string title = catalogue_title(type);
    const size_t count = changes.ids.size();
    if (count > 0 && count <= 5) {
        for (size_t i = 0; i < count; ++i) {
            lines.push_back(trf("{0}: {1} → {2}",
                                {title, catalogue_name_or_id(type, changes.ids[i], item_names),
                                 catalogue_status_text(type, changes.after_states[i])}));
        }
    } else if (count > 0) {
        int primary = 0;
        int secondary = 0;
        for (size_t i = 0; i < count; ++i) {
            const int before_state = changes.before_states[i];
            const int after_state = changes.after_states[i];
            switch (type) {
                case CatType::Pokedex:
                    if (before_state < 2 && after_state == 2)
                        ++primary;
                    else if (before_state == 0 && after_state == 1)
                        ++secondary;
                    break;
                case CatType::Habitats:
                    if (before_state < 2 && after_state == 2)
                        ++primary;
                    else if (before_state == 0 && after_state == 1)
                        ++secondary;
                    break;
                case CatType::Crafting:
                case CatType::Cooking:
                    if (before_state == 0 && after_state == 2) ++primary;
                    break;
            }
        }
        std::string summary;
        auto add = [&summary](const std::string& text) {
            if (!summary.empty()) summary += ", ";
            summary += text;
        };
        switch (type) {
            case CatType::Pokedex:
                if (primary > 0)
                    add(primary == 1 ? trf("+{0} registrado", {std::to_string(primary)})
                                     : trf("+{0} registrados", {std::to_string(primary)}));
                if (secondary > 0)
                    add(secondary == 1 ? trf("+{0} visto", {std::to_string(secondary)})
                                       : trf("+{0} vistos", {std::to_string(secondary)}));
                break;
            case CatType::Habitats:
                if (primary > 0)
                    add(primary == 1 ? trf("+{0} construido", {std::to_string(primary)})
                                     : trf("+{0} construidos", {std::to_string(primary)}));
                if (secondary > 0)
                    add(secondary == 1 ? trf("+{0} descubierto", {std::to_string(secondary)})
                                       : trf("+{0} descubiertos", {std::to_string(secondary)}));
                break;
            case CatType::Crafting:
                if (primary > 0)
                    add(primary == 1 ? trf("+{0} receta aprendida", {std::to_string(primary)})
                                     : trf("+{0} recetas aprendidas", {std::to_string(primary)}));
                break;
            case CatType::Cooking:
                if (primary > 0)
                    add(primary == 1 ? trf("+{0} plato conocido", {std::to_string(primary)})
                                     : trf("+{0} platos conocidos", {std::to_string(primary)}));
                break;
        }
        if (summary.empty())
            changes.other = true;
        else
            lines.push_back(trf("{0}: {1}", {title, summary}));
    }
    if (changes.other) lines.push_back(trf("{0}: otros datos internos cambian", {title}));
}

void pokedex_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                     const std::vector<std::string>& item_names,
                     std::vector<std::string>& lines) {
    CatalogueChanges changes;
    for (int index = 1; index < features::kPokedexCount; ++index) {
        const size_t at = features::kPokedexOffset + static_cast<size_t>(index);
        if (before[at] == after[at]) continue;
        add_catalogue_change(changes, index, pokedex_state(before[at]),
                             pokedex_state(after[at]));
    }
    emit_catalogue(CatType::Pokedex, changes, item_names, lines);
}

void habitat_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                     const std::vector<std::string>& item_names,
                     std::vector<std::string>& lines) {
    CatalogueChanges changes;
    for (int index = 1; index < features::kHabitatCount; ++index) {
        const size_t at =
            features::kHabitatOffset + static_cast<size_t>(index) * features::kHabitatStride;
        if (before[at] == after[at]) continue;
        add_catalogue_change(changes, index, habitat_state(before[at]),
                             habitat_state(after[at]));
    }
    emit_catalogue(CatType::Habitats, changes, item_names, lines);
}

void crafting_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                      const std::vector<std::string>& item_names,
                      std::vector<std::string>& lines) {
    CatalogueChanges changes;
    for (int index = 1; index < features::kRecipeCount; ++index) {
        const size_t at =
            features::kRecipeOffset + static_cast<size_t>(index) * features::kRecipeStride;
        if (std::memcmp(before.data() + at, after.data() + at, features::kRecipeStride) == 0)
            continue;
        // Byte 4 carries the learned bit; the learned order (bytes 2..3) is not a
        // state, so changing it alone is "other data".
        add_catalogue_change(changes, index, crafting_state(before[at + 4]),
                             crafting_state(after[at + 4]));
    }
    emit_catalogue(CatType::Crafting, changes, item_names, lines);
}

void cooking_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                     const std::vector<std::string>& item_names,
                     std::vector<std::string>& lines) {
    CatalogueChanges changes;
    const std::vector<uint16_t>& cooking = cooking_table();
    std::vector<int> variants;
    for (int variant = 1; variant < features::kCookingCount; ++variant) {
        const size_t at = features::kCookingOffset + static_cast<size_t>(variant);
        const uint8_t old_byte = before[at];
        const uint8_t new_byte = after[at];
        if (old_byte == new_byte) continue;
        if ((old_byte & 1) != (new_byte & 1))
            variants.push_back(variant);
        else
            changes.other = true;
    }
    std::vector<int> items;
    for (int variant : variants) {
        if (static_cast<size_t>(variant) >= cooking.size()) {
            changes.other = true;
            continue;
        }
        const uint16_t item = cooking[static_cast<size_t>(variant)];
        if (item == 0) {
            changes.other = true;
            continue;
        }
        if (std::find(items.begin(), items.end(), item) == items.end())
            items.push_back(item);
    }
    std::sort(items.begin(), items.end());
    for (int item : items)
        add_catalogue_change(changes, item, cooking_state(before, item),
                             cooking_state(after, item));
    emit_catalogue(CatType::Cooking, changes, item_names, lines);
}

// ---------- Photos ----------

void photo_history_section(const std::vector<uint8_t>& before,
                           const std::vector<uint8_t>& after,
                           std::vector<std::string>& lines) {
    for (int index = 1; index < features::kPhotoHistorySize; ++index) {
        const size_t at = features::kPhotoHistoryOffset + static_cast<size_t>(index);
        const uint8_t old_byte = before[at];
        const uint8_t new_byte = after[at];
        if (old_byte == new_byte) continue;
        const std::string name = photo_op_name(index);
        if ((old_byte & 1) != (new_byte & 1)) {
            lines.push_back(trf("Reto de foto «{0}»: {1} → {2}",
                                {name, (old_byte & 1) != 0 ? tr("completado") : tr("pendiente"),
                                 (new_byte & 1) != 0 ? tr("completado") : tr("pendiente")}));
        } else {
            lines.push_back(trf("Reto de foto «{0}»: datos internos cambian", {name}));
        }
    }
}

void photo_style_section(const std::vector<uint8_t>& before, const std::vector<uint8_t>& after,
                         bool filter, std::vector<std::string>& lines) {
    const int count = filter ? features::kPhotoFilterCount : features::kPhotoFrameCount;
    const size_t base =
        features::kPhotoStyleOffset + (filter ? features::kPhotoFrameCount : 0);
    for (int index = 0; index < count; ++index) {
        const size_t at = base + static_cast<size_t>(index);
        const uint8_t old_byte = before[at];
        const uint8_t new_byte = after[at];
        if (old_byte == new_byte) continue;
        const bool old_unlocked = index == 0 || (old_byte & 1) != 0;
        const bool new_unlocked = index == 0 || (new_byte & 1) != 0;
        const std::string name = photo_style_name(index, filter);
        const char* unlocked_text = tr("desbloqueado");
        const char* locked_text = tr("bloqueado");
        if (old_unlocked != new_unlocked) {
            if (filter)
                lines.push_back(trf("Filtro {0}: {1} → {2}",
                                    {name, old_unlocked ? unlocked_text : locked_text,
                                     new_unlocked ? unlocked_text : locked_text}));
            else
                lines.push_back(trf("Marco {0}: {1} → {2}",
                                    {name, old_unlocked ? unlocked_text : locked_text,
                                     new_unlocked ? unlocked_text : locked_text}));
        } else if (filter) {
            lines.push_back(trf("Filtro {0}: datos internos cambian", {name}));
        } else {
            lines.push_back(trf("Marco {0}: datos internos cambian", {name}));
        }
    }
}

}  // namespace

std::vector<std::string> feature_diff_lines(const std::vector<uint8_t>& before,
                                            const std::vector<uint8_t>& after, uint32_t version,
                                            const std::vector<std::string>& item_names) {
    std::vector<std::string> lines;
    if (!features_available(version) || version != features::features_version() ||
        before.size() != after.size())
        return lines;
    refresh_sizes();
    for (const Region& region : regions()) {
        if (region.offset > before.size() || region.size > before.size() - region.offset)
            return lines;
    }

    if (region_changed(before, after, 0, kVillagerRecordsSize) ||
        region_changed(before, after, features::kVillagerHomeOffset, kVillagerHomesSize))
        villager_section(before, after, lines);

    if (region_changed(before, after, features::kPlayerAbilitiesOffset,
                       features::kPlayerAbilitiesSize))
        abilities_section(before, after, lines);

    if (region_changed(before, after, features::kFunctionFlagsOffset,
                       features::kFunctionFlagsSize))
        flags_section(before, after, lines);

    if (region_changed(before, after, features::kPokedexOffset, kPokedexSize))
        pokedex_section(before, after, item_names, lines);
    if (region_changed(before, after, features::kHabitatOffset, kHabitatSize))
        habitat_section(before, after, item_names, lines);
    if (region_changed(before, after, features::kRecipeOffset, kRecipeSize))
        crafting_section(before, after, item_names, lines);
    if (region_changed(before, after, features::kCookingOffset, kCookingSize))
        cooking_section(before, after, item_names, lines);

    if (region_changed(before, after, features::kPhotoHistoryOffset, kPhotoHistorySize))
        photo_history_section(before, after, lines);
    if (region_changed(before, after, features::kPhotoStyleOffset, kPhotoStylesSize)) {
        photo_style_section(before, after, false, lines);
        photo_style_section(before, after, true, lines);
    }
    return lines;
}
