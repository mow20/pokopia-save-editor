// Host tests for the features layer (src/features.cpp): villagers, function
// flags, abilities, catalogue, item paint and photos, against synthetic 2.0.1
// payloads and the real save in test-save/G00/CMNDAT.BIN.
// Build with tests/run-features-tests.sh.

#include "features.hpp"
#include "save.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(condition, message)                                          \
    do {                                                                   \
        if (!(condition)) {                                                \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

constexpr uint32_t kVersion201 = 0x0200017D;
constexpr uint32_t kVersion104 = 0x02000046;
constexpr size_t kSize201 = 0x470CED;
constexpr size_t kSize104 = 0x3EF3DC;

using features::CatalogueType;
using features::ItemPaint;
using features::Villager;

struct TestDir {
    fs::path root;
    TestDir() {
        root = fs::temp_directory_path() / ("pokoedit-features-" + std::to_string(getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "G00");
    }
    ~TestDir() { fs::remove_all(root); }
    fs::path common() const { return root / "G00" / "CMNDAT.BIN"; }
    fs::path backups() const { return root / "backups"; }
};

std::vector<uint8_t> empty_payload(size_t size = kSize201) {
    return std::vector<uint8_t>(size, 0);
}

// Copies the real save and loads it into save; false when the fixture is absent.
bool load_real(SaveFile& save, TestDir& dir) {
    const fs::path source = fs::path("test-save") / "G00" / "CMNDAT.BIN";
    if (!fs::exists(source)) return false;
    fs::copy_file(source, dir.common(), fs::copy_options::overwrite_existing);
    std::string error;
    if (!save.load(dir.common().string(), error)) {
        std::fprintf(stderr, "real save load failed: %s\n", error.c_str());
        return false;
    }
    return true;
}

std::vector<size_t> diff(const std::vector<uint8_t>& before,
                         const std::vector<uint8_t>& after) {
    std::vector<size_t> offsets;
    if (before.size() != after.size()) return offsets;
    for (size_t i = 0; i < before.size(); ++i)
        if (before[i] != after[i]) offsets.push_back(i);
    return offsets;
}

bool all_within(const std::vector<size_t>& offsets, std::initializer_list<size_t> allowed) {
    for (size_t offset : offsets) {
        bool found = false;
        for (size_t candidate : allowed)
            if (offset == candidate) found = true;
        if (!found) return false;
    }
    return true;
}

// item_paint.bin values the tests need (real table: 1510/1391 = 7, 616 = 2,
// 679 = 1, new items like 2340 cannot be painted).
std::vector<uint8_t> paint_flags_table() {
    std::vector<uint8_t> flags(features::kObtainedCount, 0);
    flags[1510] = 7;
    flags[1391] = 7;
    flags[616] = 2;
    flags[679] = 1;
    return flags;
}

std::vector<bool> reaction_public_table() {
    std::vector<bool> table(128, false);
    for (int i = 6; i <= 45; ++i) table[static_cast<size_t>(i)] = true;
    for (int i = 83; i <= 87; ++i) table[static_cast<size_t>(i)] = true;
    table[93] = true;
    table[95] = true;
    return table;
}

// Cooking variants used by the tests: item 26 comes from variants 5 and 25,
// item 22 from variant 1 (as in the real catalogue_cooking.bin).
std::vector<uint16_t> cooking_table() {
    std::vector<uint16_t> cooking(features::kCookingCount, 0);
    cooking[1] = 22;
    cooking[5] = 26;
    cooking[25] = 26;
    return cooking;
}

void set_skill_bit(std::vector<uint8_t>& payload, int index) {
    payload[features::kPlayerAbilitiesOffset + static_cast<size_t>(index) * features::kSkillSize +
            4] |= 1;
}

uint16_t recipe_order(const std::vector<uint8_t>& payload, int index) {
    const uint8_t* at =
        payload.data() + features::kRecipeOffset + static_cast<size_t>(index) * features::kRecipeStride;
    return static_cast<uint16_t>(at[2] | (at[3] << 8));
}

int max_recipe_order(const std::vector<uint8_t>& payload) {
    int order = 0;
    for (int i = 0; i < features::kRecipeCount; ++i)
        order = std::max<int>(order, recipe_order(payload, i));
    return order;
}

// ---------- Version gate ----------

void test_versions() {
    CHECK(features_available(kVersion201), "2.0.1 available");
    CHECK(!features_available(kVersion104), "1.0.4 unavailable");
    CHECK(!features_available(0), "unknown version unavailable");

    std::string error;
    std::vector<uint8_t> payload = empty_payload(kSize104);
    const std::vector<uint8_t> before = payload;

    Villager villager;
    CHECK(!features::villager(payload, kVersion104, 0, villager), "1.0.4 villager unavailable");
    CHECK(features::villager_ids(payload, kVersion104).empty(), "1.0.4 villager list empty");
    CHECK(features::villager_non_empty(payload, kVersion104) == 0, "1.0.4 villager count");
    CHECK(!features::set_friendship(payload, kVersion104, 0, 1, error), "1.0.4 friendship");
    CHECK(!features::set_name_conversation_finished(payload, kVersion104, 0, true, error),
          "1.0.4 conversation");

    bool flag = true;
    CHECK(!features::function_flag(payload, kVersion104, 3, flag), "1.0.4 flag read");
    CHECK(flag, "1.0.4 flag read untouched");
    CHECK(!features::set_function_flag(payload, kVersion104, 3, true, error), "1.0.4 flag write");

    CHECK(!features::is_skill_learned(payload, kVersion104, 1), "1.0.4 learned");
    CHECK(!features::learn_skill(payload, kVersion104, 1, error), "1.0.4 learn skill");
    CHECK(!features::learn_reaction(payload, kVersion104, 6, reaction_public_table(), error),
          "1.0.4 learn reaction");
    uint8_t slot = 7;
    CHECK(!features::skill_slot(payload, kVersion104, 0, slot), "1.0.4 skill slot");
    CHECK(!features::set_skill_slot(payload, kVersion104, 0, 1, error), "1.0.4 skill slot write");
    CHECK(!features::set_reaction_slot(payload, kVersion104, 0, 6, reaction_public_table(), error),
          "1.0.4 reaction slot write");
    CHECK(!features::dive_unlocked(payload, kVersion104), "1.0.4 dive");
    CHECK(!features::unlock_dive(payload, kVersion104, error), "1.0.4 dive write");
    CHECK(!features::liquid_absorption_unlocked(payload, kVersion104), "1.0.4 absorption");
    CHECK(!features::rock_smash_food_unlocked(payload, kVersion104), "1.0.4 rock smash food");
    CHECK(!features::can_unlock_food_boost(payload, kVersion104, 1), "1.0.4 food boost");
    CHECK(!features::unlock_food_boost(payload, kVersion104, 1, error), "1.0.4 food boost write");

    const std::vector<uint16_t> cooking = cooking_table();
    CHECK(features::catalogue_state(payload, kVersion104, CatalogueType::Pokedex, 1, cooking) == -1,
          "1.0.4 catalogue state");
    CHECK(!features::catalogue_can_unlock(payload, kVersion104, CatalogueType::Habitats, 1, false,
                                          cooking),
          "1.0.4 catalogue can unlock");
    CHECK(!features::catalogue_unlock_one(payload, kVersion104, CatalogueType::Pokedex, 1, false,
                                          cooking, error),
          "1.0.4 catalogue unlock");
    CHECK(!features::catalogue_unlock_all(payload, kVersion104, CatalogueType::Pokedex, {1, 2},
                                          cooking, error),
          "1.0.4 catalogue unlock all");

    bool completed = true;
    CHECK(!features::photo_completed(payload, kVersion104, 1, completed), "1.0.4 photo");
    CHECK(completed, "1.0.4 photo read untouched");
    bool unlocked = false;
    CHECK(!features::photo_style_unlocked(payload, kVersion104, 1, false, unlocked),
          "1.0.4 photo style");

    ItemSlot item;
    item.set_raw(1510);
    item.bytes[4] = 1;
    CHECK(!features::paint_item(payload, kVersion104, item, 7, ItemPaint{1, 0, 0, 0}, error),
          "1.0.4 paint");

    CHECK(payload == before, "1.0.4 payload untouched");
    CHECK(features::is_skill_public(10) && features::is_skill_public(13) &&
              !features::is_skill_public(7),
          "skill public table");
    CHECK(features::skill_can_use_wheel(12) && features::skill_can_use_wheel(13) &&
              !features::skill_can_use_wheel(10),
          "skill wheel table");
    CHECK(features::has_food_boost(4) && !features::has_food_boost(2), "food boost table");
}

// ---------- Function flags ----------

void test_function_flags() {
    std::vector<uint8_t> payload = empty_payload();
    const std::vector<uint8_t> before = payload;
    std::string error;

    bool value = true;
    CHECK(!features::function_flag(payload, kVersion201, 0, value), "flag 0 rejected");
    CHECK(!features::function_flag(payload, kVersion201, 250, value), "flag 250 rejected");
    CHECK(!features::set_function_flag(payload, kVersion201, 0, true, error), "flag 0 rejected");
    CHECK(!features::set_function_flag(payload, kVersion201, 250, true, error), "flag 250 rejected");

    for (int index = 1; index < features::kFunctionFlagCount; ++index) {
        CHECK(features::set_function_flag(payload, kVersion201, index, true, error),
              "flag set");
        CHECK(features::function_flag(payload, kVersion201, index, value) && value,
              "flag set round trip");
        CHECK(features::set_function_flag(payload, kVersion201, index, false, error),
              "flag clear");
        CHECK(features::function_flag(payload, kVersion201, index, value) && !value,
              "flag clear round trip");
    }
    CHECK(payload == before, "flags return to the initial payload");

    TestDir dir;
    SaveFile save;
    if (load_real(save, dir)) {
        const std::vector<uint8_t> base = save.payload();
        CHECK(features::function_flag(save.payload(), kVersion201, 1, value) && !value,
              "real flag 1 unset");
        CHECK(features::set_function_flag(save.payload(), kVersion201, 1, true, error),
              "real flag 1 set");
        CHECK(all_within(diff(base, save.payload()),
                         {features::kFunctionFlagsOffset}),
              "only the flag byte changes");
        CHECK(features::function_flag(save.payload(), kVersion201, 1, value) && value,
              "real flag 1 reads true");
        CHECK(features::set_function_flag(save.payload(), kVersion201, 1, false, error),
              "real flag 1 clear");
        CHECK(save.payload() == base, "real flags restored");
    } else {
        std::printf("test-save not present, skipping real-flag test\n");
    }
}

// ---------- Villagers ----------

void test_villagers_synthetic() {
    std::vector<uint8_t> payload = empty_payload();
    std::string error;
    Villager entry;
    CHECK(features::villager(payload, kVersion201, 0, entry), "villager 0 readable");
    CHECK(entry.is_empty, "villager 0 empty");
    CHECK(!features::villager(payload, kVersion201, -1, entry), "negative villager rejected");
    CHECK(!features::villager(payload, kVersion201, features::kVillagerCount, entry),
          "villager past the end rejected");

    // Any non-zero name byte makes the slot non-empty.
    payload[1] = 0x41;
    CHECK(features::villager(payload, kVersion201, 0, entry) && !entry.is_empty,
          "name byte marks the villager");
    payload[1] = 0;

    // Friendship caps at 170 but never below an already higher value.
    CHECK(features::set_friendship(payload, kVersion201, 0, 170, error), "friendship 170");
    CHECK(!features::set_friendship(payload, kVersion201, 0, 171, error), "friendship 171 rejected");
    CHECK(features::villager(payload, kVersion201, 0, entry) && entry.friendship == 170,
          "friendship stored");
    payload[0x11] = 0x2C;  // 300
    payload[0x12] = 0x01;
    CHECK(features::villager(payload, kVersion201, 0, entry) && entry.friendship == 300,
          "friendship above the cap read");
    CHECK(features::set_friendship(payload, kVersion201, 0, 300, error), "friendship 300 kept");
    CHECK(!features::set_friendship(payload, kVersion201, 0, 301, error), "friendship 301 rejected");
    // Lowered below 170, a loaded 300 can come back only through the ceiling.
    CHECK(features::set_friendship(payload, kVersion201, 0, 100, error), "friendship lowered");
    CHECK(!features::set_friendship(payload, kVersion201, 0, 300, error), "no ceiling: 300 rejected");
    CHECK(features::set_friendship(payload, kVersion201, 0, 300, error, 300), "ceiling: 300 back");
    CHECK(!features::set_friendship(payload, kVersion201, 0, 301, error, 300), "ceiling: 301 rejected");

    CHECK(features::set_name_conversation_finished(payload, kVersion201, 0, true, error),
          "conversation set");
    CHECK(features::villager(payload, kVersion201, 0, entry) && entry.name_conversation_finished,
          "conversation read");
    CHECK(payload[0xC4] == 1, "conversation byte");
    CHECK(features::set_name_conversation_finished(payload, kVersion201, 0, false, error),
          "conversation clear");
    CHECK(payload[0xC4] == 0, "conversation cleared");

    // Home record fields.
    const size_t home = features::kVillagerHomeOffset + 2 * features::kVillagerHomeSize;
    payload[home] = 1;
    payload[home + 1] = 0x34;
    payload[home + 2] = 0x12;
    payload[home + 3] = 7;
    payload[home + 6] = 0xFE;
    payload[home + 7] = 0xFF;  // -2
    payload[home + 8] = 3;
    payload[home + 10] = 0xFF;
    payload[home + 11] = 0xFF;  // -1
    CHECK(features::villager(payload, kVersion201, 2, entry), "villager 2 readable");
    CHECK(entry.home.type == 1 && entry.home.unique_id == 0x1234 && entry.home.stage_id == 7,
          "home ids");
    CHECK(entry.home.block_x == -2 && entry.home.block_y == 3 && entry.home.block_z == -1,
          "home blocks");
}

void test_villagers_real() {
    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real villager test\n");
        return;
    }
    const std::vector<int> ids = features::villager_ids(save.payload(), kVersion201);
    CHECK(!ids.empty(), "real save has villagers");
    CHECK(features::villager_non_empty(save.payload(), kVersion201) ==
              static_cast<int>(ids.size()),
          "villager count matches the list");
    for (int id : ids) {
        Villager entry;
        CHECK(features::villager(save.payload(), kVersion201, id, entry) && !entry.is_empty,
              "listed villager is not empty");
    }

    const int id = ids.front();
    Villager entry;
    CHECK(features::villager(save.payload(), kVersion201, id, entry), "first villager readable");
    const size_t offset = static_cast<size_t>(id) * features::kVillagerSize;
    std::string error;

    std::vector<uint8_t> base = save.payload();
    const uint16_t next = static_cast<uint16_t>(entry.friendship == 0 ? 7 : entry.friendship);
    CHECK(features::set_friendship(save.payload(), kVersion201, id, next, error),
          "real friendship set");
    CHECK(all_within(diff(base, save.payload()), {offset + 0x11, offset + 0x12}),
          "friendship changes only its two bytes");
    CHECK(features::villager(save.payload(), kVersion201, id, entry) && entry.friendship == next,
          "real friendship read back");

    base = save.payload();
    const bool previous = entry.name_conversation_finished;
    CHECK(features::set_name_conversation_finished(save.payload(), kVersion201, id, !previous, error),
          "real conversation toggle");
    CHECK(all_within(diff(base, save.payload()), {offset + 0xC4}),
          "conversation changes only its byte");
    CHECK(features::set_name_conversation_finished(save.payload(), kVersion201, id, previous, error),
          "real conversation restore");
    CHECK(save.payload() == base, "conversation restored");

    base = save.payload();
    CHECK(features::set_friendship(save.payload(), kVersion201, id, 170, error), "real 170");
    CHECK(!features::set_friendship(save.payload(), kVersion201, id, 171, error), "real 171 rejected");
}

// ---------- Abilities ----------

void test_skills() {
    std::vector<uint8_t> payload = empty_payload();
    std::string error;
    uint8_t slot = 0xFF;

    CHECK(!features::is_skill_learned(payload, kVersion201, 1), "skill 1 not learned");
    CHECK(!features::skill_learned(payload, kVersion201, 1), "skill 1 raw not learned");
    CHECK(!features::learn_skill(payload, kVersion201, 7, error), "skill 7 rejected");
    CHECK(!features::learn_skill(payload, kVersion201, 0, error), "skill 0 rejected");
    CHECK(!features::learn_skill(payload, kVersion201, 64, error), "skill 64 rejected");

    CHECK(features::learn_skill(payload, kVersion201, 3, error), "learn skill 3");
    CHECK(features::is_skill_learned(payload, kVersion201, 3), "skill 3 learned");
    CHECK(features::skill_learned(payload, kVersion201, 3), "skill 3 raw learned");
    CHECK(features::skill_slot(payload, kVersion201, 0, slot) && slot == 3,
          "skill 3 placed in the first empty slot");
    const std::vector<uint8_t> after_three = payload;

    CHECK(features::learn_skill(payload, kVersion201, 3, error), "relearn skill 3 is a no-op");
    CHECK(payload == after_three, "relearn skill 3 changes nothing");

    // Surf (10) needs its permission flag but cannot go in the wheel.
    CHECK(features::learn_skill(payload, kVersion201, 10, error), "learn Surf");
    CHECK(features::is_skill_learned(payload, kVersion201, 10), "Surf learned with permission");
    CHECK((payload[features::kFunctionFlagsOffset + 7] & 1) != 0, "Surf permission flag");
    CHECK(features::skill_slot(payload, kVersion201, 1, slot) && slot == 0,
          "Surf not placed in the wheel");

    // Glide (11) also needs its flag, and is not a wheel move either.
    CHECK(features::learn_skill(payload, kVersion201, 11, error), "learn Glide");
    CHECK(features::is_skill_learned(payload, kVersion201, 11), "Glide learned");
    CHECK((payload[features::kFunctionFlagsOffset + 7] & 2) != 0, "Glide permission flag");

    // A raw learned bit outside the public range is not "learned".
    set_skill_bit(payload, 20);
    CHECK(!features::is_skill_learned(payload, kVersion201, 20), "private skill not learned");
    CHECK(features::skill_learned(payload, kVersion201, 20), "private skill raw bit");
    CHECK(!features::skill_learned(payload, kVersion201, 64), "skill slot 64 rejected");

    CHECK(features::learn_skill(payload, kVersion201, 1, error), "learn skill 1");
    CHECK(payload[features::kPlayerAbilitiesOffset + features::kSkillCount * features::kSkillSize +
                  1] == 1,
          "skill 1 in the next wheel slot");
}

void test_skill_wheel() {
    std::vector<uint8_t> payload = empty_payload();
    std::string error;
    const std::vector<uint8_t> learned{1, 2, 3, 4, 5, 6, 12, 13};
    for (uint8_t index : learned)
        CHECK(features::learn_skill(payload, kVersion201, index, error), "learn wheel skill");
    uint8_t slot = 0;
    for (size_t i = 0; i < learned.size(); ++i) {
        CHECK(features::skill_slot(payload, kVersion201, static_cast<int>(i), slot) &&
                  slot == learned[i],
              "wheel filled in order");
    }

    // Moving a move that is already in the wheel swaps the two slots.
    CHECK(features::set_skill_slot(payload, kVersion201, 0, 6, error), "swap wheel slots");
    CHECK(features::skill_slot(payload, kVersion201, 0, slot) && slot == 6, "slot 0 holds 6");
    CHECK(features::skill_slot(payload, kVersion201, 5, slot) && slot == 1, "slot 5 holds 1");

    // Emptying a slot leaves the other slot as it was.
    CHECK(features::set_skill_slot(payload, kVersion201, 0, 0, error), "clear slot 0");
    CHECK(features::skill_slot(payload, kVersion201, 0, slot) && slot == 0, "slot 0 empty");
    CHECK(features::skill_slot(payload, kVersion201, 5, slot) && slot == 1, "slot 5 keeps 1");

    // Only learned wheel moves are accepted.
    CHECK(!features::set_skill_slot(payload, kVersion201, 0, 10, error), "Surf cannot be in wheel");
    CHECK(!features::set_skill_slot(payload, kVersion201, 0, 9, error), "unknown move rejected");
    CHECK(!features::set_skill_slot(payload, kVersion201, 8, 1, error), "slot 8 rejected");

    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real wheel test\n");
        return;
    }
    const std::vector<uint8_t> base = save.payload();
    CHECK(features::skill_slot(save.payload(), kVersion201, 7, slot) && slot == 0,
          "real wheel slot 7 empty");
    CHECK(features::skill_slot(save.payload(), kVersion201, 5, slot) && slot == 6,
          "real wheel slot 5 holds 6");
    CHECK(features::set_skill_slot(save.payload(), kVersion201, 7, 6, error), "real swap");
    CHECK(features::skill_slot(save.payload(), kVersion201, 7, slot) && slot == 6, "real slot 7");
    CHECK(features::skill_slot(save.payload(), kVersion201, 5, slot) && slot == 0, "real slot 5");
    CHECK(features::set_skill_slot(save.payload(), kVersion201, 5, 6, error), "real swap back");
    CHECK(save.payload() == base, "real wheel restored");
    CHECK(!features::set_skill_slot(save.payload(), kVersion201, 0, 10, error),
          "real Surf rejected in the wheel");
}

void test_reactions() {
    std::vector<uint8_t> payload = empty_payload();
    std::string error;
    const std::vector<bool> public_names = reaction_public_table();
    uint8_t slot = 0xFF;

    CHECK(!features::learn_reaction(payload, kVersion201, 46, public_names, error),
          "reaction without a name rejected");
    CHECK(features::learn_reaction(payload, kVersion201, 6, public_names, error), "learn reaction 6");
    std::vector<bool> wide_public(255, true);
    CHECK(!features::learn_reaction(payload, kVersion201, 101, wide_public, error),
          "2.0.1 rejects reaction 101");
    CHECK(!features::learn_reaction(payload, kVersion201, 128, wide_public, error),
          "2.0.1 rejects reaction past its array");
    CHECK(!features::set_reaction_slot(payload, kVersion201, 0, 128, wide_public, error),
          "2.0.1 rejects slot write past its array");
    CHECK(features::reaction_learned(payload, kVersion201, 6), "reaction 6 learned");
    CHECK(features::reaction_slot(payload, kVersion201, 0, slot) && slot == 6,
          "reaction 6 placed");
    CHECK(features::learn_reaction(payload, kVersion201, 7, public_names, error), "learn reaction 7");
    CHECK(features::reaction_slot(payload, kVersion201, 1, slot) && slot == 7,
          "reaction 7 placed");

    const std::vector<uint8_t> after = payload;
    CHECK(features::learn_reaction(payload, kVersion201, 6, public_names, error),
          "relearning a placed reaction is a no-op");
    CHECK(payload == after, "relearning changes nothing");

    // The swap moves both saved bytes of the slot.
    const size_t wheel = features::kPlayerAbilitiesOffset + features::kSkillCount * features::kSkillSize +
                         features::kSkillWheelCount + features::kReactionCount;
    payload[wheel + 1] = 9;
    payload[wheel + 3] = 8;
    CHECK(features::set_reaction_slot(payload, kVersion201, 0, 7, public_names, error), "swap 0<->1");
    CHECK(features::reaction_slot(payload, kVersion201, 0, slot) && slot == 7, "slot 0 holds 7");
    CHECK(features::reaction_slot(payload, kVersion201, 1, slot) && slot == 6, "slot 1 holds 6");
    CHECK(payload[wheel + 1] == 8 && payload[wheel + 3] == 9, "both bytes swapped");

    CHECK(features::set_reaction_slot(payload, kVersion201, 0, 0, public_names, error), "clear");
    CHECK(features::reaction_slot(payload, kVersion201, 0, slot) && slot == 0, "slot 0 empty");
    CHECK(payload[wheel + 1] == 0, "second byte cleared");
    CHECK(!features::set_reaction_slot(payload, kVersion201, 0, 46, public_names, error),
          "unlisted reaction rejected");
    CHECK(!features::set_reaction_slot(payload, kVersion201, 0, 16, public_names, error),
          "unlearned reaction rejected");

    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real reaction test\n");
        return;
    }
    const std::vector<uint8_t> base = save.payload();
    CHECK(features::reaction_slot(save.payload(), kVersion201, 0, slot) && slot == 6,
          "real slot 0 holds 6");
    CHECK(features::set_reaction_slot(save.payload(), kVersion201, 0, 7, public_names, error),
          "real reaction swap");
    CHECK(features::reaction_slot(save.payload(), kVersion201, 0, slot) && slot == 7, "real slot 0");
    CHECK(features::reaction_slot(save.payload(), kVersion201, 1, slot) && slot == 6, "real slot 1");
    CHECK(features::set_reaction_slot(save.payload(), kVersion201, 0, 6, public_names, error),
          "real reaction swap back");
    CHECK(save.payload() == base, "real reaction wheel restored");
    CHECK(features::reaction_learned(save.payload(), kVersion201, 93), "real reaction 93 learned");
    CHECK(features::learn_reaction(save.payload(), kVersion201, 16, public_names, error),
          "real learn reaction 16");
    CHECK(features::reaction_slot(save.payload(), kVersion201, 10, slot) && slot == 16,
          "reaction 16 placed in the first empty slot");
}

