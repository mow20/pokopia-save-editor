// Host tests for the real SaveFile C++ implementation.
// Build with zlib sources; see tests/run-host-tests.sh.

#include "save.hpp"

#include "backup.hpp"
#include "fsio.hpp"
#include "i18n.hpp"
#include "log.hpp"
#include "zip.hpp"

#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <new>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(condition, message)                                        \
    do {                                                                 \
        if (!(condition)) {                                              \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

constexpr uint32_t kMagic = 0x31227687;
constexpr uint32_t kKind = 0x40001;
constexpr size_t kHeader = 0x130;

void put_u32(std::vector<uint8_t>& data, size_t offset, uint32_t value) {
    data[offset] = static_cast<uint8_t>(value);
    data[offset + 1] = static_cast<uint8_t>(value >> 8);
    data[offset + 2] = static_cast<uint8_t>(value >> 16);
    data[offset + 3] = static_cast<uint8_t>(value >> 24);
}

std::vector<uint8_t> payload_for(const SaveLayout& layout) {
    return std::vector<uint8_t>(layout.data_size, 0);
}

void set_name(std::vector<uint8_t>& payload, const SaveLayout& layout,
              const std::string& name, int slot = 0) {
    const size_t offset = layout.name_offset + static_cast<size_t>(slot) * 25;
    std::memcpy(payload.data() + offset, name.data(), name.size());
}

void set_coins(std::vector<uint8_t>& payload, const SaveLayout& layout, int32_t coins) {
    if (layout.life_coins_offset) put_u32(payload, layout.life_coins_offset, coins);
}

void set_item(std::vector<uint8_t>& payload, const SaveLayout& layout, int slot,
              uint16_t id, uint8_t count) {
    const size_t offset = layout.inventory_offset + static_cast<size_t>(slot) * 5;
    put_u32(payload, offset, id & 0x1FFF);
    payload[offset + 4] = count;
}

std::vector<uint8_t> wrap(uint32_t version, const std::vector<uint8_t>& payload,
                          size_t extra_capacity = 0) {
    uLongf bound = compressBound(static_cast<uLong>(payload.size()));
    std::vector<uint8_t> compressed(bound);
    if (compress2(compressed.data(), &bound, payload.data(),
                  static_cast<uLong>(payload.size()), 9) != Z_OK) {
        std::fprintf(stderr, "compress2 failed\n");
        std::exit(2);
    }
    const size_t active = kHeader + bound;
    std::vector<uint8_t> file(std::max(active, kHeader + extra_capacity), 0);
    put_u32(file, 0, kMagic);
    put_u32(file, 4, version);
    put_u32(file, 8, kKind);
    put_u32(file, 0x10, static_cast<uint32_t>(active));
    std::memcpy(file.data() + kHeader, compressed.data(), bound);
    return file;
}

void write_file(const fs::path& path, const std::vector<uint8_t>& data) {
    FILE* file = std::fopen(path.string().c_str(), "wb");
    if (!file) {
        std::fprintf(stderr, "cannot write %s\n", path.string().c_str());
        std::exit(2);
    }
    std::fwrite(data.data(), 1, data.size(), file);
    std::fclose(file);
}

std::vector<uint8_t> read_file(const fs::path& path) {
    FILE* file = std::fopen(path.string().c_str(), "rb");
    if (!file) return {};
    std::fseek(file, 0, SEEK_END);
    long size = std::ftell(file);
    std::rewind(file);
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (std::fread(data.data(), 1, data.size(), file) != data.size()) {
        std::fclose(file);
        return {};
    }
    std::fclose(file);
    return data;
}

std::vector<uint8_t> payload_of(const fs::path& path) {
    auto file = read_file(path);
    if (file.size() < kHeader) return {};
    const uint32_t version = file[4] | (file[5] << 8) | (file[6] << 16) |
                             (static_cast<uint32_t>(file[7]) << 24);
    const SaveLayout* layout = save_layout_for(version);
    if (!layout) return {};
    const uint32_t active = file[0x10] | (file[0x11] << 8) | (file[0x12] << 16) |
                            (static_cast<uint32_t>(file[0x13]) << 24);
    if (active <= kHeader || active > file.size()) return {};
    std::vector<uint8_t> payload(layout->data_size);
    uLongf length = static_cast<uLongf>(payload.size());
    if (uncompress(payload.data(), &length, file.data() + kHeader, active - kHeader) != Z_OK ||
        length != payload.size())
        return {};
    return payload;
}

struct TestDir {
    fs::path root;
    TestDir() {
        root = fs::temp_directory_path() / ("pokoedit-" + std::to_string(getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "G00");
    }
    ~TestDir() { fs::remove_all(root); }
    fs::path common() const { return root / "G00" / "CMNDAT.BIN"; }
    fs::path backups() const { return root / "backups"; }
};

void test_201_roundtrip() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    CHECK(layout != nullptr, "2.0.1 layout exists");
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash");
    set_coins(payload, *layout, 12345);
    set_item(payload, *layout, 0, 64, 36);
    set_item(payload, *layout, 129, 4599, 255);
    auto original = wrap(0x0200017D, payload, 0);
    write_file(dir.common(), original);

    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load 2.0.1");
    CHECK(save.player_name() == "Ash", "player name");
    CHECK(save.name_valid(), "name valid");
    CHECK(save.life_coins() == 12345, "coins");
    CHECK(save.life_coins_editable(), "coins editable");
    CHECK(save.item(0).item_id() == 64 && save.item(0).count() == 36, "slot 0");
    CHECK(save.item(129).item_id() == 4599 && save.item(129).count() == 255, "slot 129");

    save.set_life_coins(999999);
    save.item(1).set_item(113, 7);
    save.mark_item_collected(113);
    save.mark_dirty();
    CHECK(save.set_player_name("Ander", error), "set name");
    CHECK(save.player_name() == "Ander", "name updated");

    std::string backup;
    CHECK(save.save(dir.backups().string(), backup, error), "save 2.0.1");
    CHECK(!backup.empty() && fs::exists(backup), "backup written");
    CHECK(read_file(backup) == original, "backup equals original");

    SaveFile reopened;
    CHECK(reopened.load(dir.common().string(), error), "reload 2.0.1");
    CHECK(reopened.life_coins() == 999999, "coins reloaded");
    CHECK(reopened.item(1).item_id() == 113 && reopened.item(1).count() == 7, "item added");
    CHECK(reopened.item_collected(113), "collected flag");
    CHECK(reopened.player_name() == "Ander", "name reloaded");

    const auto saved = payload_of(dir.common());
    CHECK(!saved.empty(), "saved payload readable");
    if (!saved.empty()) {
        CHECK(saved[layout->obtained_offset + 113] == 0x43, "exact 0x43 flag");
        CHECK(saved[layout->obtained_offset + 112] == 0, "flag 112 untouched");
        CHECK(saved[layout->obtained_offset + 114] == 0, "flag 114 untouched");
    }
}

void test_names_mixed() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash", 0);
    set_name(payload, *layout, "Gary", 1);
    set_name(payload, *layout, "Ash", 2);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load mixed names");
    CHECK(save.set_player_name("Ander", error), "rename mixed names");
    save.mark_dirty();
    std::string backup;
    CHECK(save.save(dir.backups().string(), backup, error), "save mixed names");
    const auto saved = payload_of(dir.common());
    CHECK(!saved.empty(), "mixed payload readable");
    if (!saved.empty()) {
        CHECK(std::memcmp(saved.data() + layout->name_offset, "Ander", 5) == 0,
              "slot 0 renamed");
        CHECK(std::memcmp(saved.data() + layout->name_offset + 25, "Gary", 4) == 0,
              "slot 1 preserved");
        CHECK(std::memcmp(saved.data() + layout->name_offset + 50, "Ander", 5) == 0,
              "slot 2 renamed");
    }
}

void test_invalid_utf8_names() {
    const SaveLayout* layout = save_layout_for(0x0200017D);
    const std::string bad[] = {
        std::string("\xC0\x80", 2),          // overlong NUL
        std::string("\xED\xA0\x80", 3),      // UTF-16 surrogate
        std::string("\xF4\x90\x80\x80", 4),  // above U+10FFFF
        std::string("\xC2\x80", 2),          // C1 control
    };
    for (const std::string& name : bad) {
        TestDir dir;
        auto payload = payload_for(*layout);
        std::memcpy(payload.data() + layout->name_offset, name.data(), name.size());
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error;
        CHECK(save.load(dir.common().string(), error), "load invalid UTF-8");
        CHECK(!save.name_valid(), "invalid UTF-8 flagged");
    }
}

void test_stale_old_aborts() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_coins(payload, *layout, 100);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load stale .old");
    const auto before = read_file(dir.common());

    // A non-empty directory cannot be removed by std::remove: the first move
    // must abort without touching CMNDAT.BIN.
    const fs::path previous = dir.common().string() + ".old";
    fs::create_directory(previous);
    write_file(previous / "keep", std::vector<uint8_t>{1});

    save.set_life_coins(200);
    std::string backup;
    CHECK(!save.save(dir.backups().string(), backup, error), "stale .old aborts");
    CHECK(read_file(dir.common()) == before, "destination untouched on abort");
    CHECK(fs::exists(previous / "keep"), "stale .old preserved on abort");
}

void test_noop_save() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash");
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load noop");
    const auto before = read_file(dir.common());
    std::string backup;
    CHECK(save.save(dir.backups().string(), backup, error), "noop save returns true");
    CHECK(backup.empty(), "noop has no backup");
    CHECK(read_file(dir.common()) == before, "noop does not touch the file");
}

void test_unknown_version() {
    TestDir dir;
    auto payload = payload_for(*save_layout_for(0x0200017D));
    write_file(dir.common(), wrap(0x03000000, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(!save.load(dir.common().string(), error), "unknown version rejected");
}

void test_104_layout() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x02000046);
    CHECK(layout != nullptr, "1.0.4 layout exists");
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Misty");
    set_item(payload, *layout, 5, 1, 1);
    write_file(dir.common(), wrap(0x02000046, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load 1.0.4");
    CHECK(save.player_name() == "Misty", "1.0.4 name");
    CHECK(!save.life_coins_editable(), "1.0.4 has no coins");
    save.item(5).set_item(2, 255);
    save.mark_dirty();
    std::string backup;
    CHECK(save.save(dir.backups().string(), backup, error), "save 1.0.4");
    SaveFile reopened;
    CHECK(reopened.load(dir.common().string(), error), "reload 1.0.4");
    CHECK(reopened.item(5).item_id() == 2 && reopened.item(5).count() == 255,
          "1.0.4 item boundary");
}

void test_invalid_name() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    // 25 'A' bytes without NUL.
    std::memset(payload.data() + layout->name_offset, 'A', 25);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load invalid name");
    CHECK(!save.name_valid(), "invalid name flagged");
    CHECK(!save.set_player_name("Ander", error), "invalid name not editable");
}

void test_fingerprint() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_coins(payload, *layout, 100);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load fingerprint");
    // Change the file behind the editor (another tool / the game).
    set_coins(payload, *layout, 200);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    save.set_life_coins(300);
    std::string backup;
    CHECK(!save.save(dir.backups().string(), backup, error), "changed file rejected");
    CHECK(backup.empty(), "no backup on rejected save");
}

// disk_unchanged(): the read-only twin of the "file changed on the SD" check.
void test_disk_unchanged() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash");
    set_coins(payload, *layout, 100);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    const auto before = read_file(dir.common());
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "disk: load");
    CHECK(save.disk_unchanged(error) && error.empty(), "disk: unchanged copy accepted");
    CHECK(read_file(dir.common()) == before, "disk: the check never writes");

    // Another tool rewrites the valid save: rejected.
    auto other = payload;
    set_coins(other, *layout, 200);
    write_file(dir.common(), wrap(0x0200017D, other, 0));
    CHECK(!save.disk_unchanged(error) && !error.empty(), "disk: modified copy rejected");
    CHECK(read_file(dir.common()) != before, "disk: modified fixture really changed");

    // A truncated file is caught even when a tool only cut bytes.
    auto truncated = before;
    truncated.pop_back();
    write_file(dir.common(), truncated);
    CHECK(!save.disk_unchanged(error) && !error.empty(), "disk: truncated file rejected");

    fs::remove(dir.common());
    CHECK(!save.disk_unchanged(error) && !error.empty(), "disk: missing file rejected");

    // After a successful save() the bytes it wrote are the new reference.
    write_file(dir.common(), before);
    SaveFile fresh;
    CHECK(fresh.load(dir.common().string(), error), "disk: reload");
    fresh.set_life_coins(300);
    std::string backup;
    CHECK(fresh.save(dir.backups().string(), backup, error), "disk: save");
    CHECK(fresh.disk_unchanged(error) && error.empty(), "disk: file written by save() accepted");
    CHECK(!backup.empty(), "disk: save wrote a backup");
}

