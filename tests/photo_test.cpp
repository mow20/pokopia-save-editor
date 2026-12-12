// Host tests for src/photo.cpp (G00/SCSHDAT.BIN photo ops).
// Build with the vendored zlib sources; see tests/run-photo-tests.sh.
//
// The mandatory tests build a minimal valid SCSHDAT in memory (header, zlib
// payload of exactly kPhotoDataSize bytes with the pool trailers and a few
// JPEG-like entries), so load/reset/write/save/rollback/disk_unchanged, the
// recovery paths and the .old handling always run. The private save under
// test-save/ is an optional integration check: absent files skip it, present
// files that cannot be read fail the suite.

#include "photo.hpp"

#include "fsio.hpp"

#include <zlib.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <new>
#include <string>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
int g_synthetic_checks = 0;
int g_real_checks = 0;
bool g_real_mode = false;

#define CHECK(condition, message)                                           \
    do {                                                                    \
        if (g_real_mode) {                                                  \
            ++g_real_checks;                                                \
        } else {                                                            \
            ++g_synthetic_checks;                                           \
        }                                                                   \
        if (!(condition)) {                                                 \
            std::fprintf(stderr, "FAIL %s (line %d)\n", message, __LINE__); \
            ++g_failures;                                                   \
        }                                                                   \
    } while (0)

constexpr size_t kCmndatHeader = 0x130;
constexpr size_t kPhotoHistoryOffset = 0x467E5E;  // CMNDAT 0x0200017D payload
constexpr int kSynJpegSize = 32;                 // FFD8 ... FFD9

// Payload layout of a synthetic SCSHDAT (same constants as src/photo.cpp).
constexpr size_t kSynMetadata = static_cast<size_t>(kPhotoSlotCount) * 4;
constexpr size_t kSynEntries =
    kSynMetadata + static_cast<size_t>(kPhotoSlotCount) * kPhotoEntrySize;
constexpr size_t kSynPool = kSynEntries + 8;
constexpr size_t kSynPoolLength = static_cast<size_t>(kPhotoSlotCount) * kPhotoImageSize;

void put_u32(std::vector<uint8_t>& data, size_t offset, uint32_t value) {
    data[offset] = static_cast<uint8_t>(value);
    data[offset + 1] = static_cast<uint8_t>(value >> 8);
    data[offset + 2] = static_cast<uint8_t>(value >> 16);
    data[offset + 3] = static_cast<uint8_t>(value >> 24);
}

uint32_t get_u32(const std::vector<uint8_t>& data, size_t offset) {
    return static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) |
           (static_cast<uint32_t>(data[offset + 2]) << 16) |
           (static_cast<uint32_t>(data[offset + 3]) << 24);
}

void write_u64(uint8_t* data, uint64_t value) {
    for (int i = 0; i < 8; ++i) data[i] = static_cast<uint8_t>(value >> (8 * i));
}

std::vector<uint8_t> read_file(const fs::path& path) {
    FILE* file = std::fopen(path.string().c_str(), "rb");
    if (!file) return {};
    std::fseek(file, 0, SEEK_END);
    long size = std::ftell(file);
    std::rewind(file);
    std::vector<uint8_t> data(static_cast<size_t>(size > 0 ? size : 0));
    if (std::fread(data.data(), 1, data.size(), file) != data.size()) {
        std::fclose(file);
        return {};
    }
    std::fclose(file);
    return data;
}

void write_file(const fs::path& path, const std::vector<uint8_t>& data) {
    FILE* file = std::fopen(path.string().c_str(), "wb");
    if (!file) {
        std::fprintf(stderr, "cannot write %s\n", path.string().c_str());
        std::exit(2);
    }
    std::fwrite(data.data(), 1, data.size(), file);
    if (std::fclose(file) != 0) {
        std::fprintf(stderr, "cannot close %s\n", path.string().c_str());
        std::exit(2);
    }
}

std::vector<uint8_t> inflate_all(const uint8_t* data, size_t size) {
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) return {};
    zs.next_in = const_cast<Bytef*>(data);
    zs.avail_in = static_cast<uInt>(size);
    std::vector<uint8_t> out;
    uint8_t chunk[65536];
    int ret = Z_OK;
    while (ret == Z_OK) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        ret = inflate(&zs, Z_NO_FLUSH);
        out.insert(out.end(), chunk, chunk + (sizeof(chunk) - zs.avail_out));
    }
    inflateEnd(&zs);
    return ret == Z_STREAM_END ? out : std::vector<uint8_t>();
}