void test_unlocks() {
    std::string error;

    {
        std::vector<uint8_t> payload = empty_payload();
        CHECK(!features::dive_unlocked(payload, kVersion201), "dive locked");
        CHECK(!features::unlock_dive(payload, kVersion201, error), "dive needs Surf");
        CHECK(!features::dive_unlocked(payload, kVersion201), "dive still locked");
        CHECK(features::learn_skill(payload, kVersion201, 10, error), "learn Surf");
        CHECK(features::unlock_dive(payload, kVersion201, error), "unlock dive");
        CHECK(features::dive_unlocked(payload, kVersion201), "dive unlocked");
    }
    {
        std::vector<uint8_t> payload = empty_payload();
        CHECK(!features::liquid_absorption_unlocked(payload, kVersion201), "absorption locked");
        CHECK(!features::unlock_liquid_absorption(payload, kVersion201, error),
              "absorption needs Water Gun");
        CHECK(features::learn_skill(payload, kVersion201, 3, error), "learn Water Gun");
        CHECK(features::unlock_liquid_absorption(payload, kVersion201, error), "unlock absorption");
        CHECK(features::liquid_absorption_unlocked(payload, kVersion201), "absorption unlocked");
    }
    {
        std::vector<uint8_t> payload = empty_payload();
        CHECK(!features::can_unlock_food_boost(payload, kVersion201, 1), "boost 1 needs the move");
        CHECK(!features::unlock_food_boost(payload, kVersion201, 1, error), "boost 1 rejected");
        CHECK(!features::unlock_food_boost(payload, kVersion201, 2, error),
              "move without a boost rejected");
        CHECK(features::learn_skill(payload, kVersion201, 1, error), "learn move 1");
        CHECK(features::can_unlock_food_boost(payload, kVersion201, 1), "boost 1 available");
        CHECK(features::unlock_food_boost(payload, kVersion201, 1, error), "unlock boost 1");
        CHECK(features::food_boost_unlocked(payload, kVersion201, 1), "boost 1 unlocked");
        CHECK((payload[features::kFunctionFlagsOffset + 8] & 128) != 0, "boost 1 flag");

        CHECK(features::learn_skill(payload, kVersion201, 5, error), "learn move 5");
        CHECK(features::unlock_food_boost(payload, kVersion201, 5, error), "unlock boost 5");
        CHECK((payload[features::kFunctionFlagsOffset + 9] & 1) != 0, "boost 5 flag");

        CHECK(features::learn_skill(payload, kVersion201, 3, error), "learn move 3");
        CHECK(features::unlock_food_boost(payload, kVersion201, 3, error), "unlock boost 3");
        CHECK((payload[features::kFunctionFlagsOffset + 9] & 2) != 0, "boost 3 flag");

        CHECK(features::learn_skill(payload, kVersion201, 4, error), "learn move 4");
        CHECK(features::can_unlock_food_boost(payload, kVersion201, 4), "boost 4 available");
        CHECK(features::unlock_food_boost(payload, kVersion201, 4, error), "unlock boost 4");
        CHECK(features::rock_smash_food_unlocked(payload, kVersion201), "rock smash food");
        CHECK((payload[features::kFunctionFlagsOffset + 9] & 4) != 0, "food availability flag");
        CHECK((payload[features::kFunctionFlagsOffset + 15] & 32) != 0, "extra effect flag");
        CHECK(features::food_boost_unlocked(payload, kVersion201, 4), "boost 4 unlocked");
    }
    {
        std::vector<uint8_t> payload = empty_payload();
        CHECK(features::learn_skill(payload, kVersion201, 10, error), "learn Surf again");
        CHECK(!features::can_unlock_food_boost(payload, kVersion201, 10), "boost 10 needs Dive");
        CHECK(!features::unlock_food_boost(payload, kVersion201, 10, error),
              "boost 10 rejected without Dive");
        CHECK(features::unlock_dive(payload, kVersion201, error), "unlock Dive");
        CHECK(features::can_unlock_food_boost(payload, kVersion201, 10), "boost 10 available");
        CHECK(features::unlock_food_boost(payload, kVersion201, 10, error), "unlock boost 10");
        CHECK(features::food_boost_unlocked(payload, kVersion201, 10), "boost 10 unlocked");
        CHECK((payload[features::kFunctionFlagsOffset + 19] & 2) != 0, "boost 10 flag");
    }
    {
        std::vector<uint8_t> payload = empty_payload();
        CHECK(!features::can_unlock_food_boost(payload, kVersion201, 9), "boost table bound");
        CHECK(!features::unlock_food_boost(payload, kVersion201, 0, error), "boost 0 rejected");
    }

    TestDir dir;
    SaveFile save;
    if (load_real(save, dir)) {
        CHECK(features::is_skill_learned(save.payload(), kVersion201, 1), "real skill 1 learned");
        CHECK(features::food_boost_unlocked(save.payload(), kVersion201, 1), "real boost 1");
        CHECK(features::dive_unlocked(save.payload(), kVersion201), "real Dive");
        CHECK(features::liquid_absorption_unlocked(save.payload(), kVersion201), "real absorption");
    }
}