// disk_state()/adopt_pending(): what CMNDAT.BIN holds after a save throws.
// The three cases decide whether handle_save may roll SCSHDAT.BIN back.
void test_disk_state_after_throw() {
    const SaveLayout* layout = save_layout_for(0x0200017D);

    // Out of memory before the original is set aside: nothing was replaced.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error, backup, state_error;
        CHECK(save.load(dir.common().string(), error), "state: load original");
        save.set_life_coins(200);
        fsio_inject_alloc(IoOp::Rename, "CMNDAT.BIN");
        bool threw = false;
        try {
            save.save(dir.backups().string(), backup, error);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        fsio_reset();
        CHECK(threw, "state: alloc before set-aside throws");
        CHECK(save.disk_state(state_error) == SaveFile::DiskState::Original,
              "state: original classified");
        CHECK(save.disk_unchanged(state_error), "state: original still the loaded file");
        CHECK(!save.adopt_pending(state_error), "state: original is not adopted");
        CHECK(!backup.empty(), "state: backup was written before the rename");
    }

    // Out of memory on the promotion: CMNDAT.BIN sits in neither state.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error, backup, state_error;
        CHECK(save.load(dir.common().string(), error), "state: load unknown");
        save.set_life_coins(200);
        fsio_inject_alloc(IoOp::Rename, "CMNDAT.BIN.tmp");
        bool threw = false;
        try {
            save.save(dir.backups().string(), backup, error);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        fsio_reset();
        CHECK(threw, "state: alloc on promotion throws");
        CHECK(save.disk_state(state_error) == SaveFile::DiskState::Unknown,
              "state: missing CMNDAT is unknown");
        CHECK(!save.adopt_pending(state_error), "state: unknown is not adopted");
        CHECK(fs::exists(dir.common().string() + ".old"), "state: original set aside");
        CHECK(!fs::exists(dir.common()), "state: CMNDAT absent as expected");
    }

    // Out of memory after the promotion was verified: the new file is on the
    // SD, so the save is finished even if the in-memory baseline is not.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error, backup, state_error;
        CHECK(save.load(dir.common().string(), error), "state: load promoted");
        save.set_life_coins(200);
        fsio_inject_alloc(IoOp::Remove, "CMNDAT.BIN.old");
        bool threw = false;
        try {
            save.save(dir.backups().string(), backup, error);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        fsio_reset();
        CHECK(threw, "state: alloc after promotion throws");
        CHECK(save.disk_state(state_error) == SaveFile::DiskState::NewVerified,
              "state: promoted file classified");
        CHECK(save.adopt_pending(state_error), "state: promoted file adopted");
        CHECK(!save.has_changes(), "state: adopted file is the new baseline");
        CHECK(save.disk_unchanged(state_error), "state: adopted file is current");
        CHECK(!fs::exists(dir.common().string() + ".tmp"), "state: no .tmp left");
        CHECK(fs::exists(dir.common().string() + ".old"), "state: leftover .old kept");
        SaveFile check;
        CHECK(check.load(dir.common().string(), error) && check.life_coins() == 200,
              "state: the new value really is on the SD");
    }

    // The pending fingerprint belongs to the load that created it. load()
    // must drop it, or adopt_pending() could confirm another save's bytes.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error, backup, state_error;
        CHECK(save.load(dir.common().string(), error), "pending: load A");
        save.set_life_coins(200);
        fsio_inject_alloc(IoOp::Remove, "CMNDAT.BIN.old");
        bool threw = false;
        try {
            save.save(dir.backups().string(), backup, error);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        fsio_reset();
        CHECK(threw, "pending: alloc after promotion throws");
        CHECK(save.disk_state(state_error) == SaveFile::DiskState::NewVerified,
              "pending: A is a pending new file");
        const auto promoted_a = read_file(dir.common());

        auto other = payload_for(*layout);
        set_coins(other, *layout, 0);
        write_file(dir.common(), wrap(0x0200017D, other, 0));
        CHECK(save.load(dir.common().string(), error), "pending: load B on the same object");
        CHECK(save.life_coins() == 0, "pending: B is the loaded baseline");

        write_file(dir.common(), promoted_a);
        CHECK(save.disk_state(state_error) == SaveFile::DiskState::Unknown,
              "pending: load() dropped the old attempt");
        CHECK(!save.adopt_pending(state_error), "pending: A cannot be adopted after load");
        CHECK(save.life_coins() == 0, "pending: baseline stays B");
    }
}

void test_recover_old() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash");
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    fs::rename(dir.common(), dir.common().string() + ".old");
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "recover .old");
    CHECK(fs::exists(dir.common()), "primary restored from .old");
    CHECK(save.player_name() == "Ash", "recovered name");
    CHECK(save.recovered(), "recovered flag set");
}

void test_unreadable_primary_with_old() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    // Unsupported version in the primary, valid 2.0.1 in .old.
    write_file(dir.common(), wrap(0x03000000, payload, 0));
    write_file(dir.common().string() + ".old", wrap(0x0200017D, payload, 0));
    const auto before = read_file(dir.common());
    SaveFile save;
    std::string error;
    CHECK(!save.load(dir.common().string(), error), "unreadable primary not replaced");
    CHECK(read_file(dir.common()) == before, "primary untouched");
    CHECK(fs::exists(dir.common().string() + ".old"), ".old preserved");

    // Missing primary + corrupt .old: nothing is promoted.
    fs::remove(dir.common());
    write_file(dir.common().string() + ".old", std::vector<uint8_t>{1, 2, 3});
    SaveFile second;
    CHECK(!second.load(dir.common().string(), error), "corrupt .old rejected");
    CHECK(!fs::exists(dir.common()), "no primary created from corrupt .old");
    CHECK(fs::exists(dir.common().string() + ".old"), "corrupt .old preserved");
}

void test_growth_and_shrink() {
    const SaveLayout* layout = save_layout_for(0x0200017D);

    // Shrink: the original file has spare capacity, the new one must keep it.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 1);
        write_file(dir.common(), wrap(0x0200017D, payload, 100000));
        const size_t original_size = fs::file_size(dir.common());
        SaveFile save;
        std::string error;
        CHECK(save.load(dir.common().string(), error), "load shrink");
        save.set_life_coins(2);
        std::string backup;
        CHECK(save.save(dir.backups().string(), backup, error), "save shrink");
        CHECK(fs::file_size(dir.common()) == original_size, "shrink keeps capacity");
        auto file = read_file(dir.common());
        uint32_t active = file[0x10] | (file[0x11] << 8) | (file[0x12] << 16) |
                          (static_cast<uint32_t>(file[0x13]) << 24);
        CHECK(active < original_size, "active length smaller than capacity");
    }

    // Grow: zeros compress to a few KB; editing all slots makes it bigger.
    {
        TestDir dir;
        auto payload = payload_for(*layout);
        const size_t original_size = wrap(0x0200017D, payload, 0).size();
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error;
        CHECK(save.load(dir.common().string(), error), "load grow");
        for (int i = 0; i < SaveFile::kInventoryCount; ++i)
            save.item(i).set_item(static_cast<uint16_t>(1000 + i), 200 + (i % 50));
        save.mark_dirty();
        std::string backup;
        CHECK(save.save(dir.backups().string(), backup, error), "save grow");
        CHECK(fs::file_size(dir.common()) > original_size, "file grows when needed");
        SaveFile reopened;
        CHECK(reopened.load(dir.common().string(), error), "reload grow");
        CHECK(reopened.item(0).item_id() == 1000, "grown item 0");
        CHECK(reopened.item(129).item_id() == 1129, "grown item 129");
    }
}

void test_real_save_backup() {
    const fs::path source = fs::path("test-save") / "G00" / "CMNDAT.BIN";
    if (!fs::exists(source)) {
        std::printf("test-save not present, skipping real-save test\n");
        return;
    }
    TestDir dir;
    fs::copy_file(source, dir.common());
    SaveFile save;
    std::string error;
    CHECK(save.load(dir.common().string(), error), "load real save");
    CHECK(save.life_coins() == 22600, "real save coins");
    CHECK(save.player_name() == "matumow", "real save name");
    CHECK(!save.dirty(), "real save starts clean");

    // Manual backup must create the directory and verify the copy.
    std::string backup;
    CHECK(save.backup_now(dir.backups().string(), backup, error), "manual backup");
    CHECK(fs::exists(backup), "manual backup exists");
    CHECK(read_file(backup) == read_file(dir.common()), "manual backup matches");

    // Two backups in the same second must not collide.
    std::string backup2;
    CHECK(save.backup_now(dir.backups().string(), backup2, error), "second backup");
    CHECK(backup2 != backup && fs::exists(backup2), "second backup unique");
    std::printf("real save backup OK (%s)\n", backup.c_str());
}

// The manifest inside a backup ZIP is file content: it must not depend on the
// UI language. A partial copy made in English keeps the Spanish reason.
void test_manifest_language_independent() {
    std::string error;
    CHECK(i18n_load("romfs/lang", error), "load English table");
    i18n_set_lang(Lang::Es);  // the scope below is the only English stretch
    TestDir dir;
    const fs::path save = dir.root / "save";  // the backups folder must be outside
    fs::create_directories(save / "G00");
    fs::create_directories(save / "S00");
    write_file(save / "G00" / "CMNDAT.BIN", std::vector<uint8_t>{1, 2, 3});  // invalid
    write_file(save / "S00" / "SYDAT.BIN", std::vector<uint8_t>{0});
    std::string zip;
    {
        I18nLangScope english(Lang::En);
        CHECK(backup_full_save(save.string(), dir.backups().string(), zip, error),
              "partial backup in English");
        CHECK(i18n_lang() == Lang::En, "language kept while backing up");
    }
    CHECK(i18n_lang() == Lang::Es, "scope restores the language");
    std::vector<uint8_t> raw;
    CHECK(zip_read_entry(zip, kBackupManifest, raw, error), "read manifest");
    const std::string text(raw.begin(), raw.end());
    CHECK(text.find("desconocida (") != std::string::npos, "version text in Spanish");
    CHECK(text.find("no es válido") != std::string::npos, "reason in Spanish");
    CHECK(text.find("demasiado") != std::string::npos, "save error in Spanish");
    CHECK(text.find("too small") == std::string::npos && text.find("unknown") == std::string::npos,
          "no English in the manifest");
}