std::vector<uint8_t> cmndat_payload(const fs::path& path) {
    const std::vector<uint8_t> file = read_file(path);
    if (file.size() < kCmndatHeader) return {};
    const uint32_t length = get_u32(file, 0x10);
    if (length <= kCmndatHeader || length > file.size()) return {};
    return inflate_all(file.data() + kCmndatHeader, length - kCmndatHeader);
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

// --- Synthetic SCSHDAT ---------------------------------------------------

std::vector<uint8_t> synthetic_payload() {
    std::vector<uint8_t> payload(kPhotoDataSize, 0);
    // Every entry starts empty (first u64 all 0xFF), like an unused album.
    for (int i = 0; i < kPhotoSlotCount; ++i) {
        uint8_t* entry =
            payload.data() + kSynMetadata + static_cast<size_t>(i) * kPhotoEntrySize;
        std::memset(entry, 0xFF, 8);
    }
    struct Spec {
        uint32_t op;
        int slot;
        uint8_t kind;
        uint8_t fill;
    };
    // Op 61 keeps two photos (kinds 1 and 4, slot order 10 then 11); op 3 one.
    const Spec spec[] = {{61, 10, 1, 0x11}, {61, 11, 4, 0x22}, {3, 20, 1, 0x33}};
    for (int i = 0; i < 3; ++i) {
        const size_t slot = static_cast<size_t>(spec[i].slot);
        put_u32(payload, slot * 4, static_cast<uint32_t>(kSynJpegSize));
        uint8_t* jpeg = payload.data() + kSynPool + slot * kPhotoImageSize;
        jpeg[0] = 0xFF;
        jpeg[1] = 0xD8;
        std::memset(jpeg + 2, spec[i].fill, static_cast<size_t>(kSynJpegSize) - 4);
        jpeg[kSynJpegSize - 2] = 0xFF;
        jpeg[kSynJpegSize - 1] = 0xD9;
        uint8_t* entry =
            payload.data() + kSynMetadata + static_cast<size_t>(i) * kPhotoEntrySize;
        write_u64(entry, slot);
        put_u32(payload, kSynMetadata + static_cast<size_t>(i) * kPhotoEntrySize + 20, spec[i].op);
        payload[kSynMetadata + static_cast<size_t>(i) * kPhotoEntrySize + 24] = 0;
        payload[kSynMetadata + static_cast<size_t>(i) * kPhotoEntrySize + 25] = spec[i].kind;
    }
    // Pool trailers the loader checks: used length, high-water <= slot size,
    // and the 256000-byte slot size itself.
    write_u64(payload.data() + kSynEntries, kSynPoolLength);
    write_u64(payload.data() + kSynPool + kSynPoolLength, 1000);
    write_u64(payload.data() + kSynPool + kSynPoolLength + 8, kPhotoImageSize);
    return payload;
}

std::vector<uint8_t> compress_stream(const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out(kPhotoHeaderSize, 0);
    z_stream zs{};
    if (deflateInit(&zs, Z_BEST_COMPRESSION) != Z_OK) {
        std::fprintf(stderr, "deflateInit failed\n");
        std::exit(2);
    }
    zs.next_in = const_cast<Bytef*>(payload.data());
    zs.avail_in = static_cast<uInt>(payload.size());
    std::vector<uint8_t> chunk(64 * 1024);
    int ret = Z_OK;
    while (ret != Z_STREAM_END) {
        zs.next_out = chunk.data();
        zs.avail_out = static_cast<uInt>(chunk.size());
        ret = deflate(&zs, Z_FINISH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            std::fprintf(stderr, "deflate failed\n");
            std::exit(2);
        }
        out.insert(out.end(), chunk.data(), chunk.data() + (chunk.size() - zs.avail_out));
    }
    deflateEnd(&zs);
    return out;
}

std::vector<uint8_t> synthetic_file() {
    std::vector<uint8_t> file = compress_stream(synthetic_payload());
    put_u32(file, 0, 0x31227687);
    put_u32(file, 4, 0x04000006);
    put_u32(file, 8, 0x40001);
    put_u32(file, 0x0C, 0);
    put_u32(file, 0x10, static_cast<uint32_t>(file.size()));
    return file;
}

// --- Fixtures ------------------------------------------------------------

struct TestDir {
    fs::path root;
    TestDir() {
        static int counter = 0;
        root = fs::temp_directory_path() /
               ("pokoedit-photo-" + std::to_string(getpid()) + "-" +
                std::to_string(++counter));
        fs::remove_all(root);
        fs::create_directories(root / "G00");
    }
    ~TestDir() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    fs::path photo() const { return root / "G00" / "SCSHDAT.BIN"; }
    fs::path backups() const { return root / "backups"; }
};

// A synthetic album plus the 128-byte history the app would pass in.
struct Synth {
    TestDir dir;
    ScreenshotSave shot;
    std::vector<uint8_t> original;
    std::vector<uint8_t> history = std::vector<uint8_t>(kPhotoHistorySize, 0);
    bool ok = false;

    explicit Synth(size_t pad = 0) {
        original = synthetic_file();
        if (pad) original.resize(original.size() + pad, 0);
        write_file(dir.photo(), original);
        history[61] = 1;
        history[3] = 1;
        std::string error;
        ok = shot.load(dir.photo().string(), error);
        if (!ok) std::fprintf(stderr, "synthetic load: %s\n", error.c_str());
    }
};

const fs::path kPhotoSource = fs::path("test-save") / "G00" / "SCSHDAT.BIN";
const fs::path kCommonSource = fs::path("test-save") / "G00" / "CMNDAT.BIN";
const fs::path kV300PhotoSource = fs::path("testsave-v3") / "G00" / "SCSHDAT.BIN";
const fs::path kV300CommonSource = fs::path("testsave-v3") / "G00" / "CMNDAT.BIN";
constexpr size_t kV300PhotoHistoryOffset = 0x4727A7;

// A copy of the real file plus its PhotoHistory, as the app would load them.
struct Fixture {
    TestDir dir;
    ScreenshotSave shot;
    std::vector<uint8_t> original;
    std::vector<uint8_t> history = std::vector<uint8_t>(kPhotoHistorySize, 0);
    bool ok = false;

    Fixture() {
        std::error_code ignored;
        fs::copy_file(kPhotoSource, dir.photo(), ignored);
        original = read_file(dir.photo());
        std::string error;
        if (!shot.load(dir.photo().string(), error)) {
            std::fprintf(stderr, "real fixture load: %s\n", error.c_str());
            return;
        }
        const std::vector<uint8_t> payload = cmndat_payload(kCommonSource);
        if (payload.size() >= kPhotoHistoryOffset + kPhotoHistorySize) {
            std::memcpy(history.data(), payload.data() + kPhotoHistoryOffset, kPhotoHistorySize);
        } else {
            history[61] = 1;
        }
        ok = true;
    }
};

std::vector<std::vector<uint8_t>> entry_snapshot(const ScreenshotSave& shot) {
    std::vector<std::vector<uint8_t>> out;
    for (const PhotoEntry& entry : shot.entries()) {
        out.emplace_back(entry.bytes, entry.bytes + kPhotoEntrySize);
    }
    return out;
}

// --- Synthetic tests -----------------------------------------------------

void test_synthetic_layout() {
    Synth fx;
    CHECK(fx.ok, "syn: load");
    if (!fx.ok) return;
    CHECK(fx.shot.entries().size() == static_cast<size_t>(kPhotoSlotCount), "syn: 187 entries");
    CHECK(fx.shot.photos_for(61).size() == 2, "syn: op 61 has two photos");
    CHECK(fx.shot.photos_for(3).size() == 1, "syn: op 3 has one photo");
    CHECK(fx.shot.photos_for(1).empty(), "syn: unused op has no photos");
    CHECK(fx.shot.entries()[0].slot() == 10 && fx.shot.entries()[1].slot() == 11,
          "syn: entries in slot order");
    CHECK(fx.shot.entries()[3].empty(), "syn: unused entry is empty");
    CHECK(fx.shot.entries()[0].op_id() == 61 && fx.shot.entries()[0].kind() == 1,
          "syn: entry op and kind");

    size_t size = 0;
    const uint8_t* jpeg = fx.shot.preview(61, size);
    CHECK(jpeg != nullptr && size == static_cast<size_t>(kSynJpegSize), "syn: preview bytes");
    CHECK(jpeg != nullptr && jpeg[0] == 0xFF && jpeg[1] == 0xD8, "syn: preview starts FFD8");
    CHECK(jpeg != nullptr && jpeg[size - 2] == 0xFF && jpeg[size - 1] == 0xD9,
          "syn: preview ends FFD9");
    CHECK(jpeg != nullptr && jpeg[2] == 0x22, "syn: preview prefers kind 4");
    const uint8_t* other = fx.shot.preview(3, size);
    CHECK(other != nullptr && size > 4 && other[2] == 0x33, "syn: op 3 preview");
    CHECK(fx.shot.preview(1, size) == nullptr && size == 0, "syn: no preview without photos");

    const uint8_t* history = fx.history.data();
    CHECK(ScreenshotSave::is_completed(history, 61), "syn: op 61 completed");
    CHECK(!ScreenshotSave::is_completed(history, 62), "syn: op 62 not completed");
    CHECK(!ScreenshotSave::is_completed(history, 0), "history: index 0 invalid");
    CHECK(!ScreenshotSave::is_completed(history, 128), "history: index 128 invalid");
    CHECK(!ScreenshotSave::is_completed(nullptr, 3), "history: null is not completed");
    CHECK(fx.shot.reset_error(61).empty(), "syn: op 61 reset error empty");
    CHECK(!fx.shot.reset_error(0).empty(), "syn: op 0 rejected");
    CHECK(!fx.shot.reset_error(128).empty(), "syn: op 128 rejected");
    CHECK(fx.shot.can_reset(61, history), "syn: op 61 can reset");
    CHECK(fx.shot.can_reset(3, history), "syn: op 3 can reset");
    CHECK(!fx.shot.can_reset(1, history), "syn: empty op cannot reset");

    std::string error;
    CHECK(fx.shot.disk_unchanged(error), "syn: disk unchanged after load");
    CHECK(error.empty(), "syn: disk unchanged has no error");
}

void test_synthetic_roundtrip() {
    Synth fx;
    CHECK(fx.ok, "syn-edit: fixture");
    if (!fx.ok) return;
    const auto before = entry_snapshot(fx.shot);
    std::string error;
    std::vector<uint8_t> out;

    CHECK(fx.shot.write(out, error), "syn-edit: write unedited");
    CHECK(out == fx.original, "syn-edit: unedited bytes identical");
    CHECK(!fx.shot.is_edited(), "syn-edit: unedited not dirty");

    CHECK(fx.shot.reset(61, fx.history.data(), error), "syn-edit: reset op 61");
    CHECK(fx.shot.is_edited(), "syn-edit: reset marks edited");
    CHECK(fx.shot.changed_count() == 2, "syn-edit: two entries changed");
    CHECK(fx.shot.photos_for(61).empty(), "syn-edit: entries cleared");
    CHECK(!ScreenshotSave::is_completed(fx.history.data(), 61), "syn-edit: history bit cleared");
    for (int index : {0, 1}) {
        const PhotoEntry& entry = fx.shot.entries()[index];
        bool empty_prefix = true;
        for (int i = 0; i < 8; ++i) empty_prefix = empty_prefix && entry.bytes[i] == 0xFF;
        bool zero_tail = true;
        for (int i = 8; i < kPhotoEntrySize; ++i) zero_tail = zero_tail && entry.bytes[i] == 0;
        CHECK(empty_prefix && zero_tail, "syn-edit: entry is EmptyEntry");
    }
    CHECK(fx.shot.reset(61, fx.history.data(), error), "syn-edit: second reset is a no-op");
    for (size_t i = 0; i < fx.shot.entries().size(); ++i) {
        if (i == 0 || i == 1) continue;
        CHECK(std::memcmp(fx.shot.entries()[i].bytes, before[i].data(), kPhotoEntrySize) == 0,
              "syn-edit: other entries untouched");
    }

    std::vector<uint8_t> edited;
    CHECK(fx.shot.write(edited, error), "syn-edit: write edited");
    CHECK(edited != fx.original, "syn-edit: edited bytes differ");
    if (edited.size() >= kPhotoHeaderSize) {
        CHECK(get_u32(edited, 0) == 0x31227687, "syn-edit: magic kept");
        CHECK(get_u32(edited, 4) == 0x04000006, "syn-edit: version kept");
        CHECK(get_u32(edited, 8) == 0x40001, "syn-edit: kind kept");
        const uint32_t length = get_u32(edited, 0x10);
        CHECK(length > kPhotoHeaderSize && length <= edited.size(), "syn-edit: length updated");
    }

    // A rejected op changes nothing.
    uint8_t copy[kPhotoHistorySize];
    std::memcpy(copy, fx.history.data(), sizeof(copy));
    const auto before_reject = entry_snapshot(fx.shot);
    CHECK(!fx.shot.reset(0, copy, error), "syn-edit: op 0 reset refused");
    CHECK(contains(error, "Photo Op"), "syn-edit: op 0 error text");
    CHECK(std::memcmp(copy, fx.history.data(), sizeof(copy)) == 0, "syn-edit: rejected history");
    for (size_t i = 0; i < before_reject.size(); ++i) {
        CHECK(std::memcmp(fx.shot.entries()[i].bytes, before_reject[i].data(), kPhotoEntrySize) == 0,
              "syn-edit: rejected entries intact");
    }

    fx.shot.undo_all();
    CHECK(!fx.shot.is_edited(), "syn-edit: undo clears edited");
    CHECK(fx.shot.photos_for(61).size() == 2, "syn-edit: undo restores photos");
    std::vector<uint8_t> undone;
    CHECK(fx.shot.write(undone, error), "syn-edit: write after undo");
    CHECK(undone == fx.original, "syn-edit: undo gives the original bytes");
}

void test_synthetic_corrupted() {
    TestDir dir;
    const std::vector<uint8_t> good = synthetic_file();
    write_file(dir.photo(), good);
    std::string error;

    ScreenshotSave shot;
    CHECK(!shot.load((dir.photo().string() + ".missing"), error) && !error.empty(),
          "syn-bad: missing file");
    CHECK(!shot.loaded(), "syn-bad: missing file not loaded");

    std::vector<uint8_t> bad = good;
    bad[0] ^= 0xFF;
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "magia"), "syn-bad: magic");
    CHECK(!shot.loaded(), "syn-bad: magic not loaded");

    bad = good;
    put_u32(bad, 4, 0x04000005);
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "versión"), "syn-bad: version");

    bad = good;
    put_u32(bad, 8, 0x40002);
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "tipo"), "syn-bad: kind");

    bad = good;
    put_u32(bad, 0x10, 0x40);
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "longitud"),
          "syn-bad: length equal to header");

    bad = good;
    put_u32(bad, 0x10, static_cast<uint32_t>(good.size() + 1));
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "longitud"),
          "syn-bad: length beyond file");

    bad = good;
    bad.resize(good.size() / 2);
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "longitud"),
          "syn-bad: truncated file");

    bad = good;
    bad[0x40 + 10] ^= 0xFF;
    write_file(dir.photo(), bad);
    CHECK(!shot.load(dir.photo().string(), error) && contains(error, "descomprimir"),
          "syn-bad: corrupt zlib");
}

