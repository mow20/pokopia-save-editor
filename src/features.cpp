#include "features.hpp"

#include "i18n.hpp"

#include <algorithm>

namespace {

constexpr const char* kUnavailable = TR_NOOP("solo disponible en saves 2.0.1 y 3.0.0");
constexpr const char* kTooSmall = TR_NOOP("el save es demasiado pequeño");
constexpr const char* kOutOfRange = TR_NOOP("valor fuera de rango");

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8));
}
int16_t read_i16(const uint8_t* p) { return static_cast<int16_t>(read_u16(p)); }
void write_u16(uint8_t* p, uint16_t value) {
    p[0] = static_cast<uint8_t>(value);
    p[1] = static_cast<uint8_t>(value >> 8);
}

uint32_t g_version = 0;

bool usable(uint32_t version) {
    return (version == features::kVersion201 || version == features::kVersion300) &&
           version == g_version;
}

bool in_bounds(const std::vector<uint8_t>& payload, size_t offset, size_t size) {
    return offset <= payload.size() && size <= payload.size() - offset;
}

// Version and bounds gate for an edit; fills error when it fails.
bool require_edit(const std::vector<uint8_t>& payload, uint32_t version, size_t offset,
                  size_t size, std::string& error) {
    if (!usable(version)) {
        error = tr(kUnavailable);
        return false;
    }
    if (!in_bounds(payload, offset, size)) {
        error = tr(kTooSmall);
        return false;
    }
    return true;
}

bool require_abilities(const std::vector<uint8_t>& payload, uint32_t version,
                       std::string& error) {
    return require_edit(payload, version, features::kPlayerAbilitiesOffset,
                        features::kPlayerAbilitiesSize, error);
}

bool require_flags(const std::vector<uint8_t>& payload, uint32_t version,
                   std::string& error) {
    return require_edit(payload, version, features::kFunctionFlagsOffset,
                        features::kFunctionFlagsSize, error);
}

bool read_flags(const std::vector<uint8_t>& payload, uint32_t version, int index,
                bool& out) {
    if (!usable(version) || index < 1 || index >= features::kFunctionFlagCount) return false;
    if (!in_bounds(payload, features::kFunctionFlagsOffset, features::kFunctionFlagsSize))
        return false;
    const uint8_t byte = payload[features::kFunctionFlagsOffset + (index >> 3)];
    out = (byte & (1u << (index & 7))) != 0;
    return true;
}

// Layout inside PlayerAbilities.
size_t skill_offset(int index) {
    return features::kPlayerAbilitiesOffset + static_cast<size_t>(index) * features::kSkillSize;
}
size_t skill_wheel_offset() {
    return features::kPlayerAbilitiesOffset + features::kSkillCount * features::kSkillSize;
}
size_t reaction_offset(int index) {
    return skill_wheel_offset() + features::kSkillWheelCount + static_cast<size_t>(index);
}
size_t reaction_wheel_offset() {
    return skill_wheel_offset() + features::kSkillWheelCount + features::kReactionCount;
}

bool skill_learned_raw(const std::vector<uint8_t>& payload, int index) {
    return (payload[skill_offset(index) + 4] & 1) != 0;
}
bool reaction_learned_raw(const std::vector<uint8_t>& payload, int index) {
    return (payload[reaction_offset(index)] & 1) != 0;
}

// Flag byte helpers, valid after require_flags().
uint8_t flag_byte(const std::vector<uint8_t>& payload, int byte) {
    return payload[features::kFunctionFlagsOffset + byte];
}
void set_flag_byte(std::vector<uint8_t>& payload, int byte, uint8_t mask) {
    payload[features::kFunctionFlagsOffset + byte] |= mask;
}

// PokoHex PlayerAbilities.UnlockRockSmashFood (needs Golpe Roca learned).
bool unlock_rock_smash_food(std::vector<uint8_t>& payload, std::string& error) {
    if (!skill_learned_raw(payload, 4)) {
        error = tr("Aprende Golpe Roca primero");
        return false;
    }
    // Food availability (74) and the extra effect (125) are separate flags.
    set_flag_byte(payload, 9, 4);
    set_flag_byte(payload, 15, 32);
    return true;
}