// ---------- Catalogue ----------

void test_catalogue() {
    const std::vector<uint16_t> cooking = cooking_table();
    std::vector<uint8_t> payload = empty_payload();
    std::string error;

    // Pokedex: full mask 3, partial (seen) mask 8.
    CHECK(features::catalogue_state(payload, kVersion201, CatalogueType::Pokedex, 1, cooking) == 0,
          "dex 1 locked");
    CHECK(features::catalogue_can_unlock(payload, kVersion201, CatalogueType::Pokedex, 1, true,
                                         cooking),
          "dex 1 can be seen");
    CHECK(features::catalogue_unlock_one(payload, kVersion201, CatalogueType::Pokedex, 1, true,
                                         cooking, error),
          "dex 1 seen");
    CHECK(features::catalogue_state(payload, kVersion201, CatalogueType::Pokedex, 1, cooking) == 1,
          "dex 1 seen state");
    CHECK(payload[features::kPokedexOffset + 1] == 8, "dex partial mask");
    CHECK(features::catalogue_unlock_one(payload, kVersion201, CatalogueType::Pokedex, 1, false,
                                         cooking, error),
          "dex 1 registered");
    CHECK(features::catalogue_state(payload, kVersion201, CatalogueType::Pokedex, 1, cooking) == 2,
          "dex 1 registered state");
    CHECK(payload[features::kPokedexOffset + 1] == 11, "dex full mask keeps the seen bit");
    const std::vector<uint8_t> dex_done = payload;
    CHECK(features::catalogue_unlock_one(payload, kVersion201, CatalogueType::Pokedex, 1, false,
                                         cooking, error),
          "already registered is a no-op");
    CHECK(payload == dex_done, "no-op leaves the payload");
    CHECK(!features::catalogue_can_unlock(payload, kVersion201, CatalogueType::Pokedex, 1, true,
                                          cooking),
          "seen cannot be repeated");

    // Habitats: full mask 3, partial (discovered) mask 1.
    CHECK(features::catalogue_unlock_one(payload, kVersion201, CatalogueType::Habitats, 2, true,
                                         cooking, error),
          "habitat 2 discovered");
    CHECK(payload[features::kHabitatOffset + 2 * features::kHabitatStride] == 1,
          "habitat partial mask");
    CHECK(features::catalogue_unlock_one(payload, kVersion201, CatalogueType::Habitats, 2, false,
                                         cooking, error),
          "habitat 2 built");
    CHECK(payload[features::kHabitatOffset + 2 * features::kHabitatStride] == 3,
          "habitat full mask");

    // Crafting: learned order = max existing + 1, and the learned bit.
    std::vector<uint8_t> craft = empty_payload();
    const size_t recipe = features::kRecipeOffset + 5 * features::kRecipeStride;
    craft[recipe + 2] = 10;
    craft[recipe + 4] = 2;
    CHECK(features::catalogue_state(craft, kVersion201, CatalogueType::Crafting, 5, cooking) == 2,
          "recipe 5 learned");
    CHECK(features::catalogue_state(craft, kVersion201, CatalogueType::Crafting, 6, cooking) == 0,
          "recipe 6 locked");
    CHECK(features::catalogue_unlock_one(craft, kVersion201, CatalogueType::Crafting, 6, false,
                                         cooking, error),
          "learn recipe 6");
    CHECK(recipe_order(craft, 6) == 11, "recipe order increments");
    CHECK((craft[features::kRecipeOffset + 6 * features::kRecipeStride + 4] & 2) != 0,
          "recipe learned bit");
    CHECK(features::catalogue_state(craft, kVersion201, CatalogueType::Crafting, 6, cooking) == 2,
          "recipe 6 learned state");
    CHECK(features::catalogue_unlock_one(craft, kVersion201, CatalogueType::Crafting, 3, true,
                                         cooking, error),
          "partial is ignored for crafting");
    CHECK(features::catalogue_state(craft, kVersion201, CatalogueType::Crafting, 3, cooking) == 0,
          "crafting partial does not unlock");

    // Cooking: only the first variant gets its bit.
    std::vector<uint8_t> cook = empty_payload();
    CHECK(features::catalogue_state(cook, kVersion201, CatalogueType::Cooking, 26, cooking) == 0,
          "cooking 26 unknown");
    CHECK(features::catalogue_unlock_one(cook, kVersion201, CatalogueType::Cooking, 26, false,
                                         cooking, error),
          "cooking 26 known");
    CHECK(features::catalogue_state(cook, kVersion201, CatalogueType::Cooking, 26, cooking) == 2,
          "cooking 26 known state");
    CHECK((cook[features::kCookingOffset + 5] & 1) != 0, "first variant set");
    CHECK((cook[features::kCookingOffset + 25] & 1) == 0, "other variant untouched");
    CHECK(!features::catalogue_unlock_one(cook, kVersion201, CatalogueType::Cooking, 23, false,
                                          cooking, error),
          "item without cooking variants rejected");
    CHECK(features::catalogue_state(cook, kVersion201, CatalogueType::Cooking, 22, cooking) == 0,
          "cooking 22 unknown");
    CHECK(features::catalogue_unlock_one(cook, kVersion201, CatalogueType::Cooking, 22, false,
                                         cooking, error),
          "cooking 22 known");
    CHECK(cook[features::kCookingOffset + 1] == 1, "single variant set");

    // Bulk unlock and unlock_all, including the order overflow guard.
    std::vector<int> dex_ids{10, 11, 12};
    CHECK(features::catalogue_unlock_all(payload, kVersion201, CatalogueType::Pokedex, dex_ids,
                                         cooking, error),
          "unlock all dex ids");
    for (int id : dex_ids)
        CHECK(features::catalogue_state(payload, kVersion201, CatalogueType::Pokedex, id,
                                        cooking) == 2,
              "unlock all registered the id");
    CHECK(features::catalogue_unlock_all(payload, kVersion201, CatalogueType::Pokedex, dex_ids,
                                         cooking, error),
          "unlock all with nothing pending");
    CHECK(!features::catalogue_unlock(payload, kVersion201, CatalogueType::Pokedex, {1, 1024}, false,
                                      cooking, error),
          "id past the table rejected");
    CHECK(!features::catalogue_unlock(payload, kVersion201, CatalogueType::Habitats, {-1}, false,
                                      cooking, error),
          "negative id rejected");

    std::vector<uint8_t> overflow = empty_payload();
    overflow[features::kRecipeOffset + 2] = 0xFF;
    overflow[features::kRecipeOffset + 3] = 0xFF;  // order 65535
    CHECK(!features::catalogue_unlock_one(overflow, kVersion201, CatalogueType::Crafting, 2, false,
                                          cooking, error),
          "order overflow rejected");
    CHECK(features::catalogue_state(overflow, kVersion201, CatalogueType::Crafting, 2, cooking) == 0,
          "overflow leaves the recipe locked");

    // Real save counts and one edit per table.
    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real catalogue test\n");
        return;
    }
    int dex_full = 0, dex_seen = 0, habitats_built = 0, habitats_seen = 0;
    for (int i = 1; i < features::kPokedexCount; ++i) {
        const int state = features::catalogue_state(save.payload(), kVersion201,
                                                    CatalogueType::Pokedex, i, cooking);
        if (state == 2) ++dex_full;
        else if (state == 1) ++dex_seen;
    }
    for (int i = 1; i < features::kHabitatCount; ++i) {
        const int state = features::catalogue_state(save.payload(), kVersion201,
                                                    CatalogueType::Habitats, i, cooking);
        if (state == 2) ++habitats_built;
        else if (state == 1) ++habitats_seen;
    }
    CHECK(dex_full == 119 && dex_seen == 38, "real Pokedex states");
    CHECK(habitats_built == 80 && habitats_seen == 29, "real habitat states");
    CHECK(max_recipe_order(save.payload()) == 117, "real recipe order");
    int learned = 0;
    for (int i = 0; i < features::kRecipeCount; ++i) {
        if (features::catalogue_state(save.payload(), kVersion201, CatalogueType::Crafting, i,
                                      cooking) == 2)
            ++learned;
    }
    CHECK(learned == 117, "real learned recipes");
    CHECK(features::catalogue_state(save.payload(), kVersion201, CatalogueType::Cooking, 22,
                                    cooking) == 2,
          "real cooking 22 known");
    CHECK(features::catalogue_state(save.payload(), kVersion201, CatalogueType::Cooking, 26,
                                    cooking) == 0,
          "real cooking 26 unknown");

    const std::vector<uint8_t> base = save.payload();
    CHECK(features::catalogue_unlock_one(save.payload(), kVersion201, CatalogueType::Cooking, 26,
                                         false, cooking, error),
          "real cooking 26 unlock");
    CHECK(all_within(diff(base, save.payload()), {features::kCookingOffset + 5}),
          "only the cooking variant changes");
    CHECK(features::catalogue_unlock_one(save.payload(), kVersion201, CatalogueType::Crafting, 1,
                                         false, cooking, error),
          "real recipe 1 unlock");
    CHECK(max_recipe_order(save.payload()) == 118, "real recipe order increments");
    CHECK(features::catalogue_state(save.payload(), kVersion201, CatalogueType::Crafting, 1,
                                    cooking) == 2,
          "real recipe 1 learned");
}