void test_zip_backup() {
    const fs::path source = fs::path("test-save");
    if (!fs::exists(source / "G00" / "CMNDAT.BIN")) {
        std::printf("test-save not present, skipping zip test\n");
        return;
    }
    TestDir dir;
    std::string zip;
    std::string error;
    CHECK(backup_full_save(source.string(), (dir.root / "backups").string(), zip, error),
          "full save backup");
    CHECK(fs::exists(zip), "full backup exists");
    CHECK(zip_verify(zip, error), "full backup verifies");

    std::vector<uint8_t> entry;
    CHECK(zip_read_entry(zip, "G00/CMNDAT.BIN", entry, error), "read CMNDAT entry");
    CHECK(entry == read_file(source / "G00" / "CMNDAT.BIN"), "CMNDAT entry matches");
    std::vector<uint8_t> system;
    CHECK(zip_read_entry(zip, "S00/SYDAT.BIN", system, error), "read SYDAT entry");
    CHECK(!system.empty(), "SYDAT entry present");
    std::vector<uint8_t> backup_slot;
    CHECK(zip_read_entry(zip, "B00/CMNDAT.BIN", backup_slot, error), "read B00 entry");

    auto bytes = read_file(zip);
    CHECK(!bytes.empty(), "zip readable");
    if (!bytes.empty()) {
        bytes[bytes.size() / 2] ^= 0xFF;
        write_file(dir.root / "corrupt.zip", bytes);
        CHECK(!zip_verify((dir.root / "corrupt.zip").string(), error), "corrupt zip rejected");

        auto truncated = read_file(zip);
        truncated.resize(truncated.size() / 2);
        write_file(dir.root / "truncated.zip", truncated);
        CHECK(!zip_verify((dir.root / "truncated.zip").string(), error), "truncated zip rejected");
    }

    // A second backup in the same second gets its own name.
    std::string second;
    const bool second_ok = backup_full_save(source.string(), (dir.root / "backups").string(), second, error);
    if (!second_ok) std::fprintf(stderr, "second backup error: %s\n", error.c_str());
    CHECK(second_ok, "second full backup");
    CHECK(second != zip && fs::exists(second), "second full backup unique");

    // Backups inside the save tree (or the reverse) must be rejected.
    CHECK(!backup_full_save(source.string(), (source / "backups").string(), second, error),
          "overlapping backup rejected");

    std::printf("zip backup OK (%s)\n", zip.c_str());
}

void test_logging() {
    TestDir dir;
    const fs::path path = dir.root / "logs" / "PokoEdit.log";
    CHECK(log_open(path.string()), "log open");
    log_printf("hello %d", 42);
    log_printf("second line");
    log_close();
    const auto bytes = read_file(path);
    const std::string content(bytes.begin(), bytes.end());
    CHECK(content.find("hello 42") != std::string::npos, "log line");
    CHECK(content.find("second line") != std::string::npos, "second log line");
    CHECK(content.find("2026-") != std::string::npos ||
              content.find("2025-") != std::string::npos,
          "log timestamp");

    CHECK(log_open(path.string()), "log reopen");
    log_printf("%s", std::string(600 * 1024, 'x').c_str());
    log_close();
    CHECK(log_open(path.string()), "log rotate open");
    log_close();
    CHECK(fs::exists(path.string() + ".1"), "log rotated");
}

// ---------------------------------------------------------------- restore/zip

long max_rss_kb() {
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return usage.ru_maxrss;  // KiB on Linux
}

int count_zips(const fs::path& dir) {
    int count = 0;
    if (!fs::exists(dir)) return 0;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.path().extension() == ".zip") ++count;
    return count;
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

// Builds a STORE-only ZIP with arbitrary (possibly malicious) names.
void make_zip(const fs::path& path,
              const std::vector<std::pair<std::string, std::vector<uint8_t>>>& entries) {
    std::vector<uint8_t> out;
    std::vector<uint8_t> central;
    auto u16 = [](std::vector<uint8_t>& v, uint16_t x) {
        v.push_back(static_cast<uint8_t>(x));
        v.push_back(static_cast<uint8_t>(x >> 8));
    };
    auto u32 = [&](std::vector<uint8_t>& v, uint32_t x) {
        u16(v, static_cast<uint16_t>(x));
        u16(v, static_cast<uint16_t>(x >> 16));
    };
    for (const auto& [name, data] : entries) {
        const uint32_t offset = static_cast<uint32_t>(out.size());
        uint32_t crc = crc32(0L, Z_NULL, 0);
        if (!data.empty()) crc = crc32(crc, data.data(), static_cast<uInt>(data.size()));
        u32(out, 0x04034b50);
        u16(out, 20); u16(out, 0); u16(out, 0); u16(out, 0); u16(out, 0x21);
        u32(out, crc); u32(out, data.size()); u32(out, data.size());
        u16(out, static_cast<uint16_t>(name.size())); u16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), data.begin(), data.end());
        u32(central, 0x02014b50);
        u16(central, 20); u16(central, 20); u16(central, 0); u16(central, 0);
        u16(central, 0); u16(central, 0x21);
        u32(central, crc); u32(central, data.size()); u32(central, data.size());
        u16(central, static_cast<uint16_t>(name.size()));
        u16(central, 0); u16(central, 0); u16(central, 0); u16(central, 0);
        u32(central, 0); u32(central, offset);
        central.insert(central.end(), name.begin(), name.end());
    }
    const uint32_t central_offset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), central.begin(), central.end());
    u32(out, 0x06054b50);
    u16(out, 0); u16(out, 0);
    u16(out, static_cast<uint16_t>(entries.size()));
    u16(out, static_cast<uint16_t>(entries.size()));
    u32(out, static_cast<uint32_t>(central.size()));
    u32(out, central_offset);
    u16(out, 0);
    write_file(path, out);
}

void test_large_zip_streaming() {
    TestDir dir;
    const fs::path source = dir.root / "big-src";
    fs::create_directories(source);
    constexpr long kBig = 200L * 1024 * 1024;
    {
        // Sparse 200 MiB file: zeros plus a marker byte at the end.
        FILE* file = std::fopen((source / "big.bin").string().c_str(), "wb");
        std::fseek(file, kBig - 1, SEEK_SET);
        std::fputc(0x5A, file);
        std::fclose(file);
    }
    write_file(source / "small.txt", std::vector<uint8_t>(5000, 'a'));

    const long rss_before = max_rss_kb();
    const std::string zip = (dir.root / "big.zip").string();
    std::string error;
    CHECK(zip_create(source.string(), zip, error), "large zip create");
    CHECK(fs::file_size(zip) > static_cast<uintmax_t>(kBig), "large zip stored");
    const bool verified = zip_verify(zip, error);
    if (!verified) std::fprintf(stderr, "large verify: %s\n", error.c_str());
    CHECK(verified, "large zip verifies");
    const fs::path out = dir.root / "out";
    fs::create_directories(out);
    std::vector<std::string> files;
    CHECK(zip_extract_all(zip, out.string(), files, error), "large zip extracts");
    CHECK(files.size() == 2, "large zip entries extracted");
    CHECK(fs::file_size(out / "big.bin") == static_cast<uintmax_t>(kBig), "extracted size");
    {
        FILE* file = std::fopen((out / "big.bin").string().c_str(), "rb");
        std::fseek(file, kBig - 1, SEEK_SET);
        CHECK(std::fgetc(file) == 0x5A, "extracted marker byte");
        std::fclose(file);
    }
    const long rss_delta_kb = max_rss_kb() - rss_before;
    std::printf("large zip: %ju B, peak RSS growth %ld KiB during create+verify+extract\n",
                static_cast<uintmax_t>(fs::file_size(zip)), rss_delta_kb);
    CHECK(rss_delta_kb < 48 * 1024, "streaming keeps memory far below the ZIP size");
    fs::remove_all(out);

    // Per-entry limit.
    zip_set_max_entry_bytes(100u * 1024 * 1024);
    CHECK(!zip_verify(zip, error) && contains(error, "demasiado grande"),
          "entry above the limit rejected");
    zip_set_max_entry_bytes(kZipDefaultMaxEntryBytes);
    CHECK(zip_max_entry_bytes() == kZipDefaultMaxEntryBytes, "limit restored");

    // Flip one byte in the middle of the stored data: the CRC must catch it.
    {
        FILE* file = std::fopen(zip.c_str(), "r+b");
        std::fseek(file, 100L * 1024 * 1024, SEEK_SET);
        const int c = std::fgetc(file);
        std::fseek(file, 100L * 1024 * 1024, SEEK_SET);
        std::fputc(c ^ 0xFF, file);
        std::fclose(file);
    }
    CHECK(!zip_verify(zip, error) && contains(error, "CRC"), "large zip CRC checked");
    const fs::path out2 = dir.root / "out2";
    fs::create_directories(out2);
    CHECK(!zip_extract_all(zip, out2.string(), files, error), "corrupt large zip not extracted");
    fs::remove(zip);
}

void test_zip_names() {
    CHECK(zip_safe_name("G00/CMNDAT.BIN"), "safe name");
    CHECK(zip_safe_name("S00/"), "safe directory entry");
    CHECK(zip_safe_name("PokoEdit-backup.txt"), "safe root name");
    const char* bad[] = {"", "/abs.txt", "../evil.txt", "G00/../../evil.txt",
                         "C:/evil.txt", "G00\\evil.txt", "a:b.txt", "./x",
                         "G00//x", "G00/.", "/", "G00/\x01x"};
    for (const char* name : bad) CHECK(!zip_safe_name(name), "unsafe name rejected");

    TestDir dir;
    const std::vector<std::string> evil = {"../evil.txt", "/abs-evil.txt",
                                           "G00/../../evil.txt", "C:/evil.txt",
                                           "G00\\evil.txt"};
    for (const std::string& name : evil) {
        const fs::path zip = dir.root / "evil.zip";
        fs::remove(zip);
        make_zip(zip, {{"G00/ok.bin", {1, 2, 3}}, {name, {4, 5, 6}}});
        std::string error;
        CHECK(zip_verify(zip.string(), error), "crafted zip is structurally valid");
        const fs::path out = dir.root / "out";
        fs::remove_all(out);
        fs::create_directories(out);
        std::vector<std::string> files;
        CHECK(!zip_extract_all(zip.string(), out.string(), files, error),
              "malicious zip rejected");
        CHECK(fs::is_empty(out), "nothing extracted from malicious zip");
        CHECK(!fs::exists(dir.root / "evil.txt"), "no file escaped the destination");
    }
    // Case-insensitive duplicates would overwrite each other on FAT.
    const fs::path dup = dir.root / "dup.zip";
    make_zip(dup, {{"G00/A.BIN", {1}}, {"g00/a.bin", {2}}});
    fs::create_directories(dir.root / "dup-out");
    std::vector<std::string> files;
    std::string error;
    CHECK(!zip_extract_all(dup.string(), (dir.root / "dup-out").string(), files, error),
          "duplicate names rejected");
}


bool copy_test_save(const fs::path& dest) {
    if (!fs::exists(fs::path("test-save") / "G00" / "CMNDAT.BIN")) return false;
    fs::copy("test-save", dest, fs::copy_options::recursive);
    return true;
}

std::vector<uint8_t> common_with_coins(uint32_t version, int32_t coins) {
    const SaveLayout* layout = save_layout_for(version);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash");
    set_coins(payload, *layout, coins);
    return wrap(version, payload, 0);
}