bool rock_smash_food_unlocked_raw(const std::vector<uint8_t>& payload) {
    return (flag_byte(payload, 9) & 4) != 0 && (flag_byte(payload, 15) & 32) != 0;
}

// PokoHex Skill: learned bit only, no public/flag checks (used by slots).
void learn_skill_raw(std::vector<uint8_t>& payload, int index) {
    payload[skill_offset(index) + 4] |= 1;
}
void learn_reaction_raw(std::vector<uint8_t>& payload, int index) {
    payload[reaction_offset(index)] |= 1;
}

// PokoHex PlayerAbilities.SetSkillSlot, without the checks.
void set_skill_slot_raw(std::vector<uint8_t>& payload, int slot, uint8_t index) {
    uint8_t* wheel = payload.data() + skill_wheel_offset();
    const uint8_t previous = wheel[slot];
    if (previous == index) return;
    if (index != 0) {
        const uint8_t* found = std::find(wheel, wheel + features::kSkillWheelCount, index);
        if (found != wheel + features::kSkillWheelCount)
            wheel[found - wheel] = previous;
    }
    wheel[slot] = index;
}

// PokoHex PlayerAbilities.SetReactionSlot, without the checks.
void set_reaction_slot_raw(std::vector<uint8_t>& payload, int slot, uint8_t index) {
    uint8_t* wheel = payload.data() + reaction_wheel_offset();
    if (wheel[slot * 2] == index) return;
    if (index != 0) {
        for (int i = 0; i < features::kReactionWheelCount; ++i) {
            if (i == slot || wheel[i * 2] != index) continue;
            // Move both saved bytes with the reaction when swapping slots.
            std::swap(wheel[slot * 2], wheel[i * 2]);
            std::swap(wheel[slot * 2 + 1], wheel[i * 2 + 1]);
            return;
        }
    }
    wheel[slot * 2] = index;
    wheel[slot * 2 + 1] = 0;
}

// Variant indices (cooking table positions) that produce this item.
std::vector<int> cooking_variants(const std::vector<uint16_t>& cooking, int item) {
    std::vector<int> variants;
    const size_t count = std::min<size_t>(cooking.size(), features::kCookingCount);
    for (size_t i = 1; i < count; ++i) {
        if (cooking[i] == item) variants.push_back(static_cast<int>(i));
    }
    return variants;
}

// Entries per catalogue type; index 0 is not a real entry.
int catalogue_count(features::CatalogueType type) {
    switch (type) {
        case features::CatalogueType::Pokedex: return features::kPokedexCount;
        case features::CatalogueType::Habitats: return features::kHabitatCount;
        case features::CatalogueType::Crafting: return features::kRecipeCount;
        case features::CatalogueType::Cooking: return features::kObtainedCount;
    }
    return 0;
}

// Region that holds the whole table of a type, and the byte an entry starts at.
bool catalogue_region(const std::vector<uint8_t>& payload, uint32_t version,
                      features::CatalogueType type) {
    if (!usable(version)) return false;
    switch (type) {
        case features::CatalogueType::Pokedex:
            return in_bounds(payload, features::kPokedexOffset, features::kPokedexCount);
        case features::CatalogueType::Habitats:
            return in_bounds(payload, features::kHabitatOffset,
                             features::kHabitatCount * features::kHabitatStride);
        case features::CatalogueType::Crafting:
            return in_bounds(payload, features::kRecipeOffset,
                             features::kRecipeCount * features::kRecipeStride);
        case features::CatalogueType::Cooking:
            return in_bounds(payload, features::kCookingOffset, features::kCookingCount);
    }
    return false;
}

}  // namespace

bool features_available(uint32_t version) {
    return version == features::kVersion201 || version == features::kVersion300;
}