// ---------- Item paint ----------

void test_paint() {
    const std::vector<uint8_t> flags = paint_flags_table();
    std::vector<uint8_t> payload = empty_payload();
    std::string error;

    // Ported from PokoHex.Tests ItemPaintTests.PreserveFlagsAndValidatePaint.
    ItemSlot item;
    item.set_raw(0x80000000u | 1510u);
    item.bytes[4] = 1;
    CHECK(features::paint_item(payload, kVersion201, item, flags[1510], ItemPaint{1, 2, 18, 100},
                               error),
          "paint item 1510");
    CHECK(features::decode_paint(item.raw()) == (ItemPaint{0, 2, 18, 100}),
          "pattern hides color 1");
    CHECK((item.raw() & 0x80000000u) == 0x80000000u, "unknown high bit preserved");
    CHECK(payload[features::kObtainedOffset + 1510] == 0x43, "new item marked as collected");

    const uint32_t before = item.raw();
    CHECK(!features::paint_item(payload, kVersion201, item, flags[1510], ItemPaint{3, 4, 19, 0},
                                error),
          "color 19 rejected");
    CHECK(item.raw() == before, "rejected paint leaves the raw value");
    CHECK(features::paint_item(payload, kVersion201, item, flags[1510], ItemPaint{1, 2, 18, 0},
                               error),
          "plain colors accepted");
    CHECK(features::decode_paint(item.raw()) == (ItemPaint{1, 2, 18, 0}), "colors read back");

    // Ported from ItemTests.PreserveVariantAndClearSlot's paint part.
    item.set_item(2340, 60);
    CHECK(item.raw() == 2340, "slot cleared to item 2340");
    CHECK(!features::paint_item(payload, kVersion201, item, flags[2340], ItemPaint{1, 0, 0, 0},
                                error),
          "item without a paint table cannot be painted");
    CHECK(item.raw() == 2340, "raw value kept");

    // Ported from ItemTests.PreserveVariantAndClearSlot: the same item keeps its
    // variant bits, a different id clears the slot.
    ItemSlot variant;
    variant.set_raw(0x80000194u);  // item 404 plus bit 31
    variant.bytes[4] = 2;
    variant.set_item(404, 255);
    CHECK(variant.raw() == 0x80000194u, "same item keeps the variant bits");
    CHECK(variant.count() == 255, "same item keeps the count");
    variant.set_item(1419, 1);
    CHECK(variant.raw() == 1419u, "different item clears the variant");
    variant.set_item(1419, 0);
    CHECK(variant.raw() == 0u && variant.count() == 0, "zero count clears the slot");

    // Pattern encoding boundaries.
    CHECK(!features::paint_item(payload, kVersion201, item, flags[2340],
                                ItemPaint{0, 0, 0, 100}, error),
          "item without colours cannot be painted");
    ItemSlot paintable;
    paintable.set_item(1510, 1);
    CHECK(!features::paint_item(payload, kVersion201, paintable, flags[1510],
                                ItemPaint{0, 1, 2, 101}, error),
          "pattern 101 rejected");
    CHECK(features::paint_item(payload, kVersion201, paintable, flags[1510],
                               ItemPaint{0, 1, 2, 100}, error),
          "pattern 100 accepted");
    CHECK(features::decode_paint(paintable.raw()).pattern == 100, "pattern 100 read back");

    // Item without pattern support.
    ItemSlot plain;
    plain.set_item(616, 1);
    CHECK(!features::paint_item(payload, kVersion201, plain, flags[616], ItemPaint{0, 0, 0, 1},
                                error),
          "pattern rejected when the table has none");
    CHECK(!features::paint_item(payload, kVersion201, plain, flags[616], ItemPaint{19, 0, 0, 0},
                                error),
          "colour 19 rejected");
    CHECK(features::paint_item(payload, kVersion201, plain, flags[616], ItemPaint{18, 18, 18, 0}, error),
          "two colours of item 616 painted");
    CHECK(features::decode_paint(plain.raw()) == (ItemPaint{18, 18, 0, 0}),
          "only the colours the item supports are stored");

    ItemSlot single;
    single.set_item(679, 1);
    CHECK(features::paint_item(payload, kVersion201, single, flags[679],
                               ItemPaint{1, 2, 0, 0}, error),
          "single-colour item painted");
    CHECK(features::decode_paint(single.raw()) == (ItemPaint{1, 0, 0, 0}),
          "second colour ignored for one-colour items");

    ItemSlot empty;
    CHECK(!features::paint_item(payload, kVersion201, empty, 7, ItemPaint{1, 0, 0, 0}, error),
          "empty slot cannot be painted");

    // Real save: slot 17 (item 1391, three colours and a pattern) keeps its
    // collection byte when it is already collected.
    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real paint test\n");
        return;
    }
    ItemSlot& slot = save.item(17);
    CHECK(slot.item_id() == 1391, "real slot 17 item");
    CHECK(features::decode_paint(slot.raw()) == ItemPaint{}, "real slot 17 unpainted");
    const uint8_t collected = save.payload()[features::kObtainedOffset + 1391];
    CHECK(collected == 0x43, "real item already collected");
    CHECK(features::paint_item(save.payload(), kVersion201, slot, flags[1391],
                               ItemPaint{1, 2, 18, 0}, error),
          "real paint");
    CHECK(features::decode_paint(slot.raw()) == (ItemPaint{1, 2, 18, 0}), "real paint read back");
    CHECK(save.payload()[features::kObtainedOffset + 1391] == collected,
          "collection byte untouched");
}