std::vector<uint8_t> bytes_of(const std::string& text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

// Small synthetic save: CMNDAT, a zone, the B00 slot and S00/SYDAT.
void make_small_save(const fs::path& save, int32_t coins) {
    fs::create_directories(save / "G00");
    fs::create_directories(save / "B00");
    fs::create_directories(save / "S00");
    write_file(save / "G00" / "CMNDAT.BIN", common_with_coins(0x0200017D, coins));
    write_file(save / "G00" / "STGDAT01.BIN", bytes_of("zona uno"));
    write_file(save / "B00" / "CMNDAT.BIN", bytes_of("slot b00"));
    write_file(save / "S00" / "SYDAT.BIN", bytes_of("sistema"));
}

bool any_temp(const fs::path& save) {
    for (const auto& entry : fs::recursive_directory_iterator(save)) {
        const std::string name = entry.path().filename().string();
        if (entry.is_regular_file() &&
            (name.size() > 4 && (name.compare(name.size() - 4, 4, ".tmp") == 0 ||
                                 name.compare(name.size() - 4, 4, ".old") == 0)))
            return true;
    }
    return false;
}

void test_deflate_sizes() {
    TestDir dir;
    const fs::path source = dir.root / "src";
    fs::create_directories(source);
    std::vector<uint8_t> random_bytes(131073);
    uint32_t state = 12345;
    for (uint8_t& b : random_bytes) {
        state = state * 1103515245u + 12345u;
        b = static_cast<uint8_t>(state >> 16);
    }
    write_file(source / "zeros-65537.bin", std::vector<uint8_t>(65537, 0));
    write_file(source / "zeros-131073.bin", std::vector<uint8_t>(131073, 0));
    write_file(source / "random-131073.bin", random_bytes);
    const std::string zip = (dir.root / "own.zip").string();
    std::string error;
    CHECK(zip_create(source.string(), zip, error), "deflate: own zip created");
    const bool own_ok = zip_verify(zip, error);
    if (!own_ok) std::fprintf(stderr, "own deflate verify: %s\n", error.c_str());
    CHECK(own_ok, "deflate: own 65.537 zeros verify");
    fs::create_directories(dir.root / "own-out");
    std::vector<std::string> files;
    CHECK(zip_extract_all(zip, (dir.root / "own-out").string(), files, error) &&
              read_file(dir.root / "own-out" / "random-131073.bin") == random_bytes &&
              read_file(dir.root / "own-out" / "zeros-65537.bin").size() == 65537,
          "deflate: own zip extracts");

    const std::string py_dir = (dir.root / "py").string();
    const std::string command = "python3 tests/make_py_zips.py " + py_dir + " >/dev/null 2>&1";
    if (std::system(command.c_str()) != 0) {
        std::printf("python3 not available, skipping Python zip test\n");
        return;
    }
    const std::string py = py_dir + "/py-deflate.zip";
    const bool py_ok = zip_verify(py, error);
    if (!py_ok) std::fprintf(stderr, "python deflate verify: %s\n", error.c_str());
    CHECK(py_ok, "deflate: Python zip with 65.537/131.073 entries verifies");
    fs::create_directories(dir.root / "py-out");
    CHECK(zip_extract_all(py, (dir.root / "py-out").string(), files, error) && files.size() == 4 &&
              fs::file_size(dir.root / "py-out" / "zeros-131073.bin") == 131073 &&
              fs::file_size(dir.root / "py-out" / "random-65537.bin") == 65537,
          "deflate: Python zip extracts");
    CHECK(!zip_verify(py_dir + "/py-descriptor.zip", error) && contains(error, "descriptor"),
          "deflate: data descriptor rejected with a specific error");

    // Truncated deflate data is still detected (CRC/size/inflate).
    auto bytes = read_file(py);
    auto cut = bytes;
    cut.erase(cut.begin() + 40, cut.begin() + 60);  // inside the first entry's data
    write_file(dir.root / "cut.zip", cut);
    CHECK(!zip_verify((dir.root / "cut.zip").string(), error), "deflate: damaged data rejected");
}

void test_backup_hardening() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    make_small_save(save, 10);
    const fs::path backups = dir.root / "backups";
    std::string zip, error;

    // A file that grows while the backup runs (3 -> 7 bytes) fails the backup.
    write_file(save / "G00" / "STGDAT02.BIN", {1, 2, 3});
    zip_set_test_hook([&](const std::string& path) {
        if (path.find("STGDAT02.BIN") != std::string::npos)
            write_file(save / "G00" / "STGDAT02.BIN", {1, 2, 3, 4, 5, 6, 7});
    });
    CHECK(!backup_full_save(save.string(), backups.string(), zip, error) &&
              contains(error, "tamaño"),
          "hardening: small file growth detected");
    zip_set_test_hook(nullptr);
    CHECK(count_zips(backups) == 0, "hardening: no zip published after a failed backup");
    for (const auto& entry : fs::directory_iterator(backups))
        CHECK(entry.path().extension() != ".part", "hardening: no .part left");

    // A manifest left in the save folder (manual extraction) does not collide.
    write_file(save / kBackupManifest, bytes_of("old manifest"));
    CHECK(backup_full_save(save.string(), backups.string(), zip, error),
          "hardening: backup with a stray manifest in the save");
    std::vector<ZipEntryInfo> entries;
    CHECK(zip_list(zip, entries, error), "hardening: list");
    for (const ZipEntryInfo& e : entries)
        CHECK(e.name == kBackupManifest || e.name.rfind("G00/", 0) == 0 ||
                  e.name.rfind("B00/", 0) == 0 || e.name.rfind("S00/", 0) == 0,
              "hardening: only G00/B00/S00 archived");
    std::vector<uint8_t> manifest;
    CHECK(zip_read_entry(zip, kBackupManifest, manifest, error) &&
              contains(std::string(manifest.begin(), manifest.end()), "complete: yes") &&
              contains(std::string(manifest.begin(), manifest.end()), "G00/CMNDAT.BIN"),
          "hardening: manifest has the inventory");

    // A 0-byte leftover is listed as broken and cannot be restored.
    write_file(backups / "save-20000101-000000.zip", {});
    std::vector<BackupInfo> list;
    CHECK(list_backups(backups.string(), list, error), "hardening: list backups");
    bool broken_seen = false;
    for (const BackupInfo& info : list)
        if (info.name == "save-20000101-000000.zip") broken_seen = info.broken;
    CHECK(broken_seen, "hardening: empty zip marked broken");
    RestorePlan plan;
    CHECK(!plan_restore((backups / "save-20000101-000000.zip").string(), true, save.string(),
                        plan, error) &&
              contains(error, "vacío"),
          "hardening: empty zip not restorable");

    // Links inside the save are never followed.
    fs::create_symlink(save / "S00" / "SYDAT.BIN", save / "G00" / "LINK.BIN");
    CHECK(!backup_full_save(save.string(), backups.string(), zip, error) && contains(error, "enlace"),
          "hardening: symlink in the save rejected");
    fs::remove(save / "G00" / "LINK.BIN");
}

// fsync errors in save.cpp stop the save; "not supported" is accepted.
void test_save_fsync_errors() {
    const SaveLayout* layout = save_layout_for(0x0200017D);
    for (int nth = 1; nth <= 2; ++nth) {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_name(payload, *layout, "Ash");
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        const auto before = read_file(dir.common());
        SaveFile save;
        std::string error, backup;
        CHECK(save.load(dir.common().string(), error), "fsync: load");
        save.set_life_coins(200);
        fsio_reset();
        fsio_inject(IoOp::Fsync, nth, EIO, 1);
        const bool ok = save.save(dir.backups().string(), backup, error);
        fsio_reset();
        if (ok) std::fprintf(stderr, "fsync EIO #%d: save succeeded\n", nth);
        CHECK(!ok && !error.empty(), "fsync: EIO fails the save");
        CHECK(read_file(dir.common()) == before, "fsync: CMNDAT untouched");
        CHECK(!fs::exists(dir.common().string() + ".tmp"), "fsync: no .tmp left");
        CHECK(!fs::exists(dir.common().string() + ".old"), "fsync: no .old left");
    }
    for (int err : {ENOSYS, EINVAL, ENOTSUP}) {
        TestDir dir;
        auto payload = payload_for(*layout);
        set_coins(payload, *layout, 100);
        write_file(dir.common(), wrap(0x0200017D, payload, 0));
        SaveFile save;
        std::string error, backup;
        CHECK(save.load(dir.common().string(), error), "fsync: load");
        save.set_life_coins(300);
        fsio_inject(IoOp::Fsync, 1, err, 1000);
        const bool ok = save.save(dir.backups().string(), backup, error);
        fsio_reset();
        if (!ok) std::fprintf(stderr, "fsync errno %d: %s\n", err, error.c_str());
        CHECK(ok, "fsync: unsupported fsync accepted");
        SaveFile check;
        CHECK(check.load(dir.common().string(), error) && check.life_coins() == 300,
              "fsync: value written");
    }
}

// Ash -> Gary -> Ash with the name repeated: no change, no write, no backup.
void test_name_roundtrip_no_write() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_name(payload, *layout, "Ash", 0);
    set_name(payload, *layout, "Gary", 1);
    set_name(payload, *layout, "Ash", 2);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    const auto before = read_file(dir.common());
    SaveFile save;
    std::string error, backup;
    CHECK(save.load(dir.common().string(), error), "names: load");
    CHECK(save.name_fields() == std::vector<int>({0, 2}), "names: fields of the active name");
    CHECK(save.set_player_name("Gary", error) && save.has_changes() && save.changed_bytes() > 0,
          "names: Ash -> Gary changes bytes");
    CHECK(save.set_player_name("Ash", error), "names: back to Ash");
    CHECK(!save.has_changes() && save.changed_bytes() == 0, "names: Gary -> Ash is no change");
    save.mark_dirty();
    CHECK(save.save(dir.backups().string(), backup, error) && backup.empty(),
          "names: save is a no-op");
    CHECK(read_file(dir.common()) == before, "names: file untouched");
    CHECK(!fs::exists(dir.backups()) || fs::is_empty(dir.backups()), "names: no backup written");

    // 1.0.4 has no collection flags: nothing is reported as collected.
    TestDir old_dir;
    const SaveLayout* old_layout = save_layout_for(0x02000046);
    auto old_payload = payload_for(*old_layout);
    set_name(old_payload, *old_layout, "Misty");
    write_file(old_dir.common(), wrap(0x02000046, old_payload, 0));
    SaveFile old_save;
    CHECK(old_save.load(old_dir.common().string(), error), "names: 1.0.4 load");
    old_save.mark_item_collected(7);
    CHECK(old_save.newly_collected() == 0, "1.0.4: no fictitious collection flags");
}

void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x));
    v.push_back(static_cast<uint8_t>(x >> 8));
}

void put32(std::vector<uint8_t>& v, uint32_t x) {
    put16(v, static_cast<uint16_t>(x));
    put16(v, static_cast<uint16_t>(x >> 16));
}

void local_header(std::vector<uint8_t>& v, const std::string& name, uint32_t crc, uint32_t size,
                  uint16_t extra_len) {
    put32(v, 0x04034b50);
    put16(v, 20); put16(v, 0); put16(v, 0); put16(v, 0); put16(v, 0x21);
    put32(v, crc); put32(v, size); put32(v, size);
    put16(v, static_cast<uint16_t>(name.size())); put16(v, extra_len);
    v.insert(v.end(), name.begin(), name.end());
}

void central_header(std::vector<uint8_t>& v, const std::string& name, uint32_t crc,
                    uint32_t size, uint32_t offset) {
    put32(v, 0x02014b50);
    put16(v, 20); put16(v, 20); put16(v, 0); put16(v, 0); put16(v, 0); put16(v, 0x21);
    put32(v, crc); put32(v, size); put32(v, size);
    put16(v, static_cast<uint16_t>(name.size()));
    put16(v, 0); put16(v, 0); put16(v, 0); put16(v, 0);
    put32(v, 0); put32(v, offset);
    v.insert(v.end(), name.begin(), name.end());
}

void finish_zip(const fs::path& path, std::vector<uint8_t> out, const std::vector<uint8_t>& central,
                uint16_t count) {
    const uint32_t central_offset = static_cast<uint32_t>(out.size());
    out.insert(out.end(), central.begin(), central.end());
    put32(out, 0x06054b50);
    put16(out, 0); put16(out, 0); put16(out, count); put16(out, count);
    put32(out, static_cast<uint32_t>(central.size()));
    put32(out, central_offset);
    put16(out, 0);
    write_file(path, out);
}

uint32_t crc_of(const std::vector<uint8_t>& data) {
    return static_cast<uint32_t>(crc32(crc32(0L, Z_NULL, 0), data.data(),
                                       static_cast<uInt>(data.size())));
}