void test_history_only_reset() {
    Synth fx;
    fx.history[62] = 1;
    std::string error;
    CHECK(fx.shot.reset(62, fx.history.data(), error), "history-only: reset");
    CHECK(!ScreenshotSave::is_completed(fx.history.data(), 62), "history-only: bit cleared");
    CHECK(!fx.shot.is_edited(), "history-only: SCSHDAT entries untouched");
    CHECK(fx.shot.history_pending(), "history-only: pending CMNDAT edit");
    std::vector<uint8_t> out;
    CHECK(fx.shot.write(out, error), "history-only: write");
    CHECK(out == fx.original, "history-only: SCSHDAT bytes unchanged");
    fx.shot.forget_last_save();
    CHECK(!fx.shot.history_pending(), "history-only: cleared after the pair is saved");
}

void test_synthetic_save() {
    Synth fx;
    CHECK(fx.ok, "syn-save: fixture");
    if (!fx.ok) return;
    const auto before = entry_snapshot(fx.shot);

    std::string error;
    std::string backup = "sentinel";
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "syn-save: unedited save");
    CHECK(backup.empty(), "syn-save: unedited save has no backup");
    CHECK(!fs::exists(fx.dir.backups()), "syn-save: unedited save creates no folder");
    CHECK(read_file(fx.dir.photo()) == fx.original, "syn-save: unedited file untouched");

    CHECK(fx.shot.reset(61, fx.history.data(), error), "syn-save: reset op 61");
    std::string backup_path;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup_path, error), "syn-save: write edited");
    if (!error.empty()) std::fprintf(stderr, "syn save error: %s\n", error.c_str());
    CHECK(!backup_path.empty() && fs::exists(backup_path), "syn-save: backup exists");
    CHECK(read_file(backup_path) == fx.original, "syn-save: backup equals original");
    CHECK(fx.shot.warning().empty(), "syn-save: no cleanup warning");
    CHECK(!fx.shot.is_edited(), "syn-save: clean after save");
    CHECK(fx.shot.can_rollback(), "syn-save: rollback state kept");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".old")), "syn-save: no .old left");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "syn-save: no .tmp left");
    CHECK(read_file(fx.dir.photo()) != fx.original, "syn-save: file rewritten");
    CHECK(fx.shot.disk_unchanged(error), "syn-save: disk matches the saved file");

    ScreenshotSave reloaded;
    CHECK(reloaded.load(fx.dir.photo().string(), error), "syn-save: reload");
    CHECK(!reloaded.is_edited(), "syn-save: reload clean");
    for (size_t i = 0; i < reloaded.entries().size(); ++i) {
        if (i < 2) {
            CHECK(reloaded.entries()[i].empty(), "syn-save: op 61 entry empty");
            continue;
        }
        CHECK(std::memcmp(reloaded.entries()[i].bytes, before[i].data(), kPhotoEntrySize) == 0,
              "syn-save: other entries identical");
    }
    CHECK(reloaded.photos_for(3).size() == 1, "syn-save: op 3 photos kept");
    size_t size = 0;
    CHECK(reloaded.preview(61, size) == nullptr && size == 0, "syn-save: op 61 preview empty");
    CHECK(reloaded.preview(3, size) != nullptr && size > 4, "syn-save: op 3 preview kept");

    // Saving again with no edit is a no-op: no second backup, same bytes.
    const std::vector<uint8_t> current = read_file(fx.dir.photo());
    std::string second = "sentinel";
    CHECK(reloaded.save(fx.dir.backups().string(), second, error), "syn-save: second save");
    CHECK(second.empty(), "syn-save: second save has no backup");
    CHECK(read_file(fx.dir.photo()) == current, "syn-save: second save leaves bytes");

    // The on-disk identity check sees external changes and missing files.
    std::vector<uint8_t> changed = current;
    changed.push_back(0);
    write_file(fx.dir.photo(), changed);
    CHECK(!fx.shot.disk_unchanged(error), "syn-save: disk change detected");
    CHECK(!error.empty(), "syn-save: disk change reports why");
    fs::remove(fx.dir.photo());
    CHECK(!fx.shot.disk_unchanged(error), "syn-save: missing file detected");
    CHECK(contains(error, "no existe"), "syn-save: missing file error text");
}

// Astra #4: an EIO while probing the .old stops the save before anything is
// renamed or removed, so a different .old is never replaced or deleted.
void test_stat_error_on_old() {
    Synth fx;
    CHECK(fx.ok, "stat: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "stat: reset op 61");

    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    const std::vector<uint8_t> stray{1, 2, 3, 4, 5};
    write_file(old, stray);

    fsio_inject_path(IoOp::Lstat, "SCSHDAT.BIN.old", EIO);
    std::string backup = "sentinel";
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "stat: save refused");
    fsio_reset();
    CHECK(contains(error, ".old"), "stat: error names the .old");
    CHECK(contains(error, "no se toca"), "stat: error says the save is untouched");
    CHECK(read_file(fx.dir.photo()) == fx.original, "stat: destination intact");
    CHECK(read_file(old) == stray, "stat: stray .old intact");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "stat: no .tmp left");
    CHECK(!fs::exists(fx.dir.backups()), "stat: nothing written before the probes");
    CHECK(fx.shot.is_edited(), "stat: edit still pending");
    CHECK(!fx.shot.recovery_pending(), "stat: known state, no recovery");
}

// Every failure before the first rename keeps SCSHDAT.BIN and its edit.
void test_synthetic_faults() {
    Synth fx;
    CHECK(fx.ok, "fault: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "fault: reset op 61");

    const std::vector<uint8_t> original = read_file(fx.dir.photo());
    // One io_fwrite per 64 KiB chunk: the backup streams the current file.
    const size_t backup_writes = (original.size() + 64 * 1024 - 1) / (64 * 1024);

    // The backup write fails (first chunk): nothing else is touched.
    std::string backup;
    fsio_inject(IoOp::Write, 1, ENOSPC);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: backup write fails");
    fsio_reset();
    CHECK(read_file(fx.dir.photo()) == original, "fault: original intact after backup error");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "fault: no .tmp after backup");
    CHECK(fx.shot.is_edited(), "fault: edit still pending after backup error");

    // The .tmp write fails (after the backup chunks).
    fsio_inject(IoOp::Write, static_cast<int>(backup_writes) + 1, ENOSPC);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: tmp write fails");
    fsio_reset();
    CHECK(contains(error, "no se toca"), "fault: tmp write error mentions the save");
    CHECK(read_file(fx.dir.photo()) == original, "fault: original intact after write error");
    CHECK(!backup.empty() && fs::exists(backup), "fault: verified backup kept");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "fault: no .tmp left");

    // fsync of the .tmp fails (1 = backup part, 2 = .tmp).
    fsio_inject(IoOp::Fsync, 2, EIO);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: tmp fsync fails");
    fsio_reset();
    CHECK(read_file(fx.dir.photo()) == original, "fault: original intact after fsync error");

    // Promote rename fails: the .tmp is removed and the original is restored.
    fsio_inject_path(IoOp::Rename, "SCSHDAT.BIN.tmp", EIO);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: promote fails");
    fsio_reset();
    CHECK(contains(error, "se restauró el original"), "fault: restore reported");
    CHECK(!contains(error, "sin confirmar"), "fault: restore is not an unknown state");
    CHECK(read_file(fx.dir.photo()) == original, "fault: original intact after promote error");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "fault: .tmp removed");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".old")), "fault: no .old left");
    CHECK(!fx.shot.recovery_pending(), "fault: verified restore clears recovery");

    // Setting the file aside fails before anything is replaced.
    fsio_inject_path(IoOp::Rename, "SCSHDAT.BIN", EIO);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: set-aside fails");
    fsio_reset();
    CHECK(contains(error, "apartar"), "fault: set-aside error");
    CHECK(read_file(fx.dir.photo()) == original, "fault: original intact after rename error");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".old")), "fault: no .old left");

    // A stray .old that is not a copy this program made is never deleted.
    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    write_file(old, std::vector<uint8_t>{9, 8, 7, 6});
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "fault: stray .old blocks");
    CHECK(contains(error, ".old"), "fault: stray .old reported");
    CHECK(read_file(fx.dir.photo()) == original && read_file(old).size() == 4,
          "fault: stray .old and save intact");
    fs::remove(old);

    // With the fault cleared the pending edit saves normally.
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "fault: retry succeeds");
    CHECK(!fx.shot.is_edited(), "fault: retry clears the edit");
    ScreenshotSave reloaded;
    CHECK(reloaded.load(fx.dir.photo().string(), error), "fault: retry reloads");
    CHECK(reloaded.photos_for(61).empty(), "fault: retry wrote the reset");
}