// ---------- Photos ----------

void test_photos() {
    std::vector<uint8_t> payload = empty_payload();
    bool value = true;
    CHECK(!features::photo_completed(payload, kVersion201, 0, value), "photo 0 rejected");
    CHECK(!features::photo_completed(payload, kVersion201, 128, value), "photo 128 rejected");
    CHECK(features::photo_completed(payload, kVersion201, 5, value) && !value, "photo 5 pending");
    payload[features::kPhotoHistoryOffset + 5] |= 1;
    CHECK(features::photo_completed(payload, kVersion201, 5, value) && value, "photo 5 completed");

    CHECK(features::photo_style_unlocked(payload, kVersion201, 0, false, value) && value,
          "frame 0 always unlocked");
    CHECK(features::photo_style_unlocked(payload, kVersion201, 0, true, value) && value,
          "filter 0 always unlocked");
    CHECK(features::photo_style_unlocked(payload, kVersion201, 3, false, value) && !value,
          "frame 3 locked");
    payload[features::kPhotoStyleOffset + 3] |= 1;
    CHECK(features::photo_style_unlocked(payload, kVersion201, 3, false, value) && value,
          "frame 3 unlocked");
    CHECK(features::photo_style_unlocked(payload, kVersion201, 3, true, value) && !value,
          "filters are a separate table");
    payload[features::kPhotoStyleOffset + features::kPhotoFrameCount + 3] |= 1;
    CHECK(features::photo_style_unlocked(payload, kVersion201, 3, true, value) && value,
          "filter 3 unlocked");
    CHECK(!features::photo_style_unlocked(payload, kVersion201, 64, false, value),
          "frame 64 rejected");
    CHECK(!features::photo_style_unlocked(payload, kVersion201, 16, true, value),
          "filter 16 rejected");

    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping real photo test\n");
        return;
    }
    int photos = 0;
    for (int i = 1; i < features::kPhotoHistorySize; ++i) {
        if (features::photo_completed(save.payload(), kVersion201, i, value) && value) ++photos;
    }
    CHECK(photos == 4, "real completed photos");
    CHECK(features::photo_completed(save.payload(), kVersion201, 3, value) && value,
          "real photo 3");
    CHECK(features::photo_completed(save.payload(), kVersion201, 2, value) && !value,
          "real photo 2 pending");
    CHECK(features::photo_style_unlocked(save.payload(), kVersion201, 24, false, value) && value,
          "real frame 24");
    CHECK(features::photo_style_unlocked(save.payload(), kVersion201, 25, false, value) && !value,
          "real frame 25 locked");
    CHECK(features::photo_style_unlocked(save.payload(), kVersion201, 8, true, value) && value,
          "real filter 8");
    CHECK(features::photo_style_unlocked(save.payload(), kVersion201, 9, true, value) && !value,
          "real filter 9 locked");
}

