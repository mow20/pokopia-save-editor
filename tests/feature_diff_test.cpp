// Host tests for the feature diff (src/feature_diff.cpp) against the real save
// in test-save/G00/CMNDAT.BIN, used as read-only fixture: every edit is made on
// an in-memory copy of the payload. Build with tests/run-feature-diff-tests.sh.

#include "feature_diff.hpp"

#include "features.hpp"
#include "game_data.hpp"
#include "i18n.hpp"
#include "save.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <unistd.h>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
// Checks run per part: the synthetic suite always runs, the real one only when
// the private save is present (and a present but unreadable file fails).
int g_synthetic_checks = 0;
int g_real_checks = 0;
bool g_synthetic = true;

#define CHECK(condition, message)                                          \
    do {                                                                   \
        if (g_synthetic) ++g_synthetic_checks;                             \
        else ++g_real_checks;                                              \
        if (!(condition)) {                                                \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

constexpr uint32_t kVersion201 = 0x0200017D;
constexpr uint32_t kVersion104 = 0x02000046;
constexpr int kSurfFlag = 7 * 8;  // byte 7, bit 0

using features::CatalogueType;

struct TestDir {
    fs::path root;
    TestDir() {
        root = fs::temp_directory_path() / ("pokoedit-feature-diff-" + std::to_string(getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "G00");
    }
    ~TestDir() { fs::remove_all(root); }
    fs::path common() const { return root / "G00" / "CMNDAT.BIN"; }
};

std::vector<std::string> read_lines(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),
                                     std::istreambuf_iterator<char>()};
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
        lines.push_back(std::move(line));
        if (end == bytes.size()) break;
        start = end + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}

// A zeroed 2.0.1 payload: the synthetic part never touches the private save.
std::vector<uint8_t> synthetic_payload() {
    const SaveLayout* layout = save_layout_for(kVersion201);
    return std::vector<uint8_t>(layout ? layout->data_size : 0, 0);
}

int first_public_photo_op() {
    for (int i = 1; i < features::kPhotoHistorySize; ++i)
        if (photo_op_is_public(i)) return i;
    return -1;
}

void check_lines(const std::vector<std::string>& actual,
                 const std::vector<std::string>& expected, const char* what) {
    if (actual == expected) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    std::fprintf(stderr, "  expected %zu line(s):\n", expected.size());
    for (const std::string& line : expected) std::fprintf(stderr, "    %s\n", line.c_str());
    std::fprintf(stderr, "  actual %zu line(s):\n", actual.size());
    for (const std::string& line : actual) std::fprintf(stderr, "    %s\n", line.c_str());
    ++g_failures;
}

uint16_t friendship_target(uint16_t current) {
    return current < 165 ? static_cast<uint16_t>(current + 5)
                         : static_cast<uint16_t>(current - 5);
}

std::string skill_name(int index) {
    const std::string& name = gd_name(GdTable::Skill, index);
    return name.empty() ? "Movimiento " + std::to_string(index) : name;
}

std::string reaction_name(int index) {
    const std::string& name = gd_name(GdTable::Reaction, index);
    return name.empty() ? "Reacción " + std::to_string(index) : name;
}

void test_identical(const std::vector<uint8_t>& payload,
                    const std::vector<std::string>& items) {
    const std::vector<std::string> lines =
        feature_diff_lines(payload, payload, kVersion201, items);
    CHECK(lines.empty(), "identical payloads produce no lines");
}

void test_version_gate(const std::vector<uint8_t>& payload,
                       const std::vector<std::string>& items) {
    std::vector<uint8_t> after = payload;
    const std::vector<int> ids = features::villager_ids(after, kVersion201);
    if (!ids.empty()) {
        features::Villager entry;
        if (features::villager(after, kVersion201, ids.front(), entry)) {
            std::string error;
            features::set_friendship(after, kVersion201, ids.front(),
                                     friendship_target(entry.friendship), error);
        }
    }
    CHECK(feature_diff_lines(payload, after, kVersion104, items).empty(),
          "1.0.4 has no features");
}

void test_coverage(const std::vector<uint8_t>& payload,
                   const std::vector<std::string>& items) {
    std::vector<uint8_t> small(payload.begin(), payload.begin() + 4096);
    std::vector<uint8_t> small_after = small;
    small_after[10] ^= 0xFF;
    CHECK(feature_diff_lines(small, small_after, kVersion201, items).empty(),
          "payloads that do not cover the regions produce no lines");
    std::vector<uint8_t> longer = payload;
    longer.push_back(0);
    CHECK(feature_diff_lines(payload, longer, kVersion201, items).empty(),
          "different payload sizes produce no lines");
}

void test_friendship(const std::vector<uint8_t>& payload,
                     const std::vector<std::string>& items) {
    const std::vector<int> ids = features::villager_ids(payload, kVersion201);
    CHECK(!ids.empty(), "real save has villagers");
    if (ids.empty()) return;
    const int id = ids.front();
    features::Villager entry;
    CHECK(features::villager(payload, kVersion201, id, entry), "first villager readable");
    const uint16_t target = friendship_target(entry.friendship);
    std::vector<uint8_t> after = payload;
    std::string error;
    CHECK(features::set_friendship(after, kVersion201, id, target, error),
          "friendship edit applied");
    const std::vector<std::string> lines =
        feature_diff_lines(payload, after, kVersion201, items);
    check_lines(lines,
                {"Habitante " + villager_name(id) + ": amistad " +
                 std::to_string(entry.friendship) + " → " + std::to_string(target)},
                "friendship line");
}

void test_name_conversation(const std::vector<uint8_t>& payload,
                            const std::vector<std::string>& items) {
    const std::vector<int> ids = features::villager_ids(payload, kVersion201);
    if (ids.empty()) return;
    const int id = ids.front();
    features::Villager entry;
    CHECK(features::villager(payload, kVersion201, id, entry), "villager readable");
    std::vector<uint8_t> after = payload;
    std::string error;
    CHECK(features::set_name_conversation_finished(after, kVersion201, id,
                                                   !entry.name_conversation_finished, error),
          "name conversation edit applied");
    const std::vector<std::string> lines =
        feature_diff_lines(payload, after, kVersion201, items);
    check_lines(lines,
                {"Habitante " + villager_name(id) + ": conversación del nombre: " +
                 (entry.name_conversation_finished ? "sí → no" : "no → sí")},
                "name conversation line");
}

void test_skills(const std::vector<uint8_t>& payload,
                 const std::vector<std::string>& items) {
    // A zeroed abilities + flags block keeps the test independent of the save.
    std::vector<uint8_t> base = payload;
    std::fill(base.begin() + features::kPlayerAbilitiesOffset,
              base.begin() + features::kPlayerAbilitiesOffset + features::kPlayerAbilitiesSize, 0);
    std::fill(base.begin() + features::kFunctionFlagsOffset,
              base.begin() + features::kFunctionFlagsOffset + features::kFunctionFlagsSize, 0);

    std::string error;
    {
        std::vector<uint8_t> after = base;
        CHECK(features::learn_skill(after, kVersion201, 3, error), "learn skill 3");
        const std::vector<std::string> lines =
            feature_diff_lines(base, after, kVersion201, items);
        check_lines(lines,
                    {"Movimiento " + skill_name(3) + ": aprendido",
                     "Rueda de movimientos, hueco 1: — → " + skill_name(3)},
                    "learned skill + wheel lines");
    }
    {
        std::vector<uint8_t> after = base;
        CHECK(features::learn_skill(after, kVersion201, 10, error), "learn Surf");
        const std::vector<std::string> lines =
            feature_diff_lines(base, after, kVersion201, items);
        check_lines(lines,
                    {"Movimiento " + skill_name(10) + ": aprendido",
                     "Flag " + std::to_string(kSurfFlag) + " (" +
                         function_flag_name(kSurfFlag) + "): no → sí"},
                    "learned Surf + permission flag lines");
    }
}

void test_ability_other_data(const std::vector<uint8_t>& payload,
                             const std::vector<std::string>& items) {
    std::vector<uint8_t> after = payload;
    after[features::kPlayerAbilitiesOffset] ^= 0x80;  // skill 0 use counter
    check_lines(feature_diff_lines(payload, after, kVersion201, items),
                {"Habilidades: otros datos internos cambian"},
                "ability read-only bytes line");
}

void test_reactions(const std::vector<uint8_t>& payload,
                    const std::vector<std::string>& items) {
    std::vector<uint8_t> base = payload;
    std::fill(base.begin() + features::kPlayerAbilitiesOffset,
              base.begin() + features::kPlayerAbilitiesOffset + features::kPlayerAbilitiesSize, 0);
    std::vector<bool> reaction_public(features::kReactionCount, false);
    for (int i = 0; i < features::kReactionCount; ++i)
        reaction_public[static_cast<size_t>(i)] = reaction_is_public(i);
    int index = -1;
    for (int i = 1; i < features::kReactionCount; ++i) {
        if (reaction_public[static_cast<size_t>(i)]) {
            index = i;
            break;
        }
    }
    CHECK(index > 0, "a public reaction exists");
    if (index < 0) return;
    std::vector<uint8_t> after = base;
    std::string error;
    CHECK(features::learn_reaction(after, kVersion201, index, reaction_public, error),
          "learn reaction");
    const std::vector<std::string> lines =
        feature_diff_lines(base, after, kVersion201, items);
    check_lines(lines,
                {"Reacción " + reaction_name(index) + ": aprendida",
                 "Rueda de reacciones, hueco 1: — → " + reaction_name(index)},
                "learned reaction + wheel lines");
}

void test_function_flag(const std::vector<uint8_t>& payload,
                        const std::vector<std::string>& items) {
    int index = -1;
    bool value = false;
    for (int i = 1; i < features::kFunctionFlagCount; ++i) {
        if (!function_flag_is_known(i)) continue;
        bool current = false;
        if (!features::function_flag(payload, kVersion201, i, current)) continue;
        index = i;
        value = !current;
        break;
    }
    CHECK(index > 0, "a known flag exists");
    if (index < 0) return;
    std::vector<uint8_t> after = payload;
    std::string error;
    CHECK(features::set_function_flag(after, kVersion201, index, value, error),
          "flag edit applied");
    const std::vector<std::string> lines =
        feature_diff_lines(payload, after, kVersion201, items);
    check_lines(lines,
                {"Flag " + std::to_string(index) + " (" + function_flag_name(index) + "): " +
                 (value ? "no → sí" : "sí → no")},
                "function flag line");
}

void test_catalogue_one(const std::vector<uint8_t>& payload,
                        const std::vector<std::string>& items) {
    const std::vector<uint16_t> cooking = cooking_table();
    const std::vector<int> entries = catalogue_entries(CatType::Pokedex, items);
    int target = -1;
    for (int id : entries) {
        if (features::catalogue_state(payload, kVersion201, CatalogueType::Pokedex, id,
                                      cooking) == 0) {
            target = id;
            break;
        }
    }
    CHECK(target > 0, "a locked Pokédex entry exists");
    if (target < 0) return;
    std::vector<uint8_t> after = payload;
    std::string error;
    CHECK(features::catalogue_unlock_one(after, kVersion201, CatalogueType::Pokedex, target,
                                         false, cooking, error),
          "unlock one Pokédex entry");
    const std::vector<std::string> lines =
        feature_diff_lines(payload, after, kVersion201, items);
    check_lines(lines,
                {"Pokédex: " + catalogue_name(CatType::Pokedex, target, items) +
                 " → registrado"},
                "single catalogue entry line");
}

void test_catalogue_all(const std::vector<uint8_t>& payload,
                        const std::vector<std::string>& items) {
    std::vector<uint8_t> base = payload;
    std::fill(base.begin() + features::kPokedexOffset,
              base.begin() + features::kPokedexOffset + features::kPokedexCount, 0);
    const std::vector<uint16_t> cooking = cooking_table();
    const std::vector<int> entries = catalogue_entries(CatType::Pokedex, items);
    std::vector<uint8_t> after = base;
    std::string error;
    CHECK(features::catalogue_unlock_all(after, kVersion201, CatalogueType::Pokedex, entries,
                                         cooking, error),
          "unlock every Pokédex entry");
    const std::vector<std::string> lines =
        feature_diff_lines(base, after, kVersion201, items);
    check_lines(lines, {"Pokédex: +" + std::to_string(entries.size()) + " registrados"},
                "Pokédex summary line");
}

void test_photo_history(const std::vector<uint8_t>& payload,
                        const std::vector<std::string>& items) {
    int index = -1;
    for (int i = 1; i < features::kPhotoHistorySize; ++i) {
        if (photo_op_is_public(i)) {
            index = i;
            break;
        }
    }
    CHECK(index > 0, "a public photo challenge exists");
    if (index < 0) return;
    const size_t at = features::kPhotoHistoryOffset + static_cast<size_t>(index);
    std::vector<uint8_t> base = payload;
    base[at] = 1;
    std::vector<uint8_t> after = base;
    after[at] = 0;
    const std::vector<std::string> lines =
        feature_diff_lines(base, after, kVersion201, items);
    check_lines(lines,
                {"Reto de foto «" + photo_op_name(index) + "»: completado → pendiente"},
                "photo history line");
}

void test_photo_style(const std::vector<uint8_t>& payload,
                      const std::vector<std::string>& items) {
    int index = -1;
    for (int i = 1; i < features::kPhotoFrameCount; ++i) {
        if (photo_style_is_public(i, false)) {
            index = i;
            break;
        }
    }
    CHECK(index > 0, "a public photo frame exists");
    if (index < 0) return;
    const size_t at = features::kPhotoStyleOffset + static_cast<size_t>(index);
    std::vector<uint8_t> base = payload;
    base[at] = 0;
    std::vector<uint8_t> after = base;
    after[at] = 1;
    const std::vector<std::string> lines =
        feature_diff_lines(base, after, kVersion201, items);
    check_lines(lines,
                {"Marco " + photo_style_name(index, false) + ": bloqueado → desbloqueado"},
                "photo style line");
}

void test_skipped_regions(const std::vector<uint8_t>& payload,
                          const std::vector<std::string>& items) {
    std::vector<uint8_t> after = payload;
    after[features::kObtainedOffset + 113] = 0x43;
    const SaveLayout* layout = save_layout_for(kVersion201);
    CHECK(layout != nullptr && layout->inventory_offset != 0, "2.0.1 layout available");
    if (layout != nullptr && layout->inventory_offset != 0) {
        after[layout->inventory_offset] ^= 0xFF;      // item id / paint
        after[layout->inventory_offset + 4] = 7;      // quantity
    }
    CHECK(feature_diff_lines(payload, after, kVersion201, items).empty(),
          "inventory, paint and ObtainedItems changes produce no lines");
}

void test_villager_cap(const std::vector<uint8_t>& payload,
                       const std::vector<std::string>& items) {
    const std::vector<int> ids = features::villager_ids(payload, kVersion201);
    CHECK(ids.size() >= 21, "real save has enough villagers for the cap test");
    if (ids.size() < 21) return;
    const size_t count = std::min<size_t>(25, ids.size());
    std::vector<uint8_t> after = payload;
    std::vector<std::string> expected;
    std::string error;
    for (size_t i = 0; i < count; ++i) {
        const int id = ids[i];
        features::Villager entry;
        CHECK(features::villager(payload, kVersion201, id, entry), "villager readable");
        const uint16_t target = friendship_target(entry.friendship);
        CHECK(features::set_friendship(after, kVersion201, id, target, error),
              "friendship edit applied");
        if (i < 20) {
            expected.push_back("Habitante " + villager_name(id) + ": amistad " +
                               std::to_string(entry.friendship) + " → " +
                               std::to_string(target));
        }
    }
    expected.push_back("… y " + std::to_string(count - 20) + " habitantes más");
    const std::vector<std::string> lines =
        feature_diff_lines(payload, after, kVersion201, items);
    check_lines(lines, expected, "villager section cap");
}

void test_timing(const std::vector<uint8_t>& payload,
                 const std::vector<std::string>& items) {
    const auto start = std::chrono::steady_clock::now();
    size_t produced = 0;
    for (int i = 0; i < 1000; ++i)
        produced += feature_diff_lines(payload, payload, kVersion201, items).size();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const double ms =
        std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(elapsed).count();
    std::printf("1000 identical diffs: %.2f ms (%.3f ms each)\n", ms, ms / 1000.0);
    CHECK(produced == 0, "timing loop sees no changes");
    CHECK(ms < 1000.0, "1000 identical diffs take well under a second");
}

// Always runs: a zeroed 2.0.1 payload, independent of test-save. It exercises
// the same section lines the real save would (friendship, flag, catalogue and
// photo history), so a missing private save no longer leaves the suite empty.
void test_synthetic(const std::vector<std::string>& items) {
    const std::vector<uint8_t> empty = synthetic_payload();
    CHECK(!empty.empty(), "synthetic 2.0.1 payload");
    if (empty.empty()) return;

    test_identical(empty, items);

    // Friendship line: a non-empty villager record with a known value.
    {
        std::vector<uint8_t> base = empty;
        base[1] = 'A';  // byte 0 is not part of the name block
        base[0x11] = 20;
        std::vector<uint8_t> after = base;
        std::string error;
        CHECK(features::set_friendship(after, kVersion201, 0, 25, error),
              "synthetic friendship edit applied");
        check_lines(feature_diff_lines(base, after, kVersion201, items),
                    {"Habitante " + villager_name(0) + ": amistad 20 → 25"},
                    "synthetic friendship line");
    }

    // Function flag line: the first known flag of the zeroed block.
    {
        int index = -1;
        for (int i = 1; i < features::kFunctionFlagCount; ++i) {
            if (function_flag_is_known(i)) {
                index = i;
                break;
            }
        }
        CHECK(index > 0, "synthetic known function flag exists");
        if (index > 0) {
            std::vector<uint8_t> after = empty;
            std::string error;
            CHECK(features::set_function_flag(after, kVersion201, index, true, error),
                  "synthetic flag edit applied");
            check_lines(feature_diff_lines(empty, after, kVersion201, items),
                        {"Flag " + std::to_string(index) + " (" +
                         function_flag_name(index) + "): no → sí"},
                        "synthetic function flag line");
        }
    }

    // Catalogue line: the first public Pokédex entry unlocked.
    {
        const std::vector<uint16_t> cooking = cooking_table();
        const std::vector<int> entries = catalogue_entries(CatType::Pokedex, items);
        int target = -1;
        for (int id : entries) {
            if (features::catalogue_state(empty, kVersion201, CatalogueType::Pokedex, id,
                                          cooking) == 0) {
                target = id;
                break;
            }
        }
        CHECK(target > 0, "synthetic locked Pokédex entry exists");
        if (target > 0) {
            std::vector<uint8_t> after = empty;
            std::string error;
            CHECK(features::catalogue_unlock_one(after, kVersion201, CatalogueType::Pokedex,
                                                 target, false, cooking, error),
                  "synthetic catalogue edit applied");
            std::string name = catalogue_name(CatType::Pokedex, target, items);
            if (name.empty()) name = "N.º " + std::to_string(target);
            check_lines(feature_diff_lines(empty, after, kVersion201, items),
                        {"Pokédex: " + name + " → registrado"}, "synthetic catalogue line");
        }
    }

    // Photo history line.
    {
        const int op = first_public_photo_op();
        CHECK(op > 0, "synthetic public photo challenge exists");
        if (op > 0) {
            const size_t at = features::kPhotoHistoryOffset + static_cast<size_t>(op);
            std::vector<uint8_t> base = empty;
            base[at] = 1;
            std::vector<uint8_t> after = base;
            after[at] = 0;
            check_lines(feature_diff_lines(base, after, kVersion201, items),
                        {"Reto de foto «" + photo_op_name(op) +
                         "»: completado → pendiente"},
                        "synthetic photo history line");
        }
    }
}

}  // namespace

