#pragma once

#include <cstdint>
#include <string>
#include <vector>

// G00/SCSHDAT.BIN: a 0x40-byte header plus a zlib payload. 2.0.1
// (0x04000006) is kPhotoDataSize bytes: 187 slot sizes (u32 each), 187 26-byte
// entries, an 8-byte gap, the 187 * 256000-byte JPEG pool and two trailer u64
// values. 3.0.0 (0x04000202) is 0x4EEE37D bytes and has two banks: 187 + 135
// records of 234 bytes (26-byte entry + 208 bytes of decoration), two 256.000
// pools, the RocketHouse image and m_bDataInitialized. The layout is chosen in
// photo.cpp. Mirrors PokoHex ScreenshotSave/PhotoOps; no SDL or libnx
// dependency.

constexpr size_t kPhotoHeaderSize = 0x40;
constexpr uint32_t kPhotoVersion201 = 0x04000006;
constexpr uint32_t kPhotoVersion300 = 0x04000202;
constexpr size_t kPhotoDataSize = 0x2DE7603;
constexpr int kPhotoSlotCount = 187;
constexpr int kPhotoEntrySize = 26;
constexpr int kPhotoImageSize = 256000;
constexpr int kPhotoHistorySize = 128;

// CMNDAT version and SCSHDAT version must belong to the same game update:
// 2.0.1 = 0x0200017D + 0x04000006; 3.0.0 = 0x02000258 + 0x04000202.
constexpr bool photo_version_matches(uint32_t save_version, uint32_t photo_version) {
    return (save_version == 0x0200017Du && photo_version == kPhotoVersion201) ||
           (save_version == 0x02000258u && photo_version == kPhotoVersion300);
}

// Persistent marker of a two-file photo transaction. It is written under the
// backup folder *before* SCSHDAT.BIN is replaced and removed only once
// CMNDAT.BIN is confirmed too. The name is derived from save_dir, so a marker
// left by save A never blocks or unlocks save B. If it survives (crash, out of
// memory, failed rollback) the pair may disagree: the app must block saving and
// ask for a full restore from the verified backups, then the marker is deleted
// from the PC.
constexpr const char* kPhotoPairJournal = "photo-pair-journal";
std::string photo_journal_path(const std::string& backup_dir, const std::string& save_dir);
// Path used by the 66cd5b4 build (wrong FNV offset) for the same save folder:
// recognized on load and when refusing a new write, never auto-removed.
std::string photo_journal_previous_path(const std::string& backup_dir,
                                        const std::string& save_dir);
enum class JournalState { Absent, Present, Unknown };
// Absent only when the path for this save does not exist. Present for a
// regular file; Unknown for any other state (unreadable, a directory...), which
// blocks too. The pre-hash marker (photo-pair-journal.txt / .tmp) is also
// recognized and blocks every folder until resolved manually: it does not name
// a save. When found is not null it receives the marker path that matched.
JournalState photo_journal_state(const std::string& backup_dir, const std::string& save_dir,
                                 std::string& error, std::string* found = nullptr);
// Creates the marker for save_dir; refuses when one already exists (never hides
// a pending transaction). False with error when it cannot be written: the caller
// must not touch SCSHDAT.BIN then. Makes backup_dir when missing.
bool photo_journal_write(const std::string& backup_dir, const std::string& save_dir,
                         std::string& error);
// Removes the marker for save_dir; true also when it was already absent. False
// with error when it is still there.
bool photo_journal_remove(const std::string& backup_dir, const std::string& save_dir,
                          std::string& error);

#pragma pack(push, 1)
struct PhotoHeader {
    uint32_t magic;    // 0x31227687
    uint32_t version;  // 0x04000006 (2.0.1) or 0x04000202 (3.0.0)
    uint32_t kind;     // 0x40001
    uint32_t unknown0c;
    int32_t length;    // header + compressed bytes
    uint8_t rest[kPhotoHeaderSize - 0x14];
};
#pragma pack(pop)