// ---------- Save / reload ----------

void test_roundtrip() {
    TestDir dir;
    SaveFile save;
    if (!load_real(save, dir)) {
        std::printf("test-save not present, skipping round-trip test\n");
        return;
    }
    const std::vector<uint16_t> cooking = cooking_table();
    const std::vector<bool> public_names = reaction_public_table();
    const std::vector<uint8_t> flags = paint_flags_table();
    std::string error;

    const std::vector<int> ids = features::villager_ids(save.payload(), kVersion201);
    CHECK(!ids.empty(), "round trip has a villager");
    const int villager = ids.front();
    CHECK(features::set_friendship(save.payload(), kVersion201, villager, 170, error), "friendship");
    CHECK(features::set_name_conversation_finished(save.payload(), kVersion201, villager, true, error),
          "conversation");

    bool value = false;
    CHECK(features::function_flag(save.payload(), kVersion201, 1, value) && !value, "flag 1 unset");
    CHECK(features::set_function_flag(save.payload(), kVersion201, 1, true, error), "flag 1 set");

    CHECK(features::learn_skill(save.payload(), kVersion201, 13, error), "learn Leviton");
    CHECK(features::learn_reaction(save.payload(), kVersion201, 16, public_names, error),
          "learn reaction 16");
    CHECK(features::catalogue_unlock_one(save.payload(), kVersion201, CatalogueType::Cooking, 26,
                                         false, cooking, error),
          "cooking 26");
    CHECK(features::paint_item(save.payload(), kVersion201, save.item(17), flags[1391],
                               ItemPaint{1, 2, 18, 0}, error),
          "paint slot 17");

    std::string backup;
    CHECK(save.save(dir.backups().string(), backup, error), "save round trip");
    CHECK(!backup.empty() && fs::exists(backup), "round trip backup");
    CHECK(save.warning().empty(), "round trip warning");

    SaveFile reloaded;
    CHECK(reloaded.load(dir.common().string(), error), "reload round trip");
    const std::vector<uint8_t>& payload = reloaded.payload();

    Villager entry;
    CHECK(features::villager(payload, kVersion201, villager, entry), "reloaded villager");
    CHECK(entry.friendship == 170, "reloaded friendship");
    CHECK(entry.name_conversation_finished, "reloaded conversation");
    CHECK(features::function_flag(payload, kVersion201, 1, value) && value, "reloaded flag 1");
    CHECK(features::is_skill_learned(payload, kVersion201, 13), "reloaded Leviton");
    uint8_t slot = 0;
    CHECK(features::skill_slot(payload, kVersion201, 7, slot) && slot == 13, "reloaded wheel slot");
    CHECK(features::reaction_learned(payload, kVersion201, 16), "reloaded reaction");
    CHECK(features::reaction_slot(payload, kVersion201, 10, slot) && slot == 16,
          "reloaded reaction slot");
    CHECK(features::catalogue_state(payload, kVersion201, CatalogueType::Cooking, 26, cooking) == 2,
          "reloaded cooking");
    CHECK(features::decode_paint(reloaded.item(17).raw()) == (ItemPaint{1, 2, 18, 0}),
          "reloaded paint");
    CHECK(payload[features::kObtainedOffset + 1391] == 0x43, "reloaded collection byte");
}

}  // namespace