namespace features {

bool features_set_version(uint32_t version) {
    if (version != kVersion201 && version != kVersion300) {
        g_version = 0;
        return false;
    }
    // Only the offsets/sizes that differ between versions are mutable; the
    // shared structure sizes are constexpr in features.hpp.
    if (version == kVersion201) {
        kObtainedOffset = 0x402ED9;
        kObtainedCount = 4600;
        kPlayerAbilitiesOffset = 0x405047;
        kReactionCount = 128;
        kReactionPublicLimit = 95;
        kFunctionFlagsOffset = 0x220F04;
        kPhotoHistoryOffset = 0x467E5E;
        kPokedexOffset = 0x426EFF;
        kHabitatOffset = 0x4256FF;
        kRecipeOffset = 0x3FCB4C;
        kCookingOffset = 0x3FEE74;
    } else {
        kObtainedOffset = 0x40D22B;
        kObtainedCount = 6000;
        kPlayerAbilitiesOffset = 0x40F911;
        kReactionCount = 255;
        kReactionPublicLimit = 254;
        kFunctionFlagsOffset = 0x227DEA;
        kPhotoHistoryOffset = 0x4727A7;
        kPokedexOffset = 0x431848;
        kHabitatOffset = 0x430048;
        kRecipeOffset = 0x406E9E;
        kCookingOffset = 0x4091C6;
    }
    kPlayerAbilitiesSize =
        kSkillCount * kSkillSize + kSkillWheelCount + kReactionCount + kReactionWheelCount * 2;
    kPhotoStyleOffset = kPhotoHistoryOffset + kPhotoHistorySize;
    g_version = version;
    return true;
}

uint32_t features_version() { return g_version; }

// ---------- Villagers ----------

bool villager(const std::vector<uint8_t>& payload, uint32_t version, int index,
              Villager& out) {
    if (index < 0 || index >= kVillagerCount) return false;
    const size_t offset = static_cast<size_t>(index) * kVillagerSize;
    const size_t home = kVillagerHomeOffset + static_cast<size_t>(index) * kVillagerHomeSize;
    if (!usable(version) || !in_bounds(payload, offset, kVillagerSize) ||
        !in_bounds(payload, home, kVillagerHomeSize))
        return false;
    const uint8_t* p = payload.data() + offset;
    out.index = index;
    out.is_empty = true;
    for (size_t i = 1; i < 17; ++i) {
        if (p[i] != 0) {
            out.is_empty = false;
            break;
        }
    }
    out.friendship = read_u16(p + 0x11);
    out.thank_points = read_u16(p + 0x13);
    out.received_present_level = p[0x15];
    out.waiting_for_present = p[0x16] != 0;
    out.name_conversation_finished = p[0xC4] != 0;
    const uint8_t* h = payload.data() + home;
    out.home.type = h[0];
    out.home.unique_id = read_u16(h + 1);
    out.home.stage_id = h[3];
    out.home.block_x = read_i16(h + 6);
    out.home.block_y = read_i16(h + 8);
    out.home.block_z = read_i16(h + 10);
    return true;
}

std::vector<int> villager_ids(const std::vector<uint8_t>& payload, uint32_t version) {
    std::vector<int> ids;
    if (!usable(version)) return ids;
    for (int i = 0; i < kVillagerCount; ++i) {
        Villager entry;
        if (villager(payload, version, i, entry) && !entry.is_empty) ids.push_back(i);
    }
    return ids;
}

int villager_non_empty(const std::vector<uint8_t>& payload, uint32_t version) {
    return static_cast<int>(villager_ids(payload, version).size());
}

bool set_friendship(std::vector<uint8_t>& payload, uint32_t version, int index,
                    uint16_t value, std::string& error, uint16_t ceiling) {
    if (index < 0 || index >= kVillagerCount) {
        error = tr(kOutOfRange);
        return false;
    }
    const size_t offset = static_cast<size_t>(index) * kVillagerSize;
    if (!require_edit(payload, version, offset, kVillagerSize, error)) return false;
    const uint16_t current = read_u16(payload.data() + offset + 0x11);
    const uint16_t maximum = std::max({kFriendshipTierMaximum, current, ceiling});
    if (value > maximum) {
        error = trf("la amistad no puede superar {0}", {std::to_string(maximum)});
        return false;
    }
    write_u16(payload.data() + offset + 0x11, value);
    return true;
}

bool set_name_conversation_finished(std::vector<uint8_t>& payload, uint32_t version,
                                    int index, bool value, std::string& error) {
    if (index < 0 || index >= kVillagerCount) {
        error = tr(kOutOfRange);
        return false;
    }
    const size_t offset = static_cast<size_t>(index) * kVillagerSize;
    if (!require_edit(payload, version, offset, kVillagerSize, error)) return false;
    payload[offset + 0xC4] = value ? 1 : 0;
    return true;
}

// ---------- Function flags ----------

bool function_flag(const std::vector<uint8_t>& payload, uint32_t version, int index,
                   bool& out) {
    return read_flags(payload, version, index, out);
}

bool set_function_flag(std::vector<uint8_t>& payload, uint32_t version, int index,
                       bool value, std::string& error) {
    if (index < 1 || index >= kFunctionFlagCount) {
        error = tr(kOutOfRange);
        return false;
    }
    if (!require_flags(payload, version, error)) return false;
    uint8_t& byte = payload[kFunctionFlagsOffset + (index >> 3)];
    const uint8_t mask = static_cast<uint8_t>(1u << (index & 7));
    byte = value ? static_cast<uint8_t>(byte | mask) : static_cast<uint8_t>(byte & ~mask);
    return true;
}

// ---------- Player abilities ----------

bool is_skill_public(int index) {
    return (index >= 1 && index <= 6) || (index >= 10 && index <= 13);
}

bool skill_can_use_wheel(int index) {
    return (index >= 1 && index <= 6) || index == 12 || index == 13;
}

bool is_reaction_public(int index, const std::vector<bool>& reaction_public) {
    return index >= 1 && index <= kReactionPublicLimit &&
           static_cast<size_t>(index) < reaction_public.size() &&
           reaction_public[static_cast<size_t>(index)];
}

bool skill_learned(const std::vector<uint8_t>& payload, uint32_t version, int index) {
    if (!usable(version) || index < 0 || index >= kSkillCount) return false;
    if (!in_bounds(payload, kPlayerAbilitiesOffset, kPlayerAbilitiesSize)) return false;
    return skill_learned_raw(payload, index);
}

bool reaction_learned(const std::vector<uint8_t>& payload, uint32_t version, int index) {
    if (!usable(version) || index < 0 || index >= kReactionCount) return false;
    if (!in_bounds(payload, kPlayerAbilitiesOffset, kPlayerAbilitiesSize)) return false;
    return reaction_learned_raw(payload, index);
}

bool is_skill_learned(const std::vector<uint8_t>& payload, uint32_t version, int index) {
    if (!is_skill_public(index)) return false;
    if (!skill_learned(payload, version, index)) return false;
    if (!in_bounds(payload, kFunctionFlagsOffset, kFunctionFlagsSize)) return false;
    // Surf and Glide also need their separate permission flags.
    if (index == 10) return (flag_byte(payload, 7) & 1) != 0;
    if (index == 11) return (flag_byte(payload, 7) & 2) != 0;
    return true;
}

bool learn_skill(std::vector<uint8_t>& payload, uint32_t version, int index,
                 std::string& error) {
    if (!is_skill_public(index)) {
        error = tr("elige un movimiento de la lista");
        return false;
    }
    if (!require_abilities(payload, version, error)) return false;
    if (!require_flags(payload, version, error)) return false;
    if (index == 10)
        set_flag_byte(payload, 7, 1);
    else if (index == 11)
        set_flag_byte(payload, 7, 2);
    if (skill_learned_raw(payload, index)) return true;
    learn_skill_raw(payload, index);
    if (skill_can_use_wheel(index)) {
        const uint8_t* wheel = payload.data() + skill_wheel_offset();
        const uint8_t* found = std::find(wheel, wheel + kSkillWheelCount,
                                         static_cast<uint8_t>(index));
        if (found == wheel + kSkillWheelCount) {
            const uint8_t* empty = std::find(wheel, wheel + kSkillWheelCount, uint8_t{0});
            if (empty != wheel + kSkillWheelCount)
                set_skill_slot_raw(payload, static_cast<int>(empty - wheel),
                                   static_cast<uint8_t>(index));
        }
    }
    return true;
}

bool learn_reaction(std::vector<uint8_t>& payload, uint32_t version, int index,
                    const std::vector<bool>& reaction_public, std::string& error) {
    if (!is_reaction_public(index, reaction_public)) {
        error = tr("elige una reacción de la lista");
        return false;
    }
    if (!require_abilities(payload, version, error)) return false;
    if (reaction_learned_raw(payload, index)) return true;
    learn_reaction_raw(payload, index);
    const uint8_t* wheel = payload.data() + reaction_wheel_offset();
    int empty = -1;
    for (int i = 0; i < kReactionWheelCount; ++i) {
        const uint8_t id = wheel[i * 2];
        if (id == index) return true;
        if (id == 0 && empty < 0) empty = i;
    }
    if (empty >= 0) set_reaction_slot_raw(payload, empty, static_cast<uint8_t>(index));
    return true;
}

bool skill_slot(const std::vector<uint8_t>& payload, uint32_t version, int slot,
                uint8_t& out) {
    if (!usable(version) || slot < 0 || slot >= kSkillWheelCount) return false;
    if (!in_bounds(payload, kPlayerAbilitiesOffset, kPlayerAbilitiesSize)) return false;
    out = payload[skill_wheel_offset() + slot];
    return true;
}

bool reaction_slot(const std::vector<uint8_t>& payload, uint32_t version, int slot,
                   uint8_t& out) {
    if (!usable(version) || slot < 0 || slot >= kReactionWheelCount) return false;
    if (!in_bounds(payload, kPlayerAbilitiesOffset, kPlayerAbilitiesSize)) return false;
    out = payload[reaction_wheel_offset() + slot * 2];
    return true;
}

bool set_skill_slot(std::vector<uint8_t>& payload, uint32_t version, int slot,
                    uint8_t index, std::string& error) {
    if (slot < 0 || slot >= kSkillWheelCount) {
        error = tr(kOutOfRange);
        return false;
    }
    if (!require_abilities(payload, version, error)) return false;
    const uint8_t previous = payload[skill_wheel_offset() + slot];
    if (previous == index) return true;
    if (index != 0 && (!skill_can_use_wheel(index) || !skill_learned_raw(payload, index))) {
        error = tr("elige un movimiento aprendido del anillo o deja el hueco vacío");
        return false;
    }
    set_skill_slot_raw(payload, slot, index);
    return true;
}

bool set_reaction_slot(std::vector<uint8_t>& payload, uint32_t version, int slot,
                       uint8_t index, const std::vector<bool>& reaction_public,
                       std::string& error) {
    if (slot < 0 || slot >= kReactionWheelCount) {
        error = tr(kOutOfRange);
        return false;
    }
    if (!require_abilities(payload, version, error)) return false;
    const uint8_t previous = payload[reaction_wheel_offset() + slot * 2];
    if (previous == index) return true;
    if (index != 0 && (!is_reaction_public(index, reaction_public) ||
                       !reaction_learned_raw(payload, index))) {
        error = tr("elige una reacción aprendida o deja el hueco vacío");
        return false;
    }
    set_reaction_slot_raw(payload, slot, index);
    return true;
}

bool dive_unlocked(const std::vector<uint8_t>& payload, uint32_t version) {
    if (!usable(version) || !in_bounds(payload, kFunctionFlagsOffset, kFunctionFlagsSize))
        return false;
    return (flag_byte(payload, 18) & 16) != 0;
}

bool unlock_dive(std::vector<uint8_t>& payload, uint32_t version, std::string& error) {
    if (!require_flags(payload, version, error)) return false;
    if (!is_skill_learned(payload, version, 10)) {
        error = tr("Aprende Surf primero");
        return false;
    }
    set_flag_byte(payload, 18, 16);
    return true;
}

bool liquid_absorption_unlocked(const std::vector<uint8_t>& payload, uint32_t version) {
    if (!usable(version) || !in_bounds(payload, kFunctionFlagsOffset, kFunctionFlagsSize))
        return false;
    return (flag_byte(payload, 6) & 64) != 0;
}

bool unlock_liquid_absorption(std::vector<uint8_t>& payload, uint32_t version,
                              std::string& error) {
    if (!require_abilities(payload, version, error)) return false;
    if (!require_flags(payload, version, error)) return false;
    if (!skill_learned_raw(payload, 3)) {
        error = tr("Aprende Pistola Agua primero");
        return false;
    }
    set_flag_byte(payload, 6, 64);
    return true;
}

bool has_food_boost(int index) {
    return index == 1 || index == 3 || index == 4 || index == 5 || index == 10;
}

bool rock_smash_food_unlocked(const std::vector<uint8_t>& payload, uint32_t version) {
    if (!usable(version) || !in_bounds(payload, kFunctionFlagsOffset, kFunctionFlagsSize))
        return false;
    return rock_smash_food_unlocked_raw(payload);
}

bool can_unlock_food_boost(const std::vector<uint8_t>& payload, uint32_t version,
                           int index) {
    if (!has_food_boost(index) || !is_skill_learned(payload, version, index)) return false;
    if (index == 10 && !dive_unlocked(payload, version)) return false;
    return true;
}

bool food_boost_unlocked(const std::vector<uint8_t>& payload, uint32_t version, int index) {
    if (!usable(version) || !in_bounds(payload, kFunctionFlagsOffset, kFunctionFlagsSize))
        return false;
    switch (index) {
        case 1: return (flag_byte(payload, 8) & 128) != 0;
        case 3: return (flag_byte(payload, 9) & 2) != 0;
        case 4: return rock_smash_food_unlocked_raw(payload);
        case 5: return (flag_byte(payload, 9) & 1) != 0;
        case 10:
            return is_skill_learned(payload, version, 10) && dive_unlocked(payload, version) &&
                   (flag_byte(payload, 19) & 2) != 0;
        default: return false;
    }
}

bool unlock_food_boost(std::vector<uint8_t>& payload, uint32_t version, int index,
                       std::string& error) {
    if (!has_food_boost(index)) {
        error = tr("elige un movimiento con bonificación de comida");
        return false;
    }
    if (!require_abilities(payload, version, error)) return false;
    if (!require_flags(payload, version, error)) return false;
    if (!is_skill_learned(payload, version, index)) {
        error = tr("aprende primero el movimiento");
        return false;
    }
    if (index == 10 && !dive_unlocked(payload, version)) {
        error = tr("desbloquea Buceo primero");
        return false;
    }
    switch (index) {
        case 1: set_flag_byte(payload, 8, 128); break;
        case 3: set_flag_byte(payload, 9, 2); break;
        case 4: return unlock_rock_smash_food(payload, error);
        case 5: set_flag_byte(payload, 9, 1); break;
        case 10: set_flag_byte(payload, 19, 2); break;
        default: break;
    }
    return true;
}

// ---------- Catalogue ----------

int catalogue_state(const std::vector<uint8_t>& payload, uint32_t version,
                    CatalogueType type, int index, const std::vector<uint16_t>& cooking) {
    if (index < 1 || index >= catalogue_count(type)) return -1;
    if (!catalogue_region(payload, version, type)) return -1;
    switch (type) {
        case CatalogueType::Pokedex: {
            const uint8_t value = payload[kPokedexOffset + index];
            return (value & 3) == 3 ? 2 : (value & 8) != 0 ? 1 : 0;
        }
        case CatalogueType::Habitats: {
            const uint8_t value = payload[kHabitatOffset + static_cast<size_t>(index) * kHabitatStride];
            return (value & 2) != 0 ? 2 : (value & 1) != 0 ? 1 : 0;
        }
        case CatalogueType::Crafting:
            return (payload[kRecipeOffset + static_cast<size_t>(index) * kRecipeStride + 4] & 2) != 0
                       ? 2
                       : 0;
        case CatalogueType::Cooking:
            for (int variant : cooking_variants(cooking, index)) {
                if ((payload[kCookingOffset + variant] & 1) != 0) return 2;
            }
            return 0;
    }
    return -1;
}

bool catalogue_can_unlock(const std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, int index, bool partial,
                          const std::vector<uint16_t>& cooking) {
    const int state = catalogue_state(payload, version, type, index, cooking);
    if (state < 0) return false;
    if (state >= (partial ? 1 : 2)) return false;
    return !partial || type == CatalogueType::Pokedex || type == CatalogueType::Habitats;
}

bool catalogue_unlock_one(std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, int index, bool partial,
                          const std::vector<uint16_t>& cooking, std::string& error) {
    if (index < 1 || index >= catalogue_count(type)) {
        error = tr(kOutOfRange);
        return false;
    }
    if (!catalogue_region(payload, version, type)) {
        error = tr(usable(version) ? kTooSmall : kUnavailable);
        return false;
    }
    // Already complete (or partial not allowed): nothing to do, like PokoHex.
    if (!catalogue_can_unlock(payload, version, type, index, partial, cooking)) return true;
    return catalogue_unlock(payload, version, type, {index}, partial, cooking, error);
}

bool catalogue_unlock(std::vector<uint8_t>& payload, uint32_t version, CatalogueType type,
                      const std::vector<int>& ids, bool partial,
                      const std::vector<uint16_t>& cooking, std::string& error) {
    if (!usable(version)) {
        error = tr(kUnavailable);
        return false;
    }
    if (ids.empty()) return true;
    if (!catalogue_region(payload, version, type)) {
        error = tr(kTooSmall);
        return false;
    }
    for (int id : ids) {
        if (id < 1 || id >= catalogue_count(type)) {
            error = tr(kOutOfRange);
            return false;
        }
    }
    if (type == CatalogueType::Cooking) {
        for (int id : ids) {
            if (cooking_variants(cooking, id).empty()) {
                error = tr("ese objeto no se cocina");
                return false;
            }
        }
    }
    if (type == CatalogueType::Crafting) {
        int order = 0;
        for (int i = 0; i < kRecipeCount; ++i) {
            const uint8_t* at = payload.data() + kRecipeOffset + static_cast<size_t>(i) * kRecipeStride;
            order = std::max<int>(order, read_u16(at + 2));
        }
        if (static_cast<uint64_t>(order) + ids.size() > 65535) {
            error = tr("no hay sitio para más recetas en el orden aprendido");
            return false;
        }
        for (int id : ids) {
            uint8_t* at = payload.data() + kRecipeOffset + static_cast<size_t>(id) * kRecipeStride;
            write_u16(at + 2, static_cast<uint16_t>(++order));
            at[4] |= 2;
        }
        return true;
    }
    uint8_t mask = 1;
    if (type == CatalogueType::Pokedex) mask = partial ? 8 : 3;
    else if (type == CatalogueType::Habitats) mask = partial ? 1 : 3;
    for (int id : ids) {
        size_t offset = 0;
        if (type == CatalogueType::Pokedex)
            offset = kPokedexOffset + id;
        else if (type == CatalogueType::Habitats)
            offset = kHabitatOffset + static_cast<size_t>(id) * kHabitatStride;
        else
            offset = kCookingOffset + cooking_variants(cooking, id)[0];
        payload[offset] |= mask;
    }
    return true;
}

bool catalogue_unlock_all(std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, const std::vector<int>& public_ids,
                          const std::vector<uint16_t>& cooking, std::string& error) {
    std::vector<int> ids;
    ids.reserve(public_ids.size());
    for (int id : public_ids) {
        if (catalogue_can_unlock(payload, version, type, id, false, cooking))
            ids.push_back(id);
    }
    return catalogue_unlock(payload, version, type, ids, false, cooking, error);
}

// ---------- Item paint ----------

ItemPaint decode_paint(uint32_t raw) {
    // Patterns share the first color byte; values 32..131 select patterns 1..100.
    ItemPaint paint;
    const uint16_t first = static_cast<uint16_t>((raw >> 13) & 255);
    paint.color1 = first < 32 ? first : 0;
    paint.pattern = first < 32 ? 0 : static_cast<uint16_t>(first - 31);
    paint.color2 = static_cast<uint16_t>((raw >> 21) & 31);
    paint.color3 = static_cast<uint16_t>((raw >> 26) & 31);
    return paint;
}

int paint_color_count(uint8_t paint_flags) { return paint_flags & 3; }
bool paint_allows_pattern(uint8_t paint_flags) { return (paint_flags & 4) != 0; }

bool encode_paint(uint32_t raw, uint8_t paint_flags, const ItemPaint& paint,
                  uint32_t& out_raw, std::string& error) {
    if (decode_paint(raw) == paint) {
        out_raw = raw;
        return true;
    }
    const int count = paint_color_count(paint_flags);
    if ((raw & 0x1FFFu) == 0 || count == 0) {
        error = tr("este objeto no se puede pintar");
        return false;
    }
    if (paint.pattern > kPaintPatternCount ||
        (paint.pattern != 0 && !paint_allows_pattern(paint_flags))) {
        error = tr("elige un estampado compatible");
        return false;
    }
    if ((paint.pattern == 0 && paint.color1 > kPaintColorCount) ||
        (count > 1 && paint.color2 > kPaintColorCount) ||
        (count > 2 && paint.color3 > kPaintColorCount)) {
        error = tr("elige un color compatible");
        return false;
    }
    const uint32_t first =
        paint.pattern == 0 ? paint.color1 : static_cast<uint32_t>(paint.pattern) + 31;
    uint32_t result = (raw & ~0x001FE000u) | (first << 13);
    if (count > 1) result = (result & ~0x03E00000u) | (static_cast<uint32_t>(paint.color2) << 21);
    if (count > 2) result = (result & ~0x7C000000u) | (static_cast<uint32_t>(paint.color3) << 26);
    out_raw = result;
    return true;
}

bool paint_item(std::vector<uint8_t>& payload, uint32_t version, ItemSlot& slot,
                uint8_t paint_flags, const ItemPaint& paint, std::string& error) {
    if (!usable(version)) {
        error = tr(kUnavailable);
        return false;
    }
    uint32_t raw = 0;
    if (!encode_paint(slot.raw(), paint_flags, paint, raw, error)) return false;
    if (raw == slot.raw()) return true;
    const uint16_t id = static_cast<uint16_t>(raw & 0x1FFFu);
    // A new item also needs a Collection entry (PokoHex Item.RawValue).
    const bool mark = id != 0 && id < kObtainedCount;
    if (mark && !in_bounds(payload, kObtainedOffset, kObtainedCount)) {
        error = tr(kTooSmall);
        return false;
    }
    slot.set_raw(raw);
    if (mark && payload[kObtainedOffset + id] == 0) payload[kObtainedOffset + id] = 0x43;
    return true;
}

// ---------- Photos ----------

bool photo_completed(const std::vector<uint8_t>& payload, uint32_t version, int index,
                     bool& out) {
    if (index < 1 || index >= kPhotoHistorySize) return false;
    if (!usable(version) || !in_bounds(payload, kPhotoHistoryOffset, kPhotoHistorySize))
        return false;
    out = (payload[kPhotoHistoryOffset + index] & 1) != 0;
    return true;
}

bool photo_style_unlocked(const std::vector<uint8_t>& payload, uint32_t version,
                          int index, bool filter, bool& out) {
    const int count = filter ? kPhotoFilterCount : kPhotoFrameCount;
    if (index < 0 || index >= count) return false;
    const size_t size = kPhotoFrameCount + kPhotoFilterCount;
    if (!usable(version) || !in_bounds(payload, kPhotoStyleOffset, size)) return false;
    out = index == 0 ||
          (payload[kPhotoStyleOffset + (filter ? kPhotoFrameCount : 0) + index] & 1) != 0;
    return true;
}

}  // namespace features