int main() {
    // The app defaults to English; these cases use the Spanish tables.
    i18n_set_lang(Lang::Es);
    features::features_set_version(0x0200017D);
    std::string error;
    if (!game_data_load("romfs/data", error)) {
        std::fprintf(stderr, "game data load failed: %s\n", error.c_str());
        return 1;
    }
    const std::vector<std::string> items = read_lines("romfs/items/es.txt");
    if (items.size() < 6000) {
        std::fprintf(stderr, "items/es.txt has %zu names, expected 6000\n", items.size());
        return 1;
    }

    // Always: the synthetic suite does not need the private save.
    g_synthetic = true;
    test_synthetic(items);

    // Optional integration: a present but unreadable CMNDAT.BIN is a failure,
    // not "missing" (a 0-byte file used to pass silently).
    g_synthetic = false;
    const fs::path source = fs::path("test-save") / "G00" / "CMNDAT.BIN";
    if (!fs::exists(source)) {
        std::printf("test-save/G00/CMNDAT.BIN not present: real-save tests skipped\n");
    } else {
        TestDir dir;
        SaveFile save;
        fs::copy_file(source, dir.common(), fs::copy_options::overwrite_existing);
        if (!save.load(dir.common().string(), error)) {
            std::fprintf(stderr, "real save present but cannot be loaded: %s\n", error.c_str());
            ++g_failures;
        } else {
            const std::vector<uint8_t>& payload = save.original_payload();
            test_identical(payload, items);
            test_version_gate(payload, items);
            test_coverage(payload, items);
            test_friendship(payload, items);
            test_name_conversation(payload, items);
            test_skills(payload, items);
            test_ability_other_data(payload, items);
            test_reactions(payload, items);
            test_function_flag(payload, items);
            test_catalogue_one(payload, items);
            test_catalogue_all(payload, items);
            test_photo_history(payload, items);
            test_photo_style(payload, items);
            test_skipped_regions(payload, items);
            test_villager_cap(payload, items);
            test_timing(payload, items);
        }
    }

    std::printf("%d synthetic check(s) and %d real check(s) ran\n", g_synthetic_checks,
                g_real_checks);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d feature diff test(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all feature diff tests passed\n");
    return 0;
}