void test_v300_synthetic() {
    // Doesn't need the (gitignored) real save: writes one sentinel per 3.0.0
    // structure and checks that every accessor reads that exact offset. This
    // still runs in CI, where testsave-v3 is absent.
    CHECK(features::features_set_version(0x02000258), "3.0.0 synthetic layout");
    std::vector<uint8_t> payload(0x47BAA5, 0);
    auto put32 = [&payload](size_t at, uint32_t value) {
        std::memcpy(payload.data() + at, &value, 4);
    };
    std::memcpy(payload.data() + 0x478A9A + 4 * 25, "matumow", 7);
    put32(0x477A35, 12345);
    put32(0x479AA2, 2340);
    payload[0x479AA2 + 4] = 5;
    payload[0x227DEA + (1 >> 3)] |= static_cast<uint8_t>(1u << (1 & 7));
    payload[0x40F911 + 1 * 8 + 4] |= 1;       // skill 1 learned
    payload[0x40F911 + 520 + 6] |= 1;         // reaction 6 learned
    payload[0x430048 + 12] = 3;               // habitat 1 complete
    payload[0x431848 + 1] = 3;                // pokedex 1 complete
    payload[0x406E9E + 2 * 6 + 4] = 2;        // recipe 2 learned
    payload[0x40D22B + 113] = 0x43;           // item 113 collected
    payload[0x4727A7 + 3] = 1;                // photo op 3 completed
    bool flag = false;
    CHECK(features::function_flag(payload, 0x02000258, 1, flag) && flag,
          "3.0.0 synthetic flags");
    CHECK(features::skill_learned(payload, 0x02000258, 1), "3.0.0 synthetic skill");
    CHECK(features::reaction_learned(payload, 0x02000258, 6), "3.0.0 synthetic reaction");
    CHECK(features::is_skill_learned(payload, 0x02000258, 1),
          "3.0.0 synthetic public skill");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Pokedex, 1, {}) == 2,
          "3.0.0 synthetic pokedex");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Habitats, 1, {}) == 2,
          "3.0.0 synthetic habitat");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Crafting, 2, {}) == 2,
          "3.0.0 synthetic recipe");
    CHECK(features::photo_completed(payload, 0x02000258, 3, flag) && flag,
          "3.0.0 synthetic photo");
    CHECK(features::features_set_version(0x0200017D), "back to the 2.0.1 layout");
}