void test_zip_limits() {
    TestDir dir;
    std::string error;
    const std::string a_name = "G00/A.BIN", b_name = "G00/B.BIN";
    const std::vector<uint8_t> a_data = bytes_of("aaaa"), b_data = bytes_of("bbbb");

    // Entry B hides inside A's local extra field. Counting only the central
    // lengths, A would end exactly where B starts.
    {
        std::vector<uint8_t> hidden;
        local_header(hidden, b_name, crc_of(b_data), 4, 0);
        hidden.insert(hidden.end(), b_data.begin(), b_data.end());
        std::vector<uint8_t> out, central;
        local_header(out, a_name, crc_of(a_data), 4, static_cast<uint16_t>(4 + hidden.size()));
        const uint32_t b_offset = static_cast<uint32_t>(out.size() + 4);
        put16(out, 0xCAFE);
        put16(out, static_cast<uint16_t>(hidden.size()));
        out.insert(out.end(), hidden.begin(), hidden.end());
        out.insert(out.end(), a_data.begin(), a_data.end());
        CHECK(b_offset == 30 + a_name.size() + 4 + 0, "zip: B where A would end without extra");
        central_header(central, a_name, crc_of(a_data), 4, 0);
        central_header(central, b_name, crc_of(b_data), 4, b_offset);
        const fs::path zip = dir.root / "extra-overlap.zip";
        finish_zip(zip, out, central, 2);
        const bool ok = zip_verify(zip.string(), error);
        CHECK(!ok && contains(error, "solapadas"), "zip: overlap through the extra field");
        std::vector<ZipEntryInfo> entries;
        CHECK(!zip_list(zip.string(), entries, error), "zip: overlapping zip not listed");
    }

    // A's data claims 10 more bytes than it has: it would run into B's local
    // header. The CRC covers those 14 bytes, so only the layout check stops it.
    {
        std::vector<uint8_t> out, central, b_local;
        local_header(b_local, b_name, crc_of(b_data), 4, 0);
        std::vector<uint8_t> a_claim = a_data;
        a_claim.insert(a_claim.end(), b_local.begin(), b_local.begin() + 10);
        local_header(out, a_name, crc_of(a_claim), 14, 0);
        out.insert(out.end(), a_data.begin(), a_data.end());
        const uint32_t b_offset = static_cast<uint32_t>(out.size());
        out.insert(out.end(), b_local.begin(), b_local.end());
        out.insert(out.end(), b_data.begin(), b_data.end());
        central_header(central, a_name, crc_of(a_claim), 14, 0);
        central_header(central, b_name, crc_of(b_data), 4, b_offset);
        const fs::path zip = dir.root / "next-entry.zip";
        finish_zip(zip, out, central, 2);
        const bool ok = zip_verify(zip.string(), error);
        if (ok) std::fprintf(stderr, "next-entry zip verified\n");
        CHECK(!ok && (contains(error, "solapadas") || contains(error, "pisarían")),
              "zip: data running into the next entry rejected");
    }

    // Aggregate budget of the uncompressed sizes.
    {
        const fs::path zip = dir.root / "budget.zip";
        make_zip(zip, {{"G00/X.BIN", std::vector<uint8_t>(100, 1)},
                       {"G00/Y.BIN", std::vector<uint8_t>(100, 2)}});
        CHECK(zip_verify(zip.string(), error), "zip: budget zip valid by default");
        zip_set_max_total_bytes(150);
        CHECK(!zip_verify(zip.string(), error) && contains(error, "descomprimido"),
              "zip: aggregate budget enforced");
        zip_set_max_total_bytes(kZipDefaultMaxTotalBytes);
        CHECK(zip_max_total_bytes() == kZipDefaultMaxTotalBytes, "zip: budget restored");
    }

    // Manifest larger than 1 MiB: never written, never read.
    {
        const fs::path source = dir.root / "src";
        fs::create_directories(source / "G00");
        write_file(source / "G00" / "CMNDAT.BIN", common_with_coins(0x0200017D, 1));
        ZipCreateOptions options;
        options.manifest_name = kBackupManifest;
        options.manifest = [](const std::vector<ZipEntryInfo>&) {
            return std::string(1024u * 1024u + 1, 'x');
        };
        options.manifest_max = 1024u * 1024u;
        const fs::path zip = dir.root / "big-manifest.zip";
        CHECK(!zip_create(source.string(), zip.string(), error, options) &&
                  contains(error, "manifiesto"),
              "zip: manifest over 1 MiB refused when writing");
        CHECK(!fs::exists(zip) && !fs::exists(zip.string() + ".part"), "zip: nothing published");

        std::string text = "PokoEdit backup\nformat: 2\ncomplete: no\n";
        text.resize(1024u * 1024u + 1, '#');
        const fs::path read_zip = dir.root / "read-manifest.zip";
        make_zip(read_zip, {{"G00/CMNDAT.BIN", common_with_coins(0x0200017D, 1)},
                            {"S00/SYDAT.BIN", bytes_of("s")},
                            {kBackupManifest, bytes_of(text)}});
        make_small_save(dir.root / "save", 1);
        RestorePlan plan;
        CHECK(!plan_restore(read_zip.string(), true, (dir.root / "save").string(), plan, error) &&
                  contains(error, "manifiesto"),
              "zip: manifest over 1 MiB refused when reading");

        options.manifest = [](const std::vector<ZipEntryInfo>&) {
            return std::string(1024u * 1024u, 'x');
        };
        const fs::path exact = dir.root / "exact-manifest.zip";
        CHECK(zip_create(source.string(), exact.string(), error, options) &&
                  zip_verify(exact.string(), error),
              "zip: manifest of exactly 1 MiB accepted");
    }
}

// Normal save: a valid .old of unknown origin is archived (verified) before
// it is retired; a failed removal of the final .old is reported.
void test_r6_save_stray_old() {
    TestDir dir;
    const SaveLayout* layout = save_layout_for(0x0200017D);
    auto payload = payload_for(*layout);
    set_coins(payload, *layout, 100);
    write_file(dir.common(), wrap(0x0200017D, payload, 0));
    auto other = payload;
    set_coins(other, *layout, 5);
    const auto stray = wrap(0x0200017D, other, 0);
    const fs::path previous = dir.common().string() + ".old";
    write_file(previous, stray);
    SaveFile save;
    std::string error, backup;
    CHECK(save.load(dir.common().string(), error), "stray old: load");
    save.set_life_coins(200);
    CHECK(save.save(dir.backups().string(), backup, error), "stray old: save works");
    CHECK(contains(save.warning(), "archivado"), "stray old: archive reported");
    bool archived = false;
    for (const auto& entry : fs::directory_iterator(dir.backups())) {
        const std::string name = entry.path().filename().string();
        if (name.find("-old") != std::string::npos && read_file(entry.path()) == stray)
            archived = true;
        CHECK(entry.path().extension() != ".part", "stray old: no .part left");
    }
    CHECK(archived, "stray old: verified copy in the backup folder");
    CHECK(!fs::exists(previous), "stray old: retired only after archiving");

    // The final .old cannot be removed: success, but never silent.
    save.set_life_coins(300);
    fsio_inject_path(IoOp::Remove, "CMNDAT.BIN.old", EIO);
    const bool ok = save.save(dir.backups().string(), backup, error);
    fsio_reset();
    CHECK(ok && contains(save.warning(), "limpieza pendiente"), "stray old: EIO cleanup reported");
    CHECK(fs::exists(previous), "stray old: .old kept");
    SaveFile check;
    CHECK(check.load(dir.common().string(), error) && check.life_coins() == 300,
          "stray old: new value written");

    // Archiving fails (backup folder is a file): nothing is touched.
    const auto before = read_file(dir.common());
    const fs::path blocked = dir.root / "blocked";
    write_file(blocked, {1});
    save.set_life_coins(400);
    CHECK(!save.save(blocked.string(), backup, error), "stray old: unusable backup folder aborts");
    CHECK(read_file(dir.common()) == before && fs::exists(previous), "stray old: untouched");
}

// Two contradictory "complete" lines: refused (shared parser).
void test_r6_manifest_duplicate_complete() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    make_small_save(save, 10);
    const auto common = common_with_coins(0x0200017D, 11);
    const auto sys = bytes_of("sistema");
    const std::string manifest =
        "PokoEdit backup\nformat: 2\ncomplete: no (parcial)\ncomplete: yes\nfile: " +
        std::to_string(common.size()) + " " + [&] {
            char t[16];
            std::snprintf(t, sizeof(t), "%08x", crc_of(common));
            return std::string(t);
        }() + " G00/CMNDAT.BIN\n";
    make_zip(dir.root / "twice.zip", {{"G00/CMNDAT.BIN", common},
                                      {"S00/SYDAT.BIN", sys},
                                      {kBackupManifest, bytes_of(manifest)}});
    RestorePlan plan;
    std::string error;
    CHECK(!plan_restore((dir.root / "twice.zip").string(), true, save.string(), plan, error) &&
              contains(error, "repetido"),
          "manifest: two complete lines refused");
}

// ------------------------------------------------------- restore (0.6)

// Every regular file and folder under root (relative), with contents.
struct Tree {
    std::map<std::string, std::vector<uint8_t>> files;
    std::vector<std::string> dirs;
    bool operator==(const Tree& o) const { return files == o.files && dirs == o.dirs; }
};

Tree tree_of(const fs::path& root) {
    Tree t;
    if (!fs::exists(root)) return t;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        const std::string rel = fs::relative(entry.path(), root).generic_string();
        if (entry.is_directory()) t.dirs.push_back(rel);
        else if (entry.is_regular_file()) t.files[rel] = read_file(entry.path());
    }
    std::sort(t.dirs.begin(), t.dirs.end());
    return t;
}

// Names in dir that start with prefix.
std::vector<fs::path> entries_with_prefix(const fs::path& dir, const std::string& prefix) {
    std::vector<fs::path> out;
    if (!fs::exists(dir)) return out;
    for (const auto& entry : fs::directory_iterator(dir))
        if (entry.path().filename().string().rfind(prefix, 0) == 0) out.push_back(entry.path());
    std::sort(out.begin(), out.end());
    return out;
}

// Loose CMNDAT copies in the backup folder.
std::vector<fs::path> loose_copies(const fs::path& backups) {
    std::vector<fs::path> out;
    for (const fs::path& p : entries_with_prefix(backups, "CMNDAT-"))
        if (p.extension() == ".BIN") out.push_back(p);
    return out;
}

// A save (coins `from`) and a full backup ZIP of a different state (coins
// `to`, an extra zone, an empty folder). The save is left at `from`.
struct ZipFixture {
    fs::path save, backups, zip;
    Tree backup_tree;  // what the ZIP holds (G00/B00/S00)
};

void make_zip_fixture(ZipFixture& fx, const fs::path& root, int32_t from = 100, int32_t to = 500) {
    fx.save = root / "save";
    fx.backups = root / "backups";
    make_small_save(fx.save, to);
    write_file(fx.save / "G00" / "STGDAT02.BIN", bytes_of("zona dos del backup"));
    fs::create_directories(fx.save / "S00" / "vacia");
    std::string zip, error;
    CHECK(backup_full_save(fx.save.string(), fx.backups.string(), zip, error),
          "fixture: full backup");
    fx.zip = zip;
    fx.backup_tree = tree_of(fx.save);
    fs::remove_all(fx.save);
    make_small_save(fx.save, from);
    write_file(fx.save / "G00" / "STGDAT09.BIN", bytes_of("zona solo del save actual"));
}

void test_restore_cmndat_simple() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    const fs::path backups = dir.root / "backups";
    make_small_save(save, 100);
    const auto backup_bytes = common_with_coins(0x0200017D, 777);
    fs::create_directories(backups);
    const fs::path bin = backups / "CMNDAT-20261206-101010.BIN";
    write_file(bin, backup_bytes);
    const auto before = read_file(save / "G00" / "CMNDAT.BIN");
    const Tree before_tree = tree_of(save);

    // Valid: in place, previous CMNDAT copied first, no leftovers.
    RestorePlan plan;
    std::string error;
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "cmndat: plan");
    CHECK(!plan.full && !plan.identical && !plan.version_mismatch && plan.current_present,
          "cmndat: plan fields");
    RestoreResult result;
    CHECK(execute_restore(plan, backups.string(), {}, result, error), "cmndat: restore OK");
    CHECK(result.changed && result.files == 1, "cmndat: result");
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == backup_bytes, "cmndat: new bytes in place");
    CHECK(!result.previous.empty() && read_file(result.previous) == before,
          "cmndat: verified copy of the previous CMNDAT");
    CHECK(!any_temp(save), "cmndat: no .tmp/.old left");
    Tree after = tree_of(save);
    after.files["G00/CMNDAT.BIN"] = before;
    CHECK(after == before_tree, "cmndat: nothing else touched");
    SaveFile check;
    CHECK(check.load((save / "G00" / "CMNDAT.BIN").string(), error) && check.life_coins() == 777,
          "cmndat: loads with the restored coins");

    // Identical: nothing written, no copy made.
    const size_t copies = loose_copies(backups).size();
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error) && plan.identical &&
              !plan.version_mismatch,
          "cmndat identical: plan says identical");
    CHECK(execute_restore(plan, backups.string(), {}, result, error) && !result.changed &&
              contains(result.warning, "coincide"),
          "cmndat identical: no-op");
    CHECK(loose_copies(backups).size() == copies, "cmndat identical: no new copy");
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == backup_bytes, "cmndat identical: unchanged");

    // Invalid backup: refused before anything is written.
    const fs::path bad = backups / "CMNDAT-20261206-111111.BIN";
    auto broken = backup_bytes;
    broken[0x130 + 4] ^= 0xFF;  // inside the zlib payload
    write_file(bad, broken);
    const Tree t1 = tree_of(save);
    CHECK(!plan_restore(bad.string(), false, save.string(), plan, error) &&
              contains(error, "no es un CMNDAT válido"),
          "cmndat invalid: refused");
    CHECK(tree_of(save) == t1 && loose_copies(backups).size() == copies + 1,  // + the bad file
          "cmndat invalid: nothing written");
    write_file(bad, std::vector<uint8_t>(500, 7));
    CHECK(!restore_cmndat(bad.string(), save.string(), backups.string(), result, error),
          "cmndat garbage: refused");
    CHECK(tree_of(save) == t1, "cmndat garbage: save untouched");
}