// A failed save keeps the object usable: the loaded copy that save() released
// to keep the peak low is re-read and verified before returning.
void test_release_restored() {
    Synth fx;
    CHECK(fx.ok, "release: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "release: reset op 61");
    const std::vector<uint8_t> original = read_file(fx.dir.photo());
    const size_t backup_writes = (original.size() + 64 * 1024 - 1) / (64 * 1024);
    std::string backup;
    fsio_inject(IoOp::Write, static_cast<int>(backup_writes) + 1, ENOSPC);
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "release: save fails");
    fsio_reset();
    CHECK(fx.shot.is_edited(), "release: edit still pending");
    CHECK(fx.shot.disk_unchanged(error), "release: disk still the loaded file");
    fx.shot.undo_all();
    std::vector<uint8_t> out;
    CHECK(fx.shot.write(out, error), "release: write after undo");
    CHECK(out == fx.original, "release: loaded copy available after the failed save");
}

// Astra #2: when the .old cannot be put back, the save reports an unknown
// state (never "restored"), keeps every candidate and refuses to keep working.
void test_recovery_pending() {
    Synth fx;
    CHECK(fx.ok, "recovery: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "recovery: reset op 61");
    const std::vector<uint8_t> original = read_file(fx.dir.photo());

    // Renames: 1 = publish the backup, 2 = set aside, 3 = promote, 4 = restore.
    fsio_inject(IoOp::Rename, 3, EIO, 2);
    std::string backup;
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "recovery: save fails");
    fsio_reset();
    CHECK(!contains(error, "se restauró el original"), "recovery: never claims a restore");
    CHECK(contains(error, "sin confirmar"), "recovery: reports the unknown state");
    CHECK(fx.shot.recovery_pending(), "recovery: pending flag set");

    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    const fs::path temp = fs::path(fx.dir.photo().string() + ".tmp");
    CHECK(fs::exists(old), "recovery: set-aside kept");
    CHECK(fs::exists(temp), "recovery: temporary kept");
    CHECK(!fs::exists(fx.dir.photo()), "recovery: destination is not the original");
    CHECK(!backup.empty() && fs::exists(backup), "recovery: verified backup kept");
    CHECK(contains(error, ".old"), "recovery: error names the .old");
    CHECK(contains(error, ".tmp"), "recovery: error names the .tmp");
    CHECK(contains(error, backup), "recovery: error names the backup");

    // While pending, editing and saving are refused with the paths.
    std::string blocked;
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, blocked), "recovery: save refused");
    CHECK(contains(blocked, "estado desconocido"), "recovery: refusal explains why");
    CHECK(!fx.shot.reset(3, fx.history.data(), blocked), "recovery: reset refused");
    CHECK(contains(blocked, "estado desconocido"), "recovery: reset refusal text");
    CHECK(!fx.shot.rollback_last_save(blocked), "recovery: rollback refused");
    CHECK(!fx.shot.disk_unchanged(blocked), "recovery: disk check refused");

    // Reopening the original copy clears the flag (the app tells the user to).
    TestDir other;
    write_file(other.photo(), original);
    ScreenshotSave reopened;
    CHECK(reopened.load(other.photo().string(), blocked), "recovery: reopen works");
    CHECK(!reopened.recovery_pending(), "recovery: reopen clears the flag");

    // The kept .old still holds the original bytes.
    CHECK(read_file(old) == original, "recovery: .old holds the original");
}

// Astra #7: a .old whose removal failed is retired by the next save once it
// matches the verified backup of that save.
void test_leftover_old_same_object() {
    Synth fx;
    CHECK(fx.ok, "leftover: fixture");
    if (!fx.ok) return;
    std::string error;
    std::string backup;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "leftover: reset op 61");

    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    fsio_inject_path(IoOp::Remove, "SCSHDAT.BIN.old", EIO);
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "leftover: save succeeds");
    fsio_reset();
    CHECK(!fx.shot.warning().empty(), "leftover: cleanup warning");
    CHECK(contains(fx.shot.warning(), "próximo guardado"), "leftover: warning names the retry");
    CHECK(fs::exists(old), "leftover: .old remains");
    CHECK(read_file(old) == fx.original, "leftover: .old holds the previous file");

    // Saving again (a different op) retires the stale .old.
    CHECK(fx.shot.reset(3, fx.history.data(), error), "leftover: second reset");
    std::string second;
    CHECK(fx.shot.save(fx.dir.backups().string(), second, error), "leftover: second save");
    CHECK(fx.shot.warning().empty(), "leftover: no warning the second time");
    CHECK(!fs::exists(old), "leftover: stale .old retired");
    CHECK(!second.empty() && fs::exists(second), "leftover: second backup made");
    CHECK(fs::exists(backup), "leftover: first backup kept");
}

void test_leftover_old_reopen() {
    Synth fx;
    CHECK(fx.ok, "leftover2: fixture");
    if (!fx.ok) return;
    std::string error;
    std::string backup;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "leftover2: reset op 61");
    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    fsio_inject_path(IoOp::Remove, "SCSHDAT.BIN.old", EIO);
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "leftover2: save succeeds");
    fsio_reset();
    CHECK(fs::exists(old), "leftover2: .old remains");

    // Reopened object: no in-memory record, the backup folder resolves it.
    ScreenshotSave reopened;
    CHECK(reopened.load(fx.dir.photo().string(), error), "leftover2: reload");
    std::vector<uint8_t> history = fx.history;
    CHECK(reopened.reset(3, history.data(), error), "leftover2: reset op 3");
    std::string second;
    CHECK(reopened.save(fx.dir.backups().string(), second, error), "leftover2: second save");
    CHECK(reopened.warning().empty(), "leftover2: no warning");
    CHECK(!fs::exists(old), "leftover2: .old retired from the backup folder");
}

// A leftover .old from a save whose cleanup failed must not block the undo of
// that same save.
void test_rollback_with_leftover_old() {
    Synth fx;
    CHECK(fx.ok, "rollback4: fixture");
    if (!fx.ok) return;
    std::string error;
    std::string backup;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "rollback4: reset op 61");
    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    fsio_inject_path(IoOp::Remove, "SCSHDAT.BIN.old", EIO);
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "rollback4: save");
    fsio_reset();
    CHECK(!fx.shot.warning().empty() && fs::exists(old), "rollback4: leftover .old");

    CHECK(fx.shot.rollback_last_save(error), "rollback4: rollback retires the leftover");
    CHECK(read_file(fx.dir.photo()) == fx.original, "rollback4: previous file back");
    CHECK(!fs::exists(old), "rollback4: leftover retired");
    CHECK(fx.shot.is_edited(), "rollback4: pending resets back");
    CHECK(fx.shot.warning().empty(), "rollback4: no warning");
}

// Two-file transaction: disk_unchanged, rollback_last_save, forget_last_save.
void test_rollback_flow() {
    Synth fx;
    CHECK(fx.ok, "rollback2: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "rollback2: reset op 61");
    std::vector<uint8_t> edited;
    CHECK(fx.shot.write(edited, error), "rollback2: edited bytes");

    std::string backup;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "rollback2: save");
    CHECK(fx.shot.can_rollback(), "rollback2: undo available");
    CHECK(fx.shot.disk_unchanged(error), "rollback2: disk matches the save");

    CHECK(fx.shot.rollback_last_save(error), "rollback2: rollback succeeds");
    if (!error.empty()) std::fprintf(stderr, "rollback error: %s\n", error.c_str());
    CHECK(read_file(fx.dir.photo()) == fx.original, "rollback2: previous file restored");
    CHECK(fx.shot.is_edited(), "rollback2: pending resets back");
    CHECK(fx.shot.changed_count() == 2, "rollback2: same changed entries");
    CHECK(!fx.shot.can_rollback(), "rollback2: nothing left to undo");
    CHECK(fx.shot.warning().empty(), "rollback2: no warning");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".old")), "rollback2: no .old left");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "rollback2: no .tmp left");
    std::vector<uint8_t> retried;
    CHECK(fx.shot.write(retried, error), "rollback2: write retried save");
    CHECK(retried == edited, "rollback2: retried save is the same file");
    CHECK(fx.shot.disk_unchanged(error), "rollback2: disk unchanged after rollback");

    // Saving again after the rollback retries the same edits.
    std::string backup2;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup2, error), "rollback2: save retried");
    CHECK(read_file(fx.dir.photo()) == edited, "rollback2: edited file written again");
    CHECK(!fx.shot.is_edited(), "rollback2: clean after the retry");
    ScreenshotSave reloaded;
    CHECK(reloaded.load(fx.dir.photo().string(), error), "rollback2: reload");
    CHECK(reloaded.photos_for(61).empty(), "rollback2: reset written");

    // forget_last_save() drops the undo state (the app saved CMNDAT too).
    CHECK(fx.shot.can_rollback(), "rollback2: undo available after the retry");
    fx.shot.forget_last_save();
    CHECK(!fx.shot.can_rollback(), "rollback2: forget clears the undo");
    CHECK(!fx.shot.rollback_last_save(error), "rollback2: rollback refused after forget");
    CHECK(contains(error, "no hay un guardado anterior"), "rollback2: refusal text");

    // An external change between save and rollback is refused.
    std::vector<uint8_t> changed = read_file(fx.dir.photo());
    changed.push_back(0);
    write_file(fx.dir.photo(), changed);
    std::string backup4;
    ScreenshotSave third;
    CHECK(third.load(fx.dir.photo().string(), error), "rollback2: load third");
    std::vector<uint8_t> history = fx.history;
    CHECK(third.reset(3, history.data(), error), "rollback2: reset op 3");
    CHECK(third.save(fx.dir.backups().string(), backup4, error), "rollback2: third save");
    std::vector<uint8_t> outside = read_file(fx.dir.photo());
    outside.push_back(0);
    write_file(fx.dir.photo(), outside);
    CHECK(!third.rollback_last_save(error), "rollback2: rollback refuses a changed file");
    CHECK(contains(error, "cambió"), "rollback2: rollback explains the change");
    CHECK(read_file(fx.dir.photo()) == outside, "rollback2: changed file left alone");
}

