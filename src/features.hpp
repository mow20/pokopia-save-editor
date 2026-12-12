#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "save.hpp"

// Logic layer for the structures PokoHex edits besides the name, the coins and
// the inventory: villagers, function flags, player abilities, catalogue, item
// paint and the photo history. Everything works on the decompressed CMNDAT
// payload (SaveFile::payload()) plus its header version.
//
// Save 1.0.4 (0x02000046) has none of these structures: every function below
// reports "unavailable" (false, or -1 for catalogue_state) and never touches a
// byte. Reads return false when the version or the index is not valid; edits
// return false and fill `error` (Spanish, shown to the player).
//
// 2.0.1 (0x0200017D) and 3.0.0 (0x02000258) share every structure but not the
// offsets or a few counts: 3.0.0 moves the catalogue, abilities and flags,
// stores 6.000 item ids (the obtained table grows by 1.400 bytes) and adds 127
// reaction slots. The identifiers below are inline variables: SaveFile::load()
// calls features_set_version(), which fills every offset/size for the version
// of the save it just opened. Code that is not inside features.cpp must not
// assume they are still the 2.0.1 values.

bool features_available(uint32_t version);

namespace features {

// Save versions and the 2.0.1 offsets (PokoHex SaveLayout.Version381).
constexpr uint32_t kVersion104 = 0x02000046;
constexpr uint32_t kVersion201 = 0x0200017D;
constexpr uint32_t kVersion300 = 0x02000258;

// Fills the version-dependent offsets/sizes below. False when the version has
// no feature layout (1.0.4); the features are then disabled. Called by
// SaveFile::load().
bool features_set_version(uint32_t version);
// Version of the values currently loaded (0 before the first load).
uint32_t features_version();

// Obtained-items table: one byte per item id, 0x43 when collected.
inline size_t kObtainedOffset = 0x402ED9;
inline int kObtainedCount = 4600;

// Villagers: 1050 fixed slots, each with a separate home record.
constexpr int kVillagerCount = 1050;
constexpr size_t kVillagerSize = 374;
constexpr size_t kVillagerHomeOffset = 0x79824;
constexpr size_t kVillagerHomeSize = 21;
// PokoHex caps the friendship editor at 170 but never lowers the current value.
constexpr uint16_t kFriendshipTierMaximum = 170;

// Player abilities: 64 skills of 8 bytes, an 8-byte skill wheel, reaction
// bytes and a 24-slot reaction wheel of (id, byte) pairs. 3.0.0 keeps the 64
// skills but grows the reactions from 128 to 255.
inline size_t kPlayerAbilitiesOffset = 0x405047;
constexpr int kSkillCount = 64;
constexpr size_t kSkillSize = 8;
constexpr int kSkillWheelCount = 8;
inline int kReactionCount = 128;
constexpr int kReactionWheelCount = 24;
// Highest reaction id the UI offers. PokoHex's 2.0.1 table names 1..95; 3.0.0
// adds the classic 97..106 and the 14 move emotes at 117..130 (101..116 and
// 131..254 stay unnamed).
inline int kReactionPublicLimit = 100;
inline size_t kPlayerAbilitiesSize =
    kSkillCount * kSkillSize + kSkillWheelCount + kReactionCount + kReactionWheelCount * 2;

// Progress flags: 32 bytes, 250 bits, only 1..249 are used.
inline size_t kFunctionFlagsOffset = 0x220F04;
constexpr int kFunctionFlagCount = 250;
constexpr size_t kFunctionFlagsSize = 32;

// Photo history (128 frames) followed by 64 frames and 16 filters of styles.
inline size_t kPhotoHistoryOffset = 0x467E5E;
constexpr int kPhotoHistorySize = 128;
inline size_t kPhotoStyleOffset = kPhotoHistoryOffset + kPhotoHistorySize;
constexpr int kPhotoFrameCount = 64;
constexpr int kPhotoFilterCount = 16;

// Catalogue tables.
inline size_t kPokedexOffset = 0x426EFF;
constexpr int kPokedexCount = 1024;
inline size_t kHabitatOffset = 0x4256FF;
constexpr int kHabitatCount = 512;
constexpr int kHabitatStride = 12;
inline size_t kRecipeOffset = 0x3FCB4C;
constexpr int kRecipeCount = 1500;
constexpr int kRecipeStride = 6;
inline size_t kCookingOffset = 0x3FEE74;
constexpr int kCookingCount = 101;

// ---------- Villagers ----------

struct VillagerHome {
    uint8_t type = 0;
    uint16_t unique_id = 0;
    uint8_t stage_id = 0;
    int16_t block_x = 0;
    int16_t block_y = 0;
    int16_t block_z = 0;
};

struct Villager {
    int index = 0;
    bool is_empty = true;
    uint16_t friendship = 0;              // editable
    uint16_t thank_points = 0;            // read-only
    uint8_t received_present_level = 0;   // read-only
    bool waiting_for_present = false;     // read-only
    bool name_conversation_finished = false;  // editable
    VillagerHome home;                    // read-only
};

// Reads one resident slot; false when the version or the index is invalid.
bool villager(const std::vector<uint8_t>& payload, uint32_t version, int index,
              Villager& out);
// Indices of the resident slots whose name block is not empty, ascending.
std::vector<int> villager_ids(const std::vector<uint8_t>& payload, uint32_t version);
// Number of non-empty residents (0 when unavailable).
int villager_non_empty(const std::vector<uint8_t>& payload, uint32_t version);

// Friendship may not go above max(170, current, ceiling). PokoHex caps the
// spinner at max(170, value when loaded): pass that loaded value as ceiling so
// a lowered friendship can go back up to it.
bool set_friendship(std::vector<uint8_t>& payload, uint32_t version, int index,
                    uint16_t value, std::string& error, uint16_t ceiling = 0);
bool set_name_conversation_finished(std::vector<uint8_t>& payload, uint32_t version,
                                    int index, bool value, std::string& error);

// ---------- Function flags ----------

// index is 1..249 (bit index>>3, mask 1<<(index&7)).
bool function_flag(const std::vector<uint8_t>& payload, uint32_t version, int index,
                   bool& out);
bool set_function_flag(std::vector<uint8_t>& payload, uint32_t version, int index,
                       bool value, std::string& error);

// ---------- Player abilities ----------

bool is_skill_public(int index);      // 1..6 or 10..13
bool skill_can_use_wheel(int index);  // 1..6, 12 or 13
bool is_reaction_public(int index, const std::vector<bool>& reaction_public);

// Raw learned bit of the skill (or reaction) slot.
bool skill_learned(const std::vector<uint8_t>& payload, uint32_t version, int index);
bool reaction_learned(const std::vector<uint8_t>& payload, uint32_t version, int index);
// PokoHex IsSkillLearned: public, learned, and Surf/Glide also need their flag.
bool is_skill_learned(const std::vector<uint8_t>& payload, uint32_t version, int index);

// Learns the skill (or reaction) and places it in the first empty wheel slot.
bool learn_skill(std::vector<uint8_t>& payload, uint32_t version, int index,
                 std::string& error);
bool learn_reaction(std::vector<uint8_t>& payload, uint32_t version, int index,
                    const std::vector<bool>& reaction_public, std::string& error);

bool skill_slot(const std::vector<uint8_t>& payload, uint32_t version, int slot,
                uint8_t& out);
bool reaction_slot(const std::vector<uint8_t>& payload, uint32_t version, int slot,
                   uint8_t& out);
// Setting a move already in another slot swaps the two slots.
bool set_skill_slot(std::vector<uint8_t>& payload, uint32_t version, int slot,
                    uint8_t index, std::string& error);
// Swaps both saved bytes of a reaction (PokoHex moves the pair, not just the id).
bool set_reaction_slot(std::vector<uint8_t>& payload, uint32_t version, int slot,
                       uint8_t index, const std::vector<bool>& reaction_public,
                       std::string& error);

bool dive_unlocked(const std::vector<uint8_t>& payload, uint32_t version);
bool unlock_dive(std::vector<uint8_t>& payload, uint32_t version, std::string& error);
bool liquid_absorption_unlocked(const std::vector<uint8_t>& payload, uint32_t version);
bool unlock_liquid_absorption(std::vector<uint8_t>& payload, uint32_t version,
                              std::string& error);

bool has_food_boost(int index);  // 1, 3, 4, 5 or 10
bool rock_smash_food_unlocked(const std::vector<uint8_t>& payload, uint32_t version);
bool can_unlock_food_boost(const std::vector<uint8_t>& payload, uint32_t version,
                           int index);
bool food_boost_unlocked(const std::vector<uint8_t>& payload, uint32_t version, int index);
bool unlock_food_boost(std::vector<uint8_t>& payload, uint32_t version, int index,
                       std::string& error);

// ---------- Catalogue ----------

enum class CatalogueType { Pokedex, Habitats, Crafting, Cooking };

// 0 locked, 1 partial/seen, 2 complete; -1 when unavailable or out of range.
// index is the entry id: 1..1023 Pokedex, 1..511 Habitats, 1..1499 Crafting
// (recipe row) and the item id 1..4599 Cooking (its variants come from the
// cooking table, catalogue_cooking.bin). Only the ranges are validated here:
// deciding which ids have a name (PokoHex CatalogueInfo.IsPublic) needs the
// game_data tables and is the caller's job.
int catalogue_state(const std::vector<uint8_t>& payload, uint32_t version,
                    CatalogueType type, int index,
                    const std::vector<uint16_t>& cooking);
bool catalogue_can_unlock(const std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, int index, bool partial,
                          const std::vector<uint16_t>& cooking);

// Checked single entry, like Catalogue.Unlock(type, index, partial).
bool catalogue_unlock_one(std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, int index, bool partial,
                          const std::vector<uint16_t>& cooking, std::string& error);
// Bulk edit of already validated ids, like the private Catalogue.Unlock.
bool catalogue_unlock(std::vector<uint8_t>& payload, uint32_t version, CatalogueType type,
                      const std::vector<int>& ids, bool partial,
                      const std::vector<uint16_t>& cooking, std::string& error);
// Every public id that can still be completed, like Catalogue.UnlockAll.
bool catalogue_unlock_all(std::vector<uint8_t>& payload, uint32_t version,
                          CatalogueType type, const std::vector<int>& public_ids,
                          const std::vector<uint16_t>& cooking, std::string& error);

// ---------- Item paint ----------

struct ItemPaint {
    uint16_t color1 = 0;
    uint16_t color2 = 0;
    uint16_t color3 = 0;
    uint16_t pattern = 0;