void test_restore_cmndat_changed() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    const fs::path backups = dir.root / "backups";
    make_small_save(save, 100);
    fs::create_directories(backups);
    const fs::path bin = backups / "CMNDAT-20261206-101010.BIN";
    const auto good = common_with_coins(0x0200017D, 321);
    write_file(bin, good);
    std::string error;
    RestoreResult result;

    // Backup changed between the plan and the execution: refused.
    RestorePlan plan;
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "changed: plan");
    write_file(bin, common_with_coins(0x0200017D, 999));
    const Tree t0 = tree_of(save);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "confirmación"),
          "changed: backup changed after the plan refused");
    CHECK(tree_of(save) == t0 && loose_copies(backups).size() == 1,
          "changed: nothing written (only the backup itself)");
    write_file(bin, good);

    // Backup changed right after it was validated: the validated bytes win.
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "changed: plan 2");
    restore_set_test_hook([&](const std::string& step) {
        if (step == "validated") write_file(bin, common_with_coins(0x0200017D, 4444));
        return true;
    });
    CHECK(execute_restore(plan, backups.string(), {}, result, error),
          "changed: restore with a backup changed after validation");
    restore_set_test_hook(nullptr);
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == good,
          "changed: the bytes validated are the ones written");
    CHECK(!any_temp(save), "changed: no leftovers");

    // The save's CMNDAT changed after validation (game or FTP): the original
    // stays in place, unchanged, and no .old/.tmp is left.
    write_file(save / "G00" / "CMNDAT.BIN", common_with_coins(0x0200017D, 100));
    write_file(bin, good);
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "changed: plan 3");
    const auto modified = common_with_coins(0x0200017D, 101);
    restore_set_test_hook([&](const std::string& step) {
        if (step == "staged") write_file(save / "G00" / "CMNDAT.BIN", modified);
        return true;
    });
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "cambió durante"),
          "changed: current CMNDAT changed during the restore refused");
    restore_set_test_hook(nullptr);
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == modified,
          "changed: the current CMNDAT is left as the game wrote it");
    CHECK(!any_temp(save), "changed: .tmp removed, no .old");

    // Promotion fails (rename of the .tmp): the original goes back.
    write_file(save / "G00" / "CMNDAT.BIN", common_with_coins(0x0200017D, 100));
    const auto original = read_file(save / "G00" / "CMNDAT.BIN");
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "changed: plan 4");
    fsio_inject_path(IoOp::Rename, "CMNDAT.BIN.tmp", EIO);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "el original sigue en su sitio"),
          "promote EIO: refused, original back");
    fsio_reset();
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == original && !any_temp(save),
          "promote EIO: original intact, nothing left");

    // Rename back also fails: the original is kept as .old and the error says so.
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "changed: plan 5");
    // Renames: 1 publishes the previous copy, 2 sets CMNDAT aside, 3 promotes
    // the .tmp, 4 puts the original back. 3 and 4 fail.
    fsio_inject(IoOp::Rename, 3, EIO, 2);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "CMNDAT.BIN.old"),
          "promote + rollback EIO: .old reported");
    fsio_reset();
    CHECK(read_file(save / "G00" / "CMNDAT.BIN.old") == original,
          "promote + rollback EIO: original kept as .old");
    // The editor recovers it on load (existing behaviour).
    SaveFile recovered;
    CHECK(recovered.load((save / "G00" / "CMNDAT.BIN").string(), error) && recovered.recovered(),
          "promote + rollback EIO: .old recovered on load");

    // A pending .old blocks the CMNDAT restore before anything is written.
    write_file(save / "G00" / "CMNDAT.BIN.old", original);
    const Tree t5 = tree_of(save);
    CHECK(!plan_restore(bin.string(), false, save.string(), plan, error) &&
              contains(error, ".old pendiente"),
          "pending .old: refused");
    CHECK(tree_of(save) == t5, "pending .old: untouched");
}

void test_restore_zip_renames() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    const Tree current = tree_of(fx.save);
    std::string error;
    RestorePlan plan;
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "zip: plan");
    CHECK(plan.full && plan.complete && plan.has_manifest && !plan.identical &&
              !plan.version_mismatch,
          "zip: plan fields");
    CHECK(plan.contents.size() == fx.backup_tree.files.size(), "zip: plan lists every file");
    const int zips = count_zips(fx.backups);
    RestoreResult result;
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error), "zip: restore OK");
    if (!error.empty()) std::fprintf(stderr, "zip restore: %s\n", error.c_str());
    CHECK(result.changed && result.temp_dir.empty() && !result.save_missing, "zip: result");
    // Restored folder == ZIP contents (files, empty folder included).
    CHECK(tree_of(fx.save) == fx.backup_tree, "zip: save holds exactly the backup");
    // Current save moved whole to <save>-old-<stamp>, untouched.
    CHECK(!result.previous.empty() && fs::path(result.previous).parent_path() == dir.root &&
              fs::path(result.previous).filename().string().rfind("save-old-", 0) == 0,
          "zip: old folder named <save>-old-<stamp>");
    CHECK(tree_of(result.previous) == current, "zip: old folder is the previous save, intact");
    // No temporary folder left, nothing deleted, no extra ZIP made.
    CHECK(entries_with_prefix(dir.root, "save.restored-").empty(), "zip: no temp folder left");
    CHECK(count_zips(fx.backups) == zips, "zip: no automatic ZIP");
    SaveFile check;
    CHECK(check.load((fx.save / "G00" / "CMNDAT.BIN").string(), error) && check.life_coins() == 500,
          "zip: restored save loads");

    // Same ZIP again: identical, nothing happens (no second -old folder).
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error) && plan.identical,
          "zip identical: plan");
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error) && !result.changed &&
              result.previous.empty(),
          "zip identical: no-op");
    CHECK(entries_with_prefix(dir.root, "save-old-").size() == 1, "zip identical: one -old only");
    CHECK(entries_with_prefix(dir.root, "save.restored-").empty(), "zip identical: no temp");
    CHECK(tree_of(fx.save) == fx.backup_tree, "zip identical: save unchanged");

    // A second real restore picks another -old name (unique), never overwrites.
    write_file(fx.save / "G00" / "STGDAT01.BIN", bytes_of("cambio"));
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error),
          "zip second: restore OK");
    CHECK(entries_with_prefix(dir.root, "save-old-").size() == 2, "zip second: two -old folders");
    CHECK(tree_of(fx.save) == fx.backup_tree, "zip second: save = backup");
}

void test_restore_zip_rename_failures() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    const Tree current = tree_of(fx.save);
    std::string error;
    RestorePlan plan;
    RestoreResult result;

    // Rename 2 (save -> save-old) fails: original intact, temp kept.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r2: plan");
    fsio_inject_path(IoOp::Rename, "/save", EIO);
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "no se ha tocado"),
          "r2: refused");
    fsio_reset();
    CHECK(tree_of(fx.save) == current, "r2: original intact");
    CHECK(entries_with_prefix(dir.root, "save-old-").empty(), "r2: no -old folder");
    CHECK(!result.temp_dir.empty() && contains(error, result.temp_dir) &&
              tree_of(result.temp_dir) == fx.backup_tree,
          "r2: temp folder kept, complete and reported");
    fs::remove_all(result.temp_dir);

    // Rename 3 (temp -> save) fails: rollback puts the original back.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r3: plan");
    restore_set_test_hook([](const std::string& step) {
        if (step == "extracted") fsio_inject(IoOp::Rename, 2, EIO);  // 1: old, 2: new
        return true;
    });
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "se devolvió el save original"),
          "r3: refused with rollback");
    restore_set_test_hook(nullptr);
    fsio_reset();
    CHECK(tree_of(fx.save) == current, "r3: original back in place");
    CHECK(entries_with_prefix(dir.root, "save-old-").empty() && result.previous.empty(),
          "r3: no -old folder left");
    CHECK(!result.temp_dir.empty() && contains(error, result.temp_dir) &&
              tree_of(result.temp_dir) == fx.backup_tree && !result.save_missing,
          "r3: temp folder kept and reported");
    fs::remove_all(result.temp_dir);

    // Rename 3 and the rollback both fail: both paths reported, nothing lost.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r3b: plan");
    restore_set_test_hook([](const std::string& step) {
        if (step == "extracted") fsio_inject(IoOp::Rename, 2, EIO, 2);
        return true;
    });
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error), "r3b: refused");
    restore_set_test_hook(nullptr);
    fsio_reset();
    CHECK(result.save_missing && !fs::exists(fx.save), "r3b: save path empty, reported");
    CHECK(!result.previous.empty() && !result.temp_dir.empty() &&
              contains(error, result.previous) && contains(error, result.temp_dir),
          "r3b: both paths in the error");
    CHECK(tree_of(result.previous) == current, "r3b: original intact in -old");
    CHECK(tree_of(result.temp_dir) == fx.backup_tree, "r3b: restored copy intact in temp");

    // Extraction fails (write error): save untouched, temp kept and reported.
    fs::rename(result.previous, fx.save);
    fs::remove_all(result.temp_dir);
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "ex: plan");
    fsio_inject(IoOp::Write, 2, ENOSPC);
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "se conserva"),
          "ex: extraction failure refused");
    fsio_reset();
    CHECK(tree_of(fx.save) == current, "ex: save untouched");
    CHECK(!result.temp_dir.empty() && fs::exists(result.temp_dir), "ex: temp kept");
}