void test_rollback_faults() {
    Synth fx;
    CHECK(fx.ok, "rollback3: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "rollback3: reset op 61");
    std::string backup;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "rollback3: save");

    // Renames during a rollback: 1 = set aside, 2 = promote, 3 = restore.
    fsio_inject(IoOp::Rename, 2, EIO, 2);
    CHECK(!fx.shot.rollback_last_save(error), "rollback3: rollback fails");
    fsio_reset();
    CHECK(fx.shot.recovery_pending(), "rollback3: pending flag set");
    CHECK(contains(error, "sin confirmar"), "rollback3: reports the unknown state");
    CHECK(!contains(error, "se dejó el guardado actual"), "rollback3: no false restore");
    const fs::path old = fs::path(fx.dir.photo().string() + ".old");
    const fs::path temp = fs::path(fx.dir.photo().string() + ".tmp");
    CHECK(fs::exists(old), "rollback3: set-aside kept");
    CHECK(fs::exists(temp), "rollback3: temporary kept");
    CHECK(!fs::exists(fx.dir.photo()), "rollback3: destination not confirmed");
    std::string blocked;
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, blocked), "rollback3: save refused");
    CHECK(contains(blocked, "estado desconocido"), "rollback3: refusal text");
}

// Saving SCSHDAT with an allocation failure: before the first rename nothing
// is touched (known state); after the set-aside the state is unknown.
void test_save_alloc_faults() {
    {
        Synth fx;
        CHECK(fx.ok, "save-alloc: fixture (before)");
        if (!fx.ok) return;
        std::string error;
        CHECK(fx.shot.reset(61, fx.history.data(), error), "save-alloc: reset before");
        fsio_inject_alloc(IoOp::Rename, "SCSHDAT.BIN");
        std::string backup;
        const bool ok = fx.shot.save(fx.dir.backups().string(), backup, error);
        fsio_reset();
        CHECK(!ok, "save-alloc: first rename fails the save");
        CHECK(!fx.shot.recovery_pending(), "save-alloc: nothing touched is a known state");
        CHECK(read_file(fx.dir.photo()) == fx.original, "save-alloc: file untouched");
        CHECK(fx.shot.is_edited(), "save-alloc: edit still pending");
    }
    {
        Synth fx;
        CHECK(fx.ok, "save-alloc: fixture (promote)");
        if (!fx.ok) return;
        std::string error;
        CHECK(fx.shot.reset(61, fx.history.data(), error), "save-alloc: reset promote");
        fsio_inject_alloc(IoOp::Rename, "SCSHDAT.BIN.tmp");
        std::string backup;
        const bool ok = fx.shot.save(fx.dir.backups().string(), backup, error);
        fsio_reset();
        CHECK(!ok, "save-alloc: promotion fails the save");
        CHECK(fx.shot.recovery_pending(), "save-alloc: set aside means unknown state");
        CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error),
              "save-alloc: further saves refused");
    }
}

// A rollback that restored and verified the file but ran out of memory on the
// final cleanup: the pair on disk is coherent, memory is not, and no load or
// save may proceed until the whole save is reopened.
void test_rollback_alloc_reopen() {
    Synth fx;
    CHECK(fx.ok, "reopen: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "reopen: reset op 61");
    std::string backup;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "reopen: save");
    CHECK(fx.shot.can_rollback(), "reopen: rollback available");

    fsio_inject_alloc(IoOp::Remove, "SCSHDAT.BIN.old");
    CHECK(!fx.shot.rollback_last_save(error), "reopen: rollback returns false");
    fsio_reset();
    CHECK(fx.shot.reopen_required(), "reopen: flag set");
    CHECK(!fx.shot.loaded(), "reopen: object unloaded");
    CHECK(!fx.shot.can_rollback(), "reopen: rollback state dropped");
    CHECK(contains(error, "reabrir") || contains(error, "vuelve a abrirlo"),
          "reopen: error asks to reopen");
    CHECK(read_file(fx.dir.photo()) == fx.original, "reopen: disk has the old file");

    // The lock only opens by reopening the whole save, never by load()/save().
    CHECK(!fx.shot.load(fx.dir.photo().string(), error), "reopen: load refused");
    CHECK(contains(error, "reabrir"), "reopen: refusal says reopen");
    CHECK(!fx.shot.loaded(), "reopen: still unloaded after refused load");
    CHECK(!fx.shot.save(fx.dir.backups().string(), backup, error), "reopen: save refused");

    ScreenshotSave fresh;
    CHECK(fresh.load(fx.dir.photo().string(), error), "reopen: a new object loads");
    CHECK(fresh.disk_unchanged(error), "reopen: restored file matches its fingerprint");
}

// The photo-pair journal is the persistent blocker: written before SCSHDAT,
// absent only when the transaction is not pending.
void test_photo_journal() {
    TestDir dir;
    std::string error;
    const std::string backups = dir.backups().string();
    const std::string save = dir.root.string();
    const std::string other_save = (dir.root / "another-save").string();
    CHECK(photo_journal_path(backups, save) != photo_journal_path(backups, other_save),
          "journal: one path per save folder");
    CHECK(photo_journal_state(backups, other_save, error) == JournalState::Absent,
          "journal: another save folder is independent");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: absent at start");
    CHECK(photo_journal_remove(backups, save, error), "journal: removing an absent one is fine");

    // An unsupported fsync is not success for the journal: without a barrier
    // the SCSHDAT write must not start.
    fsio_inject(IoOp::Fsync, 1, ENOTSUP);
    CHECK(!photo_journal_write(backups, save, error), "journal: ENOTSUP fsync aborts");
    fsio_reset();
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: no marker after the failed sync");

    // A real error syncing the directory entry also stops the publication
    // before SCSHDAT is touched (the final marker is removed by the helper).
    fsio_inject(IoOp::DirSync, 1, EIO);
    CHECK(!photo_journal_write(backups, save, error), "journal: dir fsync EIO aborts");
    fsio_reset();
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: dir fsync EIO leaves no marker behind");
    CHECK(photo_journal_remove(backups, save, error), "journal: cleanup after dir fsync EIO");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: absent after dir fsync cleanup");

    CHECK(photo_journal_write(backups, save, error), "journal: write");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present, "journal: present");
    CHECK(fs::exists(photo_journal_path(backups, save)), "journal: file exists");
    CHECK(!photo_journal_write(backups, save, error) && contains(error, "ya hay"),
          "journal: a second write is refused");
    CHECK(photo_journal_remove(backups, save, error), "journal: remove");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: absent after remove");

    // A crash between the .tmp sync and its rename leaves the temp behind;
    // it is a pending transaction too (and is cleared by remove).
    const std::string tmp = photo_journal_path(backups, save) + ".tmp";
    write_file(tmp, {'P', 'o', 'k', 'o'});
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present,
          "journal: leftover .tmp blocks");
    CHECK(!photo_journal_write(backups, save, error) && contains(error, "ya hay"),
          "journal: a leftover .tmp refuses a new write");
    CHECK(photo_journal_remove(backups, save, error), "journal: remove clears the .tmp");
    CHECK(!fs::exists(tmp), "journal: .tmp gone");

    // A journal created by the previous build (wrong FNV offset) is still
    // recognized and refuses a new write; a per-save cleanup does not remove
    // it, so it is resolved manually.
    const std::string previous = photo_journal_previous_path(backups, save);
    write_file(previous, {'o'});
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present,
          "journal: previous-build hash blocks");
    CHECK(!photo_journal_write(backups, save, error) && contains(error, "versión anterior"),
          "journal: previous-build hash refuses a new write");
    CHECK(photo_journal_remove(backups, save, error),
          "journal: per-save cleanup only targets the current name");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present,
          "journal: previous-build hash survives the cleanup");
    fs::remove(previous);
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: previous-build hash gone after manual removal");

    // Pin the historical name literally (do not compute it with the same
    // helper the code uses): 66cd5b4 produced this for SDMC:/Saves/A///.
    const std::string fixed_save = "SDMC:/Saves/A///";
    const std::string historical = backups + "/photo-pair-journal-a856e0c0279fb25b.txt";
    CHECK(photo_journal_path(backups, fixed_save) != historical,
          "journal: current hash differs from the 66cd5b4 name");
    write_file(historical, {'h'});
    CHECK(photo_journal_state(backups, fixed_save, error) == JournalState::Present,
          "journal: literal 66cd5b4 name blocks");
    CHECK(!photo_journal_write(backups, fixed_save, error) && contains(error, "versión anterior"),
          "journal: literal 66cd5b4 name refuses a new write");
    fs::remove(historical);
    CHECK(photo_journal_state(backups, fixed_save, error) == JournalState::Absent,
          "journal: literal 66cd5b4 name gone after manual removal");

    // The pre-hash global marker (from the previous build) has no folder: it
    // blocks every save and is never removed by a normal per-save cleanup.
    const std::string legacy = backups + "/photo-pair-journal.txt";
    write_file(legacy, {'j'});
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present,
          "journal: legacy marker blocks its save");
    CHECK(photo_journal_state(backups, other_save, error) == JournalState::Present,
          "journal: legacy marker blocks every folder");
    CHECK(!photo_journal_write(backups, other_save, error) && contains(error, "antiguo"),
          "journal: legacy marker refuses a new write");
    CHECK(photo_journal_remove(backups, other_save, error),
          "journal: remove only targets the hashed marker");
    CHECK(photo_journal_state(backups, save, error) == JournalState::Present,
          "journal: legacy marker survives a per-save remove");
    fs::remove(legacy);
    CHECK(photo_journal_state(backups, save, error) == JournalState::Absent,
          "journal: legacy marker gone after manual removal");

    // Anything that is not a regular file blocks too (never read as "absent").
    fs::create_directories(photo_journal_path(backups, save));
    CHECK(photo_journal_state(backups, save, error) == JournalState::Unknown,
          "journal: a directory is unknown");
    fs::remove(photo_journal_path(backups, save));
}