    bool operator==(const ItemPaint& other) const {
        return color1 == other.color1 && color2 == other.color2 && color3 == other.color3 &&
               pattern == other.pattern;
    }
    bool operator!=(const ItemPaint& other) const { return !(*this == other); }
};

constexpr int kPaintColorCount = 18;
constexpr int kPaintPatternCount = 100;

// Decodes the paint packed in an ItemSlot raw value (no table needed).
ItemPaint decode_paint(uint32_t raw);
// PokoHex ItemPaintInfo: flags byte of the item, count = flags&3, pattern = flags&4.
int paint_color_count(uint8_t paint_flags);
bool paint_allows_pattern(uint8_t paint_flags);
// Validates and packs a paint; out_raw is only written on success.
bool encode_paint(uint32_t raw, uint8_t paint_flags, const ItemPaint& paint,
                  uint32_t& out_raw, std::string& error);
// Applies the paint to an inventory slot and marks a brand new item as collected
// (0x43) exactly like SaveFile::mark_item_collected. An existing item keeps its
// collection byte.
bool paint_item(std::vector<uint8_t>& payload, uint32_t version, ItemSlot& slot,
                uint8_t paint_flags, const ItemPaint& paint, std::string& error);

// ---------- Photos ----------

// index 1..127 (0 is unused).
bool photo_completed(const std::vector<uint8_t>& payload, uint32_t version, int index,
                     bool& out);
// index 0..63 frames or 0..15 filters; frame/filter 0 is always unlocked.
bool photo_style_unlocked(const std::vector<uint8_t>& payload, uint32_t version,
                          int index, bool filter, bool& out);

}  // namespace features