void test_restore_zip_rejections() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    const fs::path backups = dir.root / "backups";
    make_small_save(save, 100);
    fs::create_directories(backups);
    const auto common = common_with_coins(0x0200017D, 9);
    const Tree before = tree_of(save);
    std::string error;
    RestorePlan plan;
    RestoreResult result;
    auto nothing_written = [&](const char* what) {
        CHECK(tree_of(save) == before, what);
        CHECK(entries_with_prefix(dir.root, "save.restored-").empty() &&
                  entries_with_prefix(dir.root, "save-old-").empty(),
              what);
    };
    const std::vector<std::pair<std::string, std::string>> bad_names = {
        {"../escape.BIN", "insegura"},       {"/abs/x.BIN", "insegura"},
        {"G00/../../x.BIN", "insegura"},     {"G00\\x.BIN", "insegura"},
        {"S00/./x.BIN", "insegura"},
    };
    int n = 0;
    for (const auto& [name, why] : bad_names) {
        const fs::path zip = backups / ("save-20260101-00000" + std::to_string(n++) + ".zip");
        make_zip(zip, {{"G00/CMNDAT.BIN", common}, {"S00/SYDAT.BIN", bytes_of("s")},
                       {name, bytes_of("x")}});
        CHECK(!restore_full_zip(zip.string(), save.string(), backups.string(), result, error) &&
                  (contains(error, why) || contains(error, "no es válido")),
              ("zip rejected: " + name).c_str());
        nothing_written(("nothing written: " + name).c_str());
    }
    // Duplicates (exact and case-insensitive).
    for (const auto& dup : std::vector<std::string>{"G00/CMNDAT.BIN", "g00/cmndat.bin"}) {
        const fs::path zip = backups / ("save-20260102-00000" + std::to_string(n++) + ".zip");
        make_zip(zip, {{"G00/CMNDAT.BIN", common}, {"S00/SYDAT.BIN", bytes_of("s")},
                       {dup, common}});
        CHECK(!plan_restore(zip.string(), true, save.string(), plan, error) &&
                  (contains(error, "duplicada") || contains(error, "no es válido")),
              ("zip duplicate rejected: " + dup).c_str());
        nothing_written("duplicate: nothing written");
    }
    // Without S00, without CMNDAT, or with an invalid CMNDAT.
    const fs::path no_s00 = backups / "save-20260103-000000.zip";
    make_zip(no_s00, {{"G00/CMNDAT.BIN", common}});
    CHECK(!plan_restore(no_s00.string(), true, save.string(), plan, error) &&
              contains(error, "S00"),
          "zip without S00 rejected");
    const fs::path no_common = backups / "save-20260103-000001.zip";
    make_zip(no_common, {{"S00/SYDAT.BIN", bytes_of("s")}});
    CHECK(!plan_restore(no_common.string(), true, save.string(), plan, error) &&
              contains(error, "CMNDAT"),
          "zip without CMNDAT rejected");
    const fs::path bad_common = backups / "save-20260103-000002.zip";
    make_zip(bad_common, {{"G00/CMNDAT.BIN", std::vector<uint8_t>(600, 3)},
                          {"S00/SYDAT.BIN", bytes_of("s")}});
    CHECK(!plan_restore(bad_common.string(), true, save.string(), plan, error) &&
              contains(error, "no es válido"),
          "zip with invalid CMNDAT rejected");
    nothing_written("invalid zips: nothing written");

    // Manifest that does not match the ZIP.
    const fs::path lying = backups / "save-20260103-000003.zip";
    make_zip(lying, {{"G00/CMNDAT.BIN", common}, {"S00/SYDAT.BIN", bytes_of("s")},
                     {kBackupManifest, bytes_of("PokoEdit backup\nformat: 2\ncomplete: yes\n"
                                                "file: 1 00000000 G00/CMNDAT.BIN\n")}});
    CHECK(!plan_restore(lying.string(), true, save.string(), plan, error) &&
              contains(error, "manifiesto"),
          "zip with a lying manifest rejected");
    nothing_written("lying manifest: nothing written");

    // Version change needs consent (X); with it, the ZIP restores.
    const fs::path other = backups / "save-20260103-000004.zip";
    make_zip(other, {{"G00/CMNDAT.BIN", wrap(0x02000046, payload_for(*save_layout_for(0x02000046)), 0)},
                     {"S00/SYDAT.BIN", bytes_of("s")}});
    CHECK(plan_restore(other.string(), true, save.string(), plan, error) && plan.version_mismatch,
          "zip other version: mismatch");
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "otra versión"),
          "zip other version: refused without consent");
    nothing_written("version: nothing written");
    RestoreOptions consent;
    consent.allow_version_change = true;
    CHECK(execute_restore(plan, backups.string(), consent, result, error) && result.changed,
          "zip other version: restored with consent");
    CHECK(tree_of(result.previous) == before, "zip other version: previous kept in -old");
}

void test_restore_into_broken_save() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    // Corrupt CMNDAT: ZIP restore needs consent; CMNDAT missing: no consent.
    write_file(fx.save / "G00" / "CMNDAT.BIN", std::vector<uint8_t>(500, 7));
    std::string error;
    RestoreResult result;
    CHECK(!restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error) &&
              contains(error, "confirma con X"),
          "broken: corrupt CMNDAT needs explicit consent");
    RestoreOptions consent;
    consent.allow_version_change = true;
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error,
                           consent) &&
              tree_of(fx.save) == fx.backup_tree,
          "broken: restored with consent");
    fs::remove(fx.save / "G00" / "CMNDAT.BIN");
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error) &&
              tree_of(fx.save) == fx.backup_tree,
          "broken: restore over a save without CMNDAT");
}

// A restore journal left by 0.4/0.5: the folder it names is locked, nothing
// is resolved or removed, other folders work.
void test_legacy_journal() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    const fs::path journal = fx.backups / kRestoreJournal;
    const std::string text = "PokoEdit restore journal 2\ntxn: 20261206-101010-abcdef01\nsave: " +
                             fx.save.string() + "/./\nsource: x\nkind: zip\nend\n";
    write_file(journal, bytes_of(text));
    const Tree before = tree_of(fx.save);
    const auto journal_bytes = read_file(journal);
    const int zips = count_zips(fx.backups);

    const LegacyJournal legacy = legacy_journal_check(fx.backups.string());
    CHECK(legacy.present && legacy.readable, "legacy: detected and readable");
    CHECK(legacy_journal_blocks(legacy, fx.save.string()), "legacy: blocks its folder (./)");
    CHECK(!legacy_journal_blocks(legacy, (dir.root / "other").string()),
          "legacy: other folders not blocked");

    std::string error, zip;
    RestoreResult result;
    RestorePlan plan;
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "legacy: plan works");
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "0.4/0.5"),
          "legacy: ZIP restore refused");
    const fs::path bin = fx.backups / "CMNDAT-20261206-121212.BIN";
    write_file(bin, common_with_coins(0x0200017D, 42));
    CHECK(!restore_cmndat(bin.string(), fx.save.string(), fx.backups.string(), result, error) &&
              contains(error, "0.4/0.5"),
          "legacy: CMNDAT restore refused");
    CHECK(!backup_full_save(fx.save.string(), fx.backups.string(), zip, error) &&
              contains(error, "0.4/0.5"),
          "legacy: full backup refused");
    CHECK(tree_of(fx.save) == before, "legacy: save intact");
    CHECK(read_file(journal) == journal_bytes, "legacy: journal untouched");
    CHECK(count_zips(fx.backups) == zips, "legacy: no zip written");
    CHECK(entries_with_prefix(dir.root, "save-old-").empty() &&
              entries_with_prefix(dir.root, "save.restored-").empty(),
          "legacy: no folders created");

    // Unreadable/unknown journal: blocks every folder.
    write_file(journal, bytes_of("garbage"));
    const LegacyJournal unknown = legacy_journal_check(fx.backups.string());
    CHECK(unknown.present && !unknown.readable &&
              legacy_journal_blocks(unknown, (dir.root / "other").string()),
          "legacy: unreadable journal blocks everything");
    CHECK(read_file(journal) == bytes_of("garbage"), "legacy: unreadable journal untouched");

    // No journal: nothing blocked.
    fs::remove(journal);
    const LegacyJournal none = legacy_journal_check(fx.backups.string());
    CHECK(!none.present && !legacy_journal_blocks(none, fx.save.string()), "legacy: none");
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error),
          "legacy: restore works once the journal is gone");
}

// The real test save: full backup, restore of that ZIP over an edited copy.
void test_restore_real_save() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    if (!copy_test_save(save)) {
        std::printf("test-save not available, skipping real-save restore test\n");
        return;
    }
    const fs::path backups = dir.root / "backups";
    std::string zip, error;
    CHECK(backup_full_save(save.string(), backups.string(), zip, error), "real: full backup");
    const Tree original = tree_of(save);
    SaveFile edit;
    std::string bak;
    CHECK(edit.load((save / "G00" / "CMNDAT.BIN").string(), error), "real: load");
    if (edit.life_coins_editable()) edit.set_life_coins(edit.life_coins() + 1);
    else edit.item(0).set_item(1, 1);
    edit.mark_dirty();
    CHECK(edit.save(backups.string(), bak, error), "real: edit saved");
    RestoreResult result;
    CHECK(restore_full_zip(zip, save.string(), backups.string(), result, error), "real: restore");
    CHECK(tree_of(save) == original, "real: save back to the original bytes");
    CHECK(!result.previous.empty() && fs::exists(result.previous), "real: edited copy kept in -old");
}

void test_folder_identity() {
    CHECK(normalize_save_folder("sdmc:/a/./b//c/") == "sdmc:/a/b/c", "norm: . and //");
    CHECK(normalize_save_folder("sdmc:/a/x/../b") == "sdmc:/a/b", "norm: ..");
    CHECK(normalize_save_folder("sdmc:/..") == "sdmc:/", "norm: never above the root");
    CHECK(normalize_save_folder("sdmc:/") == "sdmc:/", "norm: root");
    CHECK(normalize_save_folder("/tmp/x/") == "/tmp/x", "norm: host path");
    CHECK(same_save_folder("sdmc:/A/./save", "SDMC:/a/save/"), "norm: same folder");
}

// ------------------------------------------------------ review 8 (0.7.0)

// The final read-back after both renames fails: Warning (not Ok), -old kept
// and named, never an error-free "done".
void test_r8_zip_final_unverified() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    const Tree current = tree_of(fx.save);
    std::string error;
    RestorePlan plan;
    RestoreResult result;

    // Verified restore: Ok.
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error) &&
              result.status == RestoreStatus::Ok && result.warning.empty(),
          "r8 final: a verified restore is Ok");
    fs::remove_all(fx.save);
    fs::rename(result.previous, fx.save);
    CHECK(tree_of(fx.save) == current, "r8 final: fixture back");

    // A file differs after the swap.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 final: plan");
    restore_set_test_hook([&](const std::string& step) {
        if (step == "verify") write_file(fx.save / "S00" / "SYDAT.BIN", bytes_of("alterado"));
        return true;
    });
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error), "r8 final: swapped");
    restore_set_test_hook(nullptr);
    CHECK(result.changed && result.status == RestoreStatus::Warning,
          "r8 final: Warning, not Ok");
    CHECK(contains(result.warning, "integridad NO") && contains(result.warning, result.previous) &&
              contains(result.warning, "no lo borres"),
          "r8 final: warning names -old and asks to keep it");
    CHECK(tree_of(result.previous) == current, "r8 final: -old intact");
    fs::remove_all(fx.save);
    fs::rename(result.previous, fx.save);

    // The restored CMNDAT is unreadable after the swap: Warning too.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 final: plan 2");
    restore_set_test_hook([&](const std::string& step) {
        if (step == "verify") write_file(fx.save / "G00" / "CMNDAT.BIN", std::vector<uint8_t>(600, 1));
        return true;
    });
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error) &&
              result.status == RestoreStatus::Warning && contains(result.warning, "CMNDAT"),
          "r8 final: invalid CMNDAT after swap is a Warning");
    restore_set_test_hook(nullptr);
    CHECK(tree_of(result.previous) == current, "r8 final: -old intact (2)");

    // A missing empty folder after the swap: Warning.
    fs::remove_all(fx.save);
    fs::rename(result.previous, fx.save);
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 final: plan 3");
    restore_set_test_hook([&](const std::string& step) {
        if (step == "verify") fs::remove(fx.save / "S00" / "vacia");
        return true;
    });
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error) &&
              result.status == RestoreStatus::Warning && contains(result.warning, "vacia"),
          "r8 final: missing folder after swap is a Warning");
    restore_set_test_hook(nullptr);
}