// A rollback that fails after creating its .tmp but before setting SCSHDAT
// aside must not claim "nothing was modified": the main file is untouched but
// the auxiliary remains.
void test_rollback_aux_failure() {
    Synth fx;
    CHECK(fx.ok, "rollback-aux: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(61, fx.history.data(), error), "rollback-aux: reset");
    std::string backup;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "rollback-aux: save");
    const auto saved_file = read_file(fx.dir.photo());

    fsio_inject_alloc(IoOp::Rename, "SCSHDAT.BIN");
    const bool ok = fx.shot.rollback_last_save(error);
    fsio_reset();
    CHECK(!ok, "rollback-aux: rollback fails");
    CHECK(!fx.shot.recovery_pending(), "rollback-aux: main file state is known");
    CHECK(contains(error, "SCSHDAT.BIN no se ha tocado"),
          "rollback-aux: says SCSHDAT is untouched");
    CHECK(contains(error, "auxiliares"), "rollback-aux: warns about auxiliaries");
    CHECK(read_file(fx.dir.photo()) == saved_file, "rollback-aux: SCSHDAT unchanged");
    CHECK(fs::exists(fs::path(fx.dir.photo().string() + ".tmp")),
          "rollback-aux: .tmp left for the PC check");
}

// --- Peak memory ---------------------------------------------------------

long hwm_kb() {
#if defined(__linux__)
    FILE* file = std::fopen("/proc/self/status", "r");
    if (!file) return -1;
    char line[256];
    long value = -1;
    while (std::fgets(line, sizeof(line), file)) {
        if (std::strncmp(line, "VmHWM:", 6) == 0) {
            if (std::sscanf(line + 6, "%ld", &value) != 1) value = -1;
            break;
        }
    }
    std::fclose(file);
    return value;
#else
    return -1;
#endif
}

struct Measure {
    long start = -1;
    long load = -1;
    long save = -1;
    bool ok = false;
    std::string output;
};

int run_measure_child(const char* file, const char* backup_dir) {
    const long start = hwm_kb();
    ScreenshotSave shot;
    std::string error;
    if (!shot.load(file, error)) {
        std::printf("load failed: %s\n", error.c_str());
        return 1;
    }
    std::vector<uint8_t> history(kPhotoHistorySize, 0);
    history[61] = 1;
    const long after_load = hwm_kb();
    if (!shot.reset(61, history.data(), error)) {
        std::printf("reset failed: %s\n", error.c_str());
        return 1;
    }
    std::string backup;
    if (!shot.save(backup_dir, backup, error)) {
        std::printf("save failed: %s\n", error.c_str());
        return 1;
    }
    const long after_save = hwm_kb();
    std::printf("MEASURE %ld %ld %ld\n", start, after_load, after_save);
    return 0;
}

Measure run_measure(const std::string& self, const std::string& file,
                    const std::string& backup_dir) {
    Measure measure;
    int fds[2];
    if (pipe(fds) != 0) {
        measure.output = "pipe() failed";
        return measure;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        measure.output = "fork() failed";
        return measure;
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        execl(self.c_str(), self.c_str(), "--measure", file.c_str(), backup_dir.c_str(),
              static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fds[1]);
    char buffer[512];
    ssize_t got = 0;
    while ((got = read(fds[0], buffer, sizeof(buffer))) > 0) {
        measure.output.append(buffer, static_cast<size_t>(got));
    }
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return measure;
    long start = -1;
    long load = -1;
    long save = -1;
    if (std::sscanf(measure.output.c_str(), "MEASURE %ld %ld %ld", &start, &load, &save) != 3) {
        return measure;
    }
    measure.start = start;
    measure.load = load;
    measure.save = save;
    measure.ok = true;
    return measure;
}

void test_peak_memory(const std::string& self) {
    // Astra measured ~247 MiB of peak RSS on a valid album whose file was
    // padded to 48 MiB (six full copies). The writer now keeps the payload
    // plus one compressed output: assert a clear reduction.
    TestDir dir;
    constexpr size_t kTargetFileSize = 48u * 1024 * 1024;
    std::vector<uint8_t> file = synthetic_file();
    if (file.size() < kTargetFileSize) file.resize(kTargetFileSize, 0);
    write_file(dir.photo(), file);

    const Measure measure = run_measure(self, dir.photo().string(), dir.backups().string());
    if (!measure.ok) {
        std::fprintf(stderr, "measure child failed: %s\n", measure.output.c_str());
        CHECK(false, "mem: measurement child");
        return;
    }
    std::printf("peak RSS (48 MiB file): start %ld KiB, after load %ld KiB, after save %ld KiB\n",
                measure.start, measure.load, measure.save);
    CHECK(measure.save > 0, "mem: peak measured");
    // The previous writer reached ~247 MiB here (six full copies); one extra
    // 48 MiB copy would already break this bound.
    CHECK(measure.save < 128 * 1024, "mem: peak RSS below 128 MiB");
    CHECK(!fs::exists(fs::path(dir.photo().string() + ".tmp")), "mem: no .tmp left");
    CHECK(!fs::exists(fs::path(dir.photo().string() + ".old")), "mem: no .old left");
    ScreenshotSave reloaded;
    std::string error;
    CHECK(reloaded.load(dir.photo().string(), error), "mem: reload");
    CHECK(reloaded.photos_for(61).empty(), "mem: reset written");
}

// --- Optional real save --------------------------------------------------

void test_version_pairs() {
    CHECK(photo_version_matches(0x0200017Du, 0x04000006u), "versions: 2.0.1 pair");
    CHECK(!photo_version_matches(0x0200017Du, 0x04000202u), "versions: 2.0.1 CMNDAT + 3.0.0 SCSHDAT");
    CHECK(photo_version_matches(0x02000258u, 0x04000202u), "versions: 3.0.0 pair");
    CHECK(!photo_version_matches(0x02000258u, 0x04000006u), "versions: 3.0.0 CMNDAT + 2.0.1 SCSHDAT");
}

void test_real_layout() {
    Fixture fx;
    CHECK(fx.ok, "real: load SCSHDAT");
    if (!fx.ok) return;
    CHECK(fx.shot.entries().size() == static_cast<size_t>(kPhotoSlotCount), "real: 187 entries");
    CHECK(fx.shot.entries()[0].empty(), "real: entry 0 empty");

    std::map<uint32_t, int> counts;
    for (const PhotoEntry& entry : fx.shot.entries()) {
        if (!entry.empty()) ++counts[entry.op_id()];
    }
    CHECK(counts.size() == 5, "real: five ops with photos");
    CHECK(counts[0] == 23, "real: op 0 has 23 photos");
    for (uint32_t id : {3u, 7u, 22u, 61u}) {
        CHECK(counts[id] == 2, "real: photo op has two photos");
        CHECK(fx.shot.photos_for(id).size() == 2, "real: photos_for lists both");
    }
    CHECK(fx.shot.photos_for(1).empty(), "real: unused op has no photos");

    size_t size = 0;
    const uint8_t* jpeg = fx.shot.preview(3, size);
    CHECK(jpeg != nullptr && size > 4, "real: preview bytes");
    if (jpeg && size > 4) {
        CHECK(jpeg[0] == 0xFF && jpeg[1] == 0xD8, "real: preview starts FFD8");
        CHECK(jpeg[size - 2] == 0xFF && jpeg[size - 1] == 0xD9, "real: preview ends FFD9");
    }
    CHECK(fx.shot.preview(1, size) == nullptr && size == 0, "real: no preview without photos");

    const uint8_t* history = fx.history.data();
    CHECK(ScreenshotSave::is_completed(history, 61), "real: op 61 completed");
    CHECK(fx.shot.can_reset(61, history), "real: op 61 can reset");
    CHECK(!fx.shot.can_reset(0, history), "real: op 0 is not a photo op");
    CHECK(fx.shot.reset_error(61).empty(), "real: op 61 reset error empty");
    CHECK(!fx.shot.reset_error(0).empty(), "real: op 0 rejected");

    std::string error;
    CHECK(fx.shot.disk_unchanged(error), "real: disk unchanged after load");
}

void test_real_roundtrip() {
    Fixture fx;
    CHECK(fx.ok, "real-edit: fixture");
    if (!fx.ok) return;
    const auto before = entry_snapshot(fx.shot);
    std::string error;
    std::vector<uint8_t> out;

    CHECK(fx.shot.write(out, error), "real-edit: write unedited");
    CHECK(out == fx.original, "real-edit: unedited bytes identical");

    CHECK(fx.shot.reset(61, fx.history.data(), error), "real-edit: reset op 61");
    CHECK(fx.shot.is_edited(), "real-edit: reset marks edited");
    CHECK(fx.shot.photos_for(61).empty(), "real-edit: entries cleared");
    std::vector<uint8_t> edited;
    CHECK(fx.shot.write(edited, error), "real-edit: write edited");
    CHECK(edited != fx.original, "real-edit: edited bytes differ");

    fx.shot.undo_all();
    CHECK(!fx.shot.is_edited(), "real-edit: undo clears edited");
    for (size_t i = 0; i < fx.shot.entries().size(); ++i) {
        CHECK(std::memcmp(fx.shot.entries()[i].bytes, before[i].data(), kPhotoEntrySize) == 0,
              "real-edit: undo restores entry bytes");
    }
    std::vector<uint8_t> undone;
    CHECK(fx.shot.write(undone, error), "real-edit: write after undo");
    CHECK(undone == fx.original, "real-edit: undo gives the original bytes");
}

void test_real_save() {
    Fixture fx;
    CHECK(fx.ok, "real-save: fixture");
    if (!fx.ok) return;
    std::string error;
    CHECK(fx.shot.reset(7, fx.history.data(), error), "real-save: reset op 7");
    std::string backup;
    CHECK(fx.shot.save(fx.dir.backups().string(), backup, error), "real-save: save");
    if (!error.empty()) std::fprintf(stderr, "real save error: %s\n", error.c_str());
    CHECK(!backup.empty() && fs::exists(backup), "real-save: backup exists");
    CHECK(read_file(backup) == fx.original, "real-save: backup equals original");
    CHECK(fx.shot.warning().empty(), "real-save: no warning");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".old")), "real-save: no .old left");
    CHECK(!fs::exists(fs::path(fx.dir.photo().string() + ".tmp")), "real-save: no .tmp left");
    ScreenshotSave reloaded;
    CHECK(reloaded.load(fx.dir.photo().string(), error), "real-save: reload");
    CHECK(reloaded.photos_for(7).empty(), "real-save: op 7 cleared");

    std::string backup2;
    CHECK(fx.shot.rollback_last_save(error), "real-save: rollback");
    CHECK(read_file(fx.dir.photo()) == fx.original, "real-save: rollback restores");
    CHECK(fx.shot.is_edited(), "real-save: rollback keeps the reset pending");
    CHECK(fx.shot.save(fx.dir.backups().string(), backup2, error), "real-save: retry save");
    ScreenshotSave again;
    CHECK(again.load(fx.dir.photo().string(), error), "real-save: reload retry");
    CHECK(again.photos_for(7).empty(), "real-save: retry wrote the reset");
}