static_assert(sizeof(PhotoHeader) == kPhotoHeaderSize, "header must be 0x40 bytes");

struct PhotoEntry {
    int index = 0;
    int bank = 0;  // 0 = 187-entry primary bank, 1 = 135-entry secondary
    uint8_t bytes[kPhotoEntrySize] = {};

    uint64_t slot() const;
    bool empty() const;  // first u64 all 0xFF
    uint32_t op_id() const;  // u8 at +20 (the game serializes a byte)
    uint8_t kind() const;
    // Kind 1 or 4, dword @16 == 0 and byte @24 == 0 (PhotoEntry.CanReset).
    bool can_reset() const;
};

class ScreenshotSave {
public:
    // Loads and validates path(). Clears any rollback/recovery state, so a
    // reopened file starts with no pending undo (the app checks the folder).
    // Refuses while reopen_required(): the disk was restored, but reloading
    // only this file would leave the CMNDAT pair unchecked; reopen the save.
    bool load(const std::string& path, std::string& error);

    bool loaded() const { return loaded_; }
    // True when the disk was restored but the in-memory object could not be
    // rebuilt; the app must reopen the save before writing CMNDAT again.
    bool reopen_required() const { return reopen_required_; }
    // Version of the loaded SCSHDAT header (0 before a load): 2.0.1 is
    // 0x04000006, 3.0.0 is 0x04000202. The UI uses it to refuse a mixed pair.
    uint32_t version() const { return version_; }
    // True when an entry in memory differs from the loaded bytes.
    bool is_edited() const { return !changed_.empty(); }
    // True when a reset only cleared the CMNDAT history bit (no entry changed);
    // the SCSHDAT file itself is untouched but CMNDAT still has a pending edit.
    bool history_pending() const { return history_changed_; }
    // Entries whose bytes differ from the loaded file.
    int changed_count() const { return static_cast<int>(changed_.size()); }
    const std::string& path() const { return path_; }
    const std::vector<PhotoEntry>& entries() const { return entries_; }

    // Entry indices of the op, in slot order (empty when none).
    std::vector<int> photos_for(uint32_t op_id) const;
    // Bytes of the first valid JPEG of the op, kind 4 first; nullptr when
    // none. The pointer stays valid while the save is loaded and unedited.
    const uint8_t* preview(uint32_t op_id, size_t& size) const;

    // Empty when the op may be edited: public id (1..127) and every photo
    // resettable. Otherwise the reason.
    std::string reset_error(uint32_t op_id) const;
    bool can_reset(uint32_t op_id, const uint8_t* history) const;
    // PhotoOps.Reset: clears the op's entries and bit 1 of history[op_id]
    // (the 128-byte PhotoHistory inside the CMNDAT payload; the caller
    // restores those bytes itself on discard). Any non-resettable photo
    // fails without changing anything. Refuses while recovery_pending().
    bool reset(uint32_t op_id, uint8_t* history, std::string& error);
    // Restores the loaded bytes of every entry reset() changed.
    void undo_all();

    // Serialises the file (the original bytes when not edited). Compresses
    // the payload at level 9 and verifies by decompressing the result.
    bool write(std::vector<uint8_t>& out, std::string& error);

    // Safe write at path(), mirroring SaveFile::save: verified loose backup
    // of the current file, .tmp written and checked, the previous file kept
    // as .old until the new one is verified, then removed. Every recovered
    // copy is re-read and compared with the loaded fingerprint before it is
    // called restored. An I/O error while probing the destination, .tmp or
    // .old stops the save before anything is renamed or removed.
    bool save(const std::string& backup_dir, std::string& backup_path, std::string& error);
    // Non-fatal notes of the last save()/rollback (a .old that could not be
    // removed, with the verified copy its bytes match).
    const std::string& warning() const { return warning_; }

    // True when the last save() ended with SCSHDAT.BIN in an unknown state
    // (neither the verified original nor the verified new file). While it is
    // true, save(), reset() and rollback_last_save() refuse: the folder must
    // be checked from a PC or the file reopened. load() clears it.
    bool recovery_pending() const { return recovery_pending_; }