// 0.4/0.5 journals: CRLF names the right folder; truncated, repeated or
// unknown ones block every folder; nothing is touched.
void test_r8_legacy_journal_strict() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    // The interrupted-promotion state that an ordinary load would recover.
    fs::rename(fx.save / "G00" / "CMNDAT.BIN", fx.save / "G00" / "CMNDAT.BIN.old");
    const fs::path journal = fx.backups / kRestoreJournal;
    const std::string other = (dir.root / "otra").string();
    const Tree before = tree_of(fx.save);
    std::string error, zip;
    RestoreResult result;

    auto blocked_untouched = [&](const std::string& text, bool all, const char* what) {
        write_file(journal, bytes_of(text));
        const auto jbytes = read_file(journal);
        const LegacyJournal j = legacy_journal_check(fx.backups.string());
        CHECK(j.present, what);
        CHECK(legacy_journal_blocks(j, fx.save.string()), what);
        CHECK(legacy_journal_blocks(j, other) == all, what);
        CHECK(!backup_full_save(fx.save.string(), fx.backups.string(), zip, error) &&
                  contains(error, "0.4/0.5"),
              what);
        CHECK(!restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result,
                                error),
              what);
        CHECK(tree_of(fx.save) == before, what);
        CHECK(read_file(journal) == jbytes, what);
    };
    const std::string save = fx.save.string();
    // CRLF: readable, names this folder only.
    blocked_untouched("PokoEdit restore journal 2\r\ntxn: t\r\nsave: " + save + "\r\nend\r\n", false,
                      "r8 journal: CRLF blocks its folder");
    CHECK(legacy_journal_check(fx.backups.string()).save_dir == save, "r8 journal: CRLF stripped");
    // Truncated save line (no newline): unreadable, blocks everything.
    blocked_untouched("PokoEdit restore journal 2\ntxn: t\nsave: " + save.substr(0, save.size() - 3),
                      true, "r8 journal: truncated save line blocks all");
    // Truncated after a complete save line: still not trusted.
    blocked_untouched("PokoEdit restore journal 1\nsave: " + save + "\nop: ren", true,
                      "r8 journal: truncated tail blocks all");
    // Two save lines, empty save, unknown format.
    blocked_untouched("PokoEdit restore journal 2\nsave: " + save + "\nsave: " + other + "\n", true,
                      "r8 journal: two save lines block all");
    blocked_untouched("PokoEdit restore journal 2\nsave: \n", true, "r8 journal: empty save");
    blocked_untouched("PokoEdit restore journal 3\nsave: " + save + "\n", true,
                      "r8 journal: unknown format blocks all");
    blocked_untouched("PokoEdit restore journal 1\nsave: relativo/x\n", true,
                      "r8 journal: relative folder blocks all");

    // Well formed, other folder: this one is free, the other is blocked.
    write_file(journal, bytes_of("PokoEdit restore journal 1\nsave: " + other + "\n"));
    const auto jbytes = read_file(journal);
    const LegacyJournal j = legacy_journal_check(fx.backups.string());
    CHECK(j.readable && legacy_journal_blocks(j, other) && !legacy_journal_blocks(j, save),
          "r8 journal: other folder blocks only that folder");
    CHECK(read_file(journal) == jbytes && tree_of(fx.save) == before,
          "r8 journal: other folder, nothing touched");
}

// The destination changes after the confirmation: refused, nothing moved.
void test_r8_destination_changed() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    std::string error;
    RestorePlan plan;
    RestoreResult result;

    // Changed before executing (same CMNDAT, another zone).
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 dest: plan");
    write_file(fx.save / "G00" / "STGDAT09.BIN", bytes_of("zona reescrita por el juego"));
    Tree changed = tree_of(fx.save);
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "confirmación"),
          "r8 dest: STGDAT changed after the confirmation refused");
    CHECK(tree_of(fx.save) == changed && entries_with_prefix(dir.root, "save-old-").empty() &&
              entries_with_prefix(dir.root, "save.restored-").empty(),
          "r8 dest: nothing written");

    // A new top-level name or empty folder also counts.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 dest: plan 2");
    fs::create_directories(fx.save / "S00" / "nueva");
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error),
          "r8 dest: new folder refused");
    fs::remove(fx.save / "S00" / "nueva");

    // Changed during the extraction (before the swap): refused, temp kept.
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error), "r8 dest: plan 3");
    restore_set_test_hook([&](const std::string& step) {
        if (step == "extracted") write_file(fx.save / "S00" / "SYDAT.BIN", bytes_of("nuevo"));
        return true;
    });
    CHECK(!execute_restore(plan, fx.backups.string(), {}, result, error) &&
              contains(error, "cambió desde la confirmación"),
          "r8 dest: change during extraction refused");
    restore_set_test_hook(nullptr);
    changed = tree_of(fx.save);
    CHECK(read_file(fx.save / "S00" / "SYDAT.BIN") == bytes_of("nuevo") &&
              entries_with_prefix(dir.root, "save-old-").empty() && result.previous.empty(),
          "r8 dest: save not swapped");
    CHECK(!result.temp_dir.empty() && tree_of(result.temp_dir) == fx.backup_tree &&
              contains(error, result.temp_dir),
          "r8 dest: temp kept and reported");
}

// CMNDAT rollback: the principal must end verified, or recovery.
void test_r8_cmndat_rollback() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    const fs::path backups = dir.root / "backups";
    make_small_save(save, 100);
    fs::create_directories(backups);
    const fs::path bin = backups / "CMNDAT-20261206-101010.BIN";
    write_file(bin, common_with_coins(0x0200017D, 321));
    const fs::path common = save / "G00" / "CMNDAT.BIN";
    const auto original = read_file(common);
    std::string error;
    RestorePlan plan;
    RestoreResult result;
    // The staged .tmp is replaced after set_aside: the promoted file differs.
    auto corrupt_tmp = [&](const std::string& step) {
        if (step == "set_aside") write_file(save / "G00" / "CMNDAT.BIN.tmp", common_with_coins(0x0200017D, 5555));
        return true;
    };

    // Removing the promoted file fails, put_back works (rename over it): the
    // original is back and verified, no recovery.
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "r8 rb: plan");
    restore_set_test_hook(corrupt_tmp);
    fsio_inject_path(IoOp::Remove, "G00/CMNDAT.BIN", EIO);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "se devolvió el original (verificado)") && !result.recovery,
          "r8 rb: remove fails, original put back verified");
    fsio_reset();
    restore_set_test_hook(nullptr);
    CHECK(read_file(common) == original, "r8 rb: original in place");

    // Remove and put_back both fail: the unverified promoted file stays,
    // the original is in .old (verified) -> recovery.
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "r8 rb: plan 2");
    restore_set_test_hook(corrupt_tmp);
    fsio_inject_path(IoOp::Remove, "G00/CMNDAT.BIN", EIO);
    fsio_inject_path(IoOp::Rename, "CMNDAT.BIN.old", EIO);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error), "r8 rb: refused 2");
    fsio_reset();
    restore_set_test_hook(nullptr);
    CHECK(result.recovery && contains(error, "no está verificado") &&
              contains(error, "CMNDAT.BIN.old") && contains(error, "modo recuperación"),
          "r8 rb: retire fails -> recovery, verified .old named");
    CHECK(read_file(save / "G00" / "CMNDAT.BIN.old") == original, "r8 rb: original kept in .old");
    fs::remove(common);
    fs::rename(save / "G00" / "CMNDAT.BIN.old", common);

    // Promoted removed, put_back fails: principal absent -> recovery.
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "r8 rb: plan 3");
    restore_set_test_hook(corrupt_tmp);
    fsio_inject_path(IoOp::Rename, "CMNDAT.BIN.old", EIO);
    CHECK(!execute_restore(plan, backups.string(), {}, result, error), "r8 rb: refused 3");
    fsio_reset();
    restore_set_test_hook(nullptr);
    CHECK(result.recovery && contains(error, "no existe") && !fs::exists(common) &&
              read_file(save / "G00" / "CMNDAT.BIN.old") == original,
          "r8 rb: principal absent -> recovery, original in .old");
    CHECK(!result.previous.empty() && read_file(result.previous) == original &&
              contains(error, result.previous),
          "r8 rb: verified previous copy named");
}

// A 0-byte CMNDAT can be repaired with a loose backup after X.
void test_r8_cmndat_zero_bytes() {
    TestDir dir;
    const fs::path save = dir.root / "save";
    const fs::path backups = dir.root / "backups";
    make_small_save(save, 100);
    fs::create_directories(backups);
    const auto good = common_with_coins(0x0200017D, 4321);
    const fs::path bin = backups / "CMNDAT-20261206-101010.BIN";
    write_file(bin, good);
    write_file(save / "G00" / "CMNDAT.BIN", {});
    std::string error;
    RestorePlan plan;
    RestoreResult result;
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error), "r8 zero: plan");
    CHECK(plan.current_present && plan.current_size == 0 && plan.version_mismatch &&
              plan.current_state == CurrentCommon::Corrupt,
          "r8 zero: needs consent");
    CHECK(plan.needed_bytes == good.size() + 1024u * 1024u,
          "r8 zero: space = current + incoming + margin");
    CHECK(!execute_restore(plan, backups.string(), {}, result, error) &&
              contains(error, "confirma con X"),
          "r8 zero: refused without X");
    RestoreOptions consent;
    consent.allow_version_change = true;
    CHECK(execute_restore(plan, backups.string(), consent, result, error) &&
              result.status == RestoreStatus::Ok,
          "r8 zero: repaired with X");
    if (!error.empty()) std::fprintf(stderr, "zero: %s\n", error.c_str());
    CHECK(read_file(save / "G00" / "CMNDAT.BIN") == good && !any_temp(save),
          "r8 zero: backup in place, no leftovers");
    CHECK(!result.previous.empty() && fs::exists(result.previous) &&
              fs::file_size(result.previous) == 0,
          "r8 zero: empty previous copy kept, verified");

    // Space for a normal CMNDAT restore: current + incoming + margin.
    write_file(save / "G00" / "CMNDAT.BIN", common_with_coins(0x0200017D, 1));
    const auto now = read_file(save / "G00" / "CMNDAT.BIN");
    CHECK(plan_restore(bin.string(), false, save.string(), plan, error) &&
              plan.needed_bytes == now.size() + good.size() + 1024u * 1024u,
          "r8 zero: normal space estimate");
}

// Partial ZIP: the plan says what happens to zones; an extra empty folder
// is not a no-op.
void test_r8_partial_zip_and_empty_dirs() {
    TestDir dir;
    ZipFixture fx;
    make_zip_fixture(fx, dir.root);
    const fs::path partial = fx.backups / "save-20260105-000000.zip";
    make_zip(partial, {{"G00/CMNDAT.BIN", common_with_coins(0x0200017D, 77)},
                       {"S00/SYDAT.BIN", bytes_of("s")}});
    std::string error;
    RestorePlan plan;
    RestoreResult result;
    CHECK(plan_restore(partial.string(), true, fx.save.string(), plan, error) && !plan.complete,
          "r8 partial: plan not complete");
    bool note = false;
    for (const std::string& n : plan.notes)
        if (contains(n, "ZIP parcial") && contains(n, "-old") && contains(n, "zonas")) note = true;
    CHECK(note, "r8 partial: note explains zones and -old");
    const Tree before = tree_of(fx.save);
    CHECK(execute_restore(plan, fx.backups.string(), {}, result, error) &&
              result.status == RestoreStatus::Ok,
          "r8 partial: restored");
    CHECK(!fs::exists(fx.save / "G00" / "STGDAT01.BIN") && tree_of(result.previous) == before,
          "r8 partial: zones only in -old");

    // Extra empty folder: not identical.
    CHECK(restore_full_zip(fx.zip.string(), fx.save.string(), fx.backups.string(), result, error),
          "r8 dirs: full restore");
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error) && plan.identical,
          "r8 dirs: identical");
    fs::create_directories(fx.save / "S00" / "sobra");
    CHECK(plan_restore(fx.zip.string(), true, fx.save.string(), plan, error) && !plan.identical,
          "r8 dirs: extra empty folder is not a no-op");
}

}  // namespace

int main() {
    // First, so the peak-RSS baseline is not inflated by other tests.
    test_large_zip_streaming();
    test_201_roundtrip();
    test_noop_save();
    test_unknown_version();
    test_104_layout();
    test_invalid_name();
    test_fingerprint();
    test_disk_unchanged();
    test_disk_state_after_throw();
    test_recover_old();
    test_unreadable_primary_with_old();
    test_growth_and_shrink();
    test_real_save_backup();
    test_names_mixed();
    test_invalid_utf8_names();
    test_stale_old_aborts();
    test_zip_backup();
    test_manifest_language_independent();
    test_logging();
    test_zip_names();
    test_deflate_sizes();
    test_backup_hardening();
    test_save_fsync_errors();
    test_name_roundtrip_no_write();
    test_zip_limits();
    test_r6_save_stray_old();
    test_r6_manifest_duplicate_complete();
    test_folder_identity();
    test_restore_cmndat_simple();
    test_restore_cmndat_changed();
    test_restore_zip_renames();
    test_restore_zip_rename_failures();
    test_restore_zip_rejections();
    test_restore_into_broken_save();
    test_legacy_journal();
    test_restore_real_save();
    test_r8_zip_final_unverified();
    test_r8_legacy_journal_strict();
    test_r8_destination_changed();
    test_r8_cmndat_rollback();
    test_r8_cmndat_zero_bytes();
    test_r8_partial_zip_and_empty_dirs();
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all host tests passed\n");
    return 0;
}