void test_v300() {
    // Real 3.0.0 save copied from the console (testsave-v3). It pins the new
    // layout: 6.000 item ids, 255 reactions and every moved offset.
    const fs::path source = fs::path("testsave-v3") / "G00" / "CMNDAT.BIN";
    if (!fs::exists(source)) return;
    // 2.0.1 keeps the 4.600-id limit; loading it first also pins the switch of
    // the global feature layout when a second save is opened.
    const fs::path v2source = fs::path("test-save") / "G00" / "CMNDAT.BIN";
    if (fs::exists(v2source)) {
        TestDir v2dir;
        fs::copy_file(v2source, v2dir.common(), fs::copy_options::overwrite_existing);
        SaveFile v2;
        std::string v2error;
        CHECK(v2.load(v2dir.common().string(), v2error), "2.0.1 save loads before 3.0.0");
        CHECK(v2.item_limit() == 4600, "2.0.1 item limit");
        CHECK(v2.layout()->obtained_count == features::kObtainedCount,
              "2.0.1 obtained count matches the feature layout");
    }
    TestDir dir;
    fs::copy_file(source, dir.common(), fs::copy_options::overwrite_existing);
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "3.0.0 save loads");
    CHECK(save.layout() && save.layout()->version == 0x02000258, "3.0.0 layout");
    CHECK(save.layout() && save.layout()->obtained_count == 6000, "3.0.0 obtained count");
    CHECK(save.item_limit() == 6000, "3.0.0 item limit");
    CHECK(save.layout()->obtained_count == features::kObtainedCount,
          "3.0.0 obtained count matches the feature layout");
    CHECK(save.player_name() == "matumow", "3.0.0 player name");
    CHECK(save.life_coins() == 78550, "3.0.0 life coins");
    CHECK(save.item(0).item_id() == 2340 && save.item(0).count() == 8, "3.0.0 inventory");
    CHECK(features::features_version() == 0x02000258, "3.0.0 feature layout");

    const std::vector<uint8_t>& payload = save.payload();
    CHECK(features::villager_non_empty(payload, 0x02000258) > 0, "3.0.0 villagers");
    bool flag = false;
    CHECK(features::function_flag(payload, 0x02000258, 1, flag), "3.0.0 flags readable");
    CHECK(features::skill_learned(payload, 0x02000258, 1), "3.0.0 skill 1 learned");
    CHECK(features::reaction_learned(payload, 0x02000258, 6), "3.0.0 reaction 6 learned");
    std::vector<bool> wide_public(255, true);
    CHECK(features::is_reaction_public(117, wide_public), "3.0.0 reaction 117 public");
    CHECK(!features::is_reaction_public(255, wide_public), "3.0.0 rejects reaction 255");
    std::string reaction_error;
    CHECK(!features::learn_reaction(save.payload(), 0x02000258, 255, wide_public,
                                    reaction_error),
          "3.0.0 rejects learning 255");
    uint8_t slot = 0;
    CHECK(features::skill_slot(payload, 0x02000258, 0, slot) && slot == 3,
          "3.0.0 skill wheel");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Pokedex, 1, {}) >= 0,
          "3.0.0 pokedex readable");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Habitats, 1, {}) >= 0,
          "3.0.0 habitat readable");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Crafting, 1, {}) >= 0,
          "3.0.0 recipe readable");
    CHECK(features::catalogue_state(payload, 0x02000258, CatalogueType::Cooking, 1, {}) >= 0,
          "3.0.0 cooking readable");
    bool photo = false;
    CHECK(features::photo_completed(payload, 0x02000258, 3, photo) && photo,
          "3.0.0 photo 3 completed");
    CHECK(features::photo_completed(payload, 0x02000258, 21, photo) && !photo,
          "3.0.0 photo 21 not completed");
    features::Villager mismatch;
    CHECK(!features::villager(payload, features::kVersion201, 0, mismatch),
          "version mismatch refused");
    CHECK(features::features_set_version(features::kVersion201),
          "restore the 2.0.1 layout after the 3.0.0 test");
}

int main() {
    features::features_set_version(kVersion201);
    test_versions();
    test_function_flags();
    test_villagers_synthetic();
    test_villagers_real();
    test_skills();
    test_skill_wheel();
    test_reactions();
    test_unlocks();
    test_catalogue();
    test_paint();
    test_photos();
    test_roundtrip();
    test_v300_synthetic();
    test_v300();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d feature test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all features tests passed\n");
    return 0;
}