// 3.0.0: two banks of 234-byte records (187 + 135), a 26-byte entry at the
// start of each, two 256.000-byte pools. The reset only clears the 26-byte
// entries and the history bit; descriptors, pools and 208 B metadata are kept.
void test_v300_real() {
    std::error_code ignored;
    if (!fs::exists(kV300PhotoSource) || !fs::exists(kV300CommonSource)) return;
    TestDir dir;
    fs::copy_file(kV300PhotoSource, dir.photo(), ignored);
    ScreenshotSave shot;
    std::string error;
    CHECK(shot.load(dir.photo().string(), error), "v300: load SCSHDAT");
    if (!shot.loaded()) { std::fprintf(stderr, "v300 load error: %s\n", error.c_str()); return; }
    CHECK(shot.entries().size() == 322, "v300: 322 photo entries (187 + 135)");
    const std::vector<uint8_t> payload = cmndat_payload(kV300CommonSource);
    std::vector<uint8_t> history(kPhotoHistorySize, 0);
    if (payload.size() >= kV300PhotoHistoryOffset + kPhotoHistorySize) {
        std::memcpy(history.data(), payload.data() + kV300PhotoHistoryOffset,
                    kPhotoHistorySize);
    }
    CHECK(ScreenshotSave::is_completed(history.data(), 3), "v300: op 3 completed");
    CHECK(shot.photos_for(3).size() == 2, "v300: op 3 has two photos");
    size_t size = 0;
    const uint8_t* jpeg = shot.preview(3, size);
    CHECK(jpeg != nullptr && size > 4 && jpeg[0] == 0xFF && jpeg[1] == 0xD8,
          "v300: preview op 3");
    CHECK(shot.reset_error(3).empty(), "v300: op 3 can reset");
    CHECK(!shot.photos_for(0).empty(), "v300: album photos are not photo ops");
    CHECK(shot.reset(3, history.data(), error), "v300: reset op 3");
    if (!error.empty()) std::fprintf(stderr, "v300 reset error: %s\n", error.c_str());
    CHECK(!ScreenshotSave::is_completed(history.data(), 3), "v300: history bit cleared");
    CHECK(shot.photos_for(3).empty(), "v300: entries cleared");
    std::vector<uint8_t> out;
    CHECK(shot.write(out, error), "v300: write");
    CHECK(get_u32(out, 4) == 0x04000202, "v300: version preserved");
    TestDir reload_dir;
    write_file(reload_dir.photo(), out);
    CHECK(fs::exists(reload_dir.photo()), "v300: write temp");
    ScreenshotSave reloaded;
    CHECK(reloaded.load(reload_dir.photo().string(), error), "v300: reload");
    CHECK(reloaded.entries().size() == 322, "v300: reload 322 photo entries");
    CHECK(reloaded.photos_for(3).empty(), "v300: reset persisted");
    CHECK(!reloaded.photos_for(0).empty(), "v300: album photos preserved");

    // The transactional save/rollback path is version-independent, but exercise
    // it on a 3.0.0 file too.
    std::string backup;
    CHECK(shot.save(dir.backups().string(), backup, error), "v300: save");
    CHECK(!backup.empty() && fs::exists(backup), "v300: backup exists");
    ScreenshotSave saved;
    CHECK(saved.load(dir.photo().string(), error), "v300: reload after save");
    CHECK(saved.photos_for(3).empty(), "v300: save persisted");
    CHECK(shot.rollback_last_save(error), "v300: rollback");
    ScreenshotSave rolled;
    CHECK(rolled.load(dir.photo().string(), error), "v300: reload after rollback");
    CHECK(rolled.photos_for(3).size() == 2, "v300: rollback restores op 3");

    // Regression for the bank-1 descriptor table: putting a photo-looking
    // 26-byte record at 44.506 (0xADDA, the bank-1 descriptors) must not become
    // a third photo of op 3 nor be overwritten by a reset.
    const std::vector<uint8_t> real_file = read_file(kV300PhotoSource);
    const uint32_t real_length = get_u32(real_file, 0x10);
    std::vector<uint8_t> raw300 = inflate_all(real_file.data() + kPhotoHeaderSize,
                                              real_length - kPhotoHeaderSize);
    if (raw300.size() == 0x4EEE37Du) {
        const size_t extra = 748u + 187u * 234u;
        write_u64(raw300.data() + extra, 60);
        put_u32(raw300, extra + 20, 3);
        raw300[extra + 24] = 0;
        raw300[extra + 25] = 1;
        std::vector<uint8_t> fake = compress_stream(raw300);
        put_u32(fake, 0, 0x31227687);
        put_u32(fake, 4, 0x04000202);
        put_u32(fake, 8, 0x40001);
        put_u32(fake, 0x0C, 0);
        put_u32(fake, 0x10, static_cast<uint32_t>(fake.size()));
        TestDir fake_dir;
        write_file(fake_dir.photo(), fake);
        ScreenshotSave second;
        CHECK(second.load(fake_dir.photo().string(), error), "v300b: load synthetic second table");
        CHECK(second.photos_for(3).size() == 2, "v300b: second table is not a photo op");
        std::vector<uint8_t> history2(kPhotoHistorySize, 0);
        history2[3] = 1;
        CHECK(second.reset(3, history2.data(), error), "v300b: reset op 3");
        std::vector<uint8_t> out2;
        CHECK(second.write(out2, error), "v300b: write");
        std::vector<uint8_t> after = inflate_all(out2.data() + kPhotoHeaderSize,
                                                 get_u32(out2, 0x10) - kPhotoHeaderSize);
        CHECK(after.size() == raw300.size(), "v300b: payload size");
        if (after.size() == raw300.size()) {
            CHECK(std::memcmp(after.data() + extra, raw300.data() + extra, 26) == 0,
                  "v300b: second table preserved");
        }

        // Bank 1 is real: a record at 0xAFF6 + 10 * 234 (0xB91A) with global
        // slot 197, op id 3 (u8 at +20; +21 is aspect/color, not op), kind 1.
        // It must be listed and cleared together with the primary bank, and a
        // descriptor/JPEG must be left untouched.
        std::vector<uint8_t> raw300b = inflate_all(
            real_file.data() + kPhotoHeaderSize, real_length - kPhotoHeaderSize);
        const size_t second_record = 0xAFF6u + 10u * 234u;
        const size_t second_desc = 0xADDAu + 10u * 4u;
        const size_t second_image = 0x2DF8B7Du + 10u * 256000u;
        write_u64(raw300b.data() + second_record, 197);
        raw300b[second_record + 20] = 3;
        raw300b[second_record + 21] = 7;  // aspect/color: must not become op 0x0703
        raw300b[second_record + 24] = 0;
        raw300b[second_record + 25] = 1;
        put_u32(raw300b, second_desc, 1000);
        raw300b[second_image] = 0xFF;
        raw300b[second_image + 1] = 0xD8;
        raw300b[second_image + 998] = 0xFF;
        raw300b[second_image + 999] = 0xD9;
        // A second bank-1 photo, op 25 / global slot 198, to exercise preview
        // and a reset that is not in the primary bank.
        const size_t second2 = 0xAFF6u + 11u * 234u;
        const size_t desc2 = 0xADDAu + 11u * 4u;
        const size_t image2 = 0x2DF8B7Du + 11u * 256000u;
        write_u64(raw300b.data() + second2, 198);
        raw300b[second2 + 20] = 25;
        raw300b[second2 + 24] = 0;
        raw300b[second2 + 25] = 1;
        put_u32(raw300b, desc2, 1000);
        raw300b[image2] = 0xFF;
        raw300b[image2 + 1] = 0xD8;
        raw300b[image2 + 998] = 0xFF;
        raw300b[image2 + 999] = 0xD9;
        std::vector<uint8_t> fakeb = compress_stream(raw300b);
        put_u32(fakeb, 0, 0x31227687);
        put_u32(fakeb, 4, 0x04000202);
        put_u32(fakeb, 8, 0x40001);
        put_u32(fakeb, 0x0C, 0);
        put_u32(fakeb, 0x10, static_cast<uint32_t>(fakeb.size()));
        TestDir fakeb_dir;
        write_file(fakeb_dir.photo(), fakeb);
        ScreenshotSave bank1;
        CHECK(bank1.load(fakeb_dir.photo().string(), error), "v300b: load bank 1");
        CHECK(bank1.photos_for(3).size() == 3, "v300b: bank 1 photo found");
        CHECK(bank1.photos_for(25).size() == 1, "v300b: bank 1 op 25 found");
        size_t preview_size = 0;
        const uint8_t* preview_bank1 = bank1.preview(25, preview_size);
        CHECK(preview_bank1 != nullptr && preview_size == 1000 && preview_bank1[0] == 0xFF &&
                  preview_bank1[1] == 0xD8,
              "v300b: preview from bank 1");
        std::vector<uint8_t> history3(kPhotoHistorySize, 0);
        history3[3] = 1;
        history3[25] = 1;
        CHECK(bank1.reset(3, history3.data(), error), "v300b: reset both banks");
        CHECK(bank1.reset(25, history3.data(), error), "v300b: reset bank 1 op 25");
        CHECK(bank1.photos_for(3).empty(), "v300b: both banks cleared");
        CHECK(bank1.photos_for(25).empty(), "v300b: bank 1 op 25 cleared");
        CHECK(!ScreenshotSave::is_completed(history3.data(), 3), "v300b: history cleared");
        CHECK(!ScreenshotSave::is_completed(history3.data(), 25), "v300b: op 25 history cleared");
        std::vector<uint8_t> outb;
        CHECK(bank1.write(outb, error), "v300b: write both banks");
        std::vector<uint8_t> afterb = inflate_all(outb.data() + kPhotoHeaderSize,
                                                  get_u32(outb, 0x10) - kPhotoHeaderSize);
        if (afterb.size() == raw300b.size()) {
            CHECK(afterb[second_record] == 0xFF && afterb[second_record + 1] == 0xFF,
                  "v300b: bank 1 record cleared");
            CHECK(std::memcmp(afterb.data() + second_desc, raw300b.data() + second_desc, 4) == 0,
                  "v300b: bank 1 descriptor preserved");
            CHECK(std::memcmp(afterb.data() + second_image, raw300b.data() + second_image,
                              1000) == 0,
                  "v300b: bank 1 image preserved");
            CHECK(afterb[second2] == 0xFF && afterb[second2 + 1] == 0xFF,
                  "v300b: bank 1 op 25 record cleared");
        }

        // Wrong bank: a primary record cannot use a bank-1 slot.
        std::vector<uint8_t> wrongbank = raw300b;
        write_u64(wrongbank.data() + 748u + 3u * 234u, 200);
        std::vector<uint8_t> wrongfile = compress_stream(wrongbank);
        put_u32(wrongfile, 0, 0x31227687);
        put_u32(wrongfile, 4, 0x04000202);
        put_u32(wrongfile, 8, 0x40001);
        put_u32(wrongfile, 0x0C, 0);
        put_u32(wrongfile, 0x10, static_cast<uint32_t>(wrongfile.size()));
        TestDir wrong_dir;
        write_file(wrong_dir.photo(), wrongfile);
        ScreenshotSave wrong;
        CHECK(!wrong.load(wrong_dir.photo().string(), error), "v300b: wrong bank slot rejected");

        // Non-zero 208 B metadata cancels the reset before touching anything.
        std::vector<uint8_t> decorated = raw300b;
        decorated[748u + 3u * 234u + 26u] = 1;
        std::vector<uint8_t> decofile = compress_stream(decorated);
        put_u32(decofile, 0, 0x31227687);
        put_u32(decofile, 4, 0x04000202);
        put_u32(decofile, 8, 0x40001);
        put_u32(decofile, 0x0C, 0);
        put_u32(decofile, 0x10, static_cast<uint32_t>(decofile.size()));
        TestDir deco_dir;
        write_file(deco_dir.photo(), decofile);
        ScreenshotSave deco;
        CHECK(deco.load(deco_dir.photo().string(), error), "v300b: load decorated");
        if (deco.loaded()) {
            CHECK(!deco.reset_error(3).empty(), "v300b: decoration cancels reset");
            std::vector<uint8_t> dhistory(kPhotoHistorySize, 0);
            dhistory[3] = 1;
            CHECK(!deco.reset(3, dhistory.data(), error), "v300b: decorated reset rejected");
            CHECK(ScreenshotSave::is_completed(dhistory.data(), 3),
                  "v300b: decorated history unchanged");
        }
    }
}