    // The file on disk is still exactly the loaded one: same size and the
    // same FNV-1a fingerprint, read chunk by chunk (nothing is allocated per
    // file size and nothing is modified). A missing file or a read error is
    // false with `error` set.
    bool disk_unchanged(std::string& error) const;

    // Undoes the last successful save(): puts the previous SCSHDAT.BIN back
    // with the same safety as save() (.tmp streamed from the verified backup
    // and checked, current set aside as .old, promote verified, .old removed)
    // and restores the in-memory state to "previous file loaded + the same
    // pending resets", so is_edited() is true again and save() retries.
    // The previous bytes live only in the verified backup file of that save
    // (not in memory). On failure recovery_pending() (unknown disk state) or
    // reopen_required() (disk restored, memory not rebuilt) can become true;
    // the error says which and, when known, the paths to check.
    bool rollback_last_save(std::string& error);
    // True while rollback_last_save() can still undo the last save().
    bool can_rollback() const { return !previous_backup_.empty(); }
    // Called by the app once CMNDAT was saved too: frees the rollback state.
    void forget_last_save();

    // PhotoHistory.IsCompleted: bit 1 of history[index], index 1..127.
    // False for an invalid index or a null history.
    static bool is_completed(const uint8_t* history, int index);

private:
    struct Changed {
        int index = 0;
        uint8_t before[kPhotoEntrySize] = {};
    };

    void set_entry(int index, const uint8_t* data);
    // Validates `file` (header, length, inflate, pool trailers, entries) and
    // fills header_, raw_ and entries_. Clears them on failure.
    bool adopt_file(const std::vector<uint8_t>& file, std::string& error);
    // Re-reads path() into original_file_ after it was released for a save
    // whose own copy had to be dropped (false when the bytes are not ours).
    bool ensure_original_copy();
    void clear_rollback();
    std::string recovery_text() const;

    std::string path_;
    std::vector<uint8_t> header_;
    std::vector<uint8_t> raw_;
    std::vector<uint8_t> original_file_;
    uint64_t original_hash_ = 0;
    size_t original_size_ = 0;
    // Layout of the loaded payload: 2.0.1 (187 entries, 26 B each) or 3.0.0
    // (two banks, 187 + 135 entries of 234 B, with per-photo decoration data
    // after the 26 B entry). Descriptors, pools, RocketHouse and buffers are
    // preserved untouched.
    uint32_t version_ = 0;
    size_t data_size_ = 0;
    int primary_count_ = 0;
    int secondary_count_ = 0;
    int max_slot_count_ = 0;
    size_t entry_stride_ = 0;
    size_t primary_metadata_ = 0;
    size_t secondary_metadata_ = 0;
    size_t primary_pool_start_ = 0;
    size_t secondary_pool_start_ = 0;
    size_t primary_pool_length_ = 0;
    size_t secondary_pool_length_ = 0;
    size_t primary_length_offset_ = 0;
    size_t secondary_length_offset_ = 0;
    std::vector<PhotoEntry> entries_;
    std::vector<Changed> changed_;
    bool loaded_ = false;
    bool reopen_required_ = false;
    bool history_changed_ = false;
    std::string warning_;
    bool recovery_pending_ = false;
    std::string recovery_detail_;

    // Transaction state of the last successful save(): the file that was on
    // the SD before it lives in previous_backup_ (bytes stay on disk, not in
    // memory) and previous_entries_/previous_changed_ are the edits that were
    // pending. rollback_last_save() streams that backup back.
    std::string previous_backup_;
    uint64_t previous_hash_ = 0;
    size_t previous_size_ = 0;
    std::vector<PhotoEntry> previous_entries_;
    std::vector<Changed> previous_changed_;

    // A .old that could not be removed after a save holds exactly the bytes
    // of this verified backup; the next save may retire it.
    std::string leftover_backup_;
};