void run_real_tests() {
    g_real_mode = true;
    test_real_layout();
    test_real_roundtrip();
    test_real_save();
    g_real_mode = false;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--measure") == 0) {
        return run_measure_child(argv[2], argv[3]);
    }

    test_synthetic_layout();
    test_history_only_reset();
    test_synthetic_roundtrip();
    test_synthetic_corrupted();
    test_synthetic_save();
    test_stat_error_on_old();
    test_synthetic_faults();
    test_release_restored();
    test_recovery_pending();
    test_leftover_old_same_object();
    test_leftover_old_reopen();
    test_rollback_with_leftover_old();
    test_rollback_flow();
    test_rollback_faults();
    test_save_alloc_faults();
    test_rollback_alloc_reopen();
    test_rollback_aux_failure();
    test_photo_journal();
    test_peak_memory(argc > 0 ? argv[0] : "./tests/photo_test");
    test_version_pairs();

    const bool photo_present = fs::exists(kPhotoSource);
    if (photo_present) {
        std::printf("test-save/G00/SCSHDAT.BIN present: running the optional real tests\n");
        run_real_tests();
    } else {
        std::printf("test-save/G00/SCSHDAT.BIN absent: real tests skipped (synthetic only)\n");
    }
    if (fs::exists(kV300PhotoSource) && fs::exists(kV300CommonSource)) {
        std::printf("testsave-v3/G00 present: running the 3.0.0 photo tests\n");
        g_real_mode = true;
        test_v300_real();
        g_real_mode = false;
    } else {
        std::printf("testsave-v3/G00 absent: 3.0.0 photo tests skipped\n");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "photo tests FAILED: %d synthetic checks, %d real checks, %d failed\n",
                     g_synthetic_checks, g_real_checks, g_failures);
        return 1;
    }
    std::printf("photo tests OK: %d synthetic checks, %d real checks\n", g_synthetic_checks,
                g_real_checks);
    return 0;
}
