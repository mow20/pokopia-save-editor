#pragma once

#include <cstdint>
#include <string>
#include <vector>

// 0x130-byte header + zlib payload, as used by G00/CMNDAT.BIN.
#pragma pack(push, 1)
struct SaveHeader {
    uint32_t magic;      // 0x31227687
    uint32_t version;    // 0x02000046 (1.0.4) / 0x0200017D (2.0.1) / 0x02000258 (3.0.0)
    uint32_t kind;       // 0x40001
    uint32_t unknown0c;
    int32_t length;      // header + compressed bytes
    uint8_t rest[0x130 - 0x14];
};
#pragma pack(pop)

static_assert(sizeof(SaveHeader) == 0x130, "header must be 0x130 bytes");

struct SaveLayout {
    uint32_t version;
    const char* label;
    size_t data_size;
    size_t name_offset;
    size_t inventory_offset;
    size_t life_coins_offset;  // 0 when the field is not editable
    size_t obtained_offset;    // byte per item id, 0 when absent
    int obtained_count;        // ids covered by obtained_offset (0 when absent)
    int item_count;            // valid inventory item ids (4600 / 6000)
};

const SaveLayout* save_layout_for(uint32_t version);

// Validates a CMNDAT image without touching any file: magic, kind, supported
// version, active length and full zlib payload. version receives the header
// version on success.
bool save_validate_bytes(const std::vector<uint8_t>& file, uint32_t& version,
                         std::string& error);
// Same for a file on disk; bytes receives exactly what was validated.
bool save_validate_file(const std::string& path, std::vector<uint8_t>& bytes,
                        uint32_t& version, std::string& error);
// "2.0.1 (0x0200017D)" or "desconocida (0x...)".
std::string save_version_text(uint32_t version);
// Verified loose copy of data as dir/CMNDAT-<stamp>[-n].BIN: written as
// ".part" (O_EXCL), read back, compared and only then published.
bool save_write_backup_copy(const std::string& dir, const std::vector<uint8_t>& data,
                            std::string& out_path, std::string& error);

struct ItemSlot {
    uint8_t bytes[5] = {0, 0, 0, 0, 0};

    uint32_t raw() const;
    void set_raw(uint32_t value);
    uint16_t item_id() const { return static_cast<uint16_t>(raw() & 0x1FFF); }
    uint8_t count() const { return bytes[4]; }
    bool empty() const { return item_id() == 0; }
    void set_item(uint16_t id, int quantity);
};

class SaveFile {
public:
    static constexpr int kInventoryCount = 130;
    static constexpr int kNameSize = 25;
    static constexpr int kNameCount = 9;

    bool load(const std::string& path, std::string& error);
    // Writes the edited save: verified loose backup (published from .part),
    // .tmp written and checked, previous file kept as .old until the new one
    // is verified. A CMNDAT.BIN.old left by something else is archived (or
    // removed if identical to the current file), never deleted unseen.
    bool save(const std::string& backup_dir, std::string& backup_path, std::string& error);
    // Non-fatal notes of the last save(): an archived stray .old, a .old that
    // could not be removed (pending cleanup). Empty when there is none.
    const std::string& warning() const { return warning_; }
    bool backup_now(const std::string& backup_dir, std::string& backup_path,
                    std::string& error);

    bool loaded() const { return loaded_; }
    // Highest inventory id valid for this layout: 4600 in 1.0.4/2.0.1, 6000
    // in 3.0.0. The picker and the add path must not write beyond it.
    int item_limit() const { return layout_ ? layout_->item_count : 0; }
    bool dirty() const { return dirty_; }
    bool recovered() const { return recovered_; }
    // True only when the file at path() is still byte-identical to the one
    // loaded (or to the one the last save() wrote): same size and fingerprint
    // save() uses to detect "the file changed on the SD". Read-only; a missing
    // file or a read error is false with a Spanish error.
    bool disk_unchanged(std::string& error) const;
    // What path() holds after a failed or interrupted save():
    //  - Original:    still the file this object loaded (nothing was replaced);
    //  - NewVerified: exactly the new file save() verified before it failed or
    //                 threw (fingerprint stored before touching the SD);
    //  - Unknown:     anything else (missing, partial, changed by another tool).
    // handle_save uses it to decide whether rolling back SCSHDAT.BIN is safe:
    // only against Original; NewVerified is a finished save to adopt.
    enum class DiskState { Original, NewVerified, Unknown };
    DiskState disk_state(std::string& error) const;
    // Confirms the NewVerified file as the new baseline after save() threw
    // after promoting and verifying it. False (with error) when the file on
    // the SD is not that exact file; nothing is written.
    bool adopt_pending(std::string& error);
    bool life_coins_editable() const {
        return layout_ != nullptr && layout_->life_coins_offset != 0;
    }
    const std::string& path() const { return path_; }
    const SaveLayout* layout() const { return layout_; }
    const std::string& player_name() const { return player_name_; }
    bool name_valid() const { return name_valid_; }
    bool set_player_name(const std::string& name, std::string& error);

    int32_t life_coins() const;
    void set_life_coins(int32_t value);

    ItemSlot& item(int index) { return items_[index]; }
    const ItemSlot& item(int index) const { return items_[index]; }

    // The decompressed CMNDAT payload the layout offsets refer to (see
    // features.hpp). Inventory slots live in items_ until save() folds them in.
    std::vector<uint8_t>& payload() { return data_; }
    const std::vector<uint8_t>& payload() const { return data_; }
    // The payload as loaded (for per-feature diffs).
    const std::vector<uint8_t>& original_payload() const { return original_data_; }

    // Marks the item as collected so the game lists it (0x43, like PokoHex).
    void mark_item_collected(uint16_t id);
    bool item_collected(uint16_t id) const {
        if (!layout_ || layout_->obtained_offset == 0 ||
            id >= static_cast<uint16_t>(layout_->obtained_count))
            return false;
        return data_[layout_->obtained_offset + id] != 0;
    }

    void mark_dirty() { dirty_ = true; }
    // Rebuild derived values (player name) after an edit.
    void refresh();

    // The one comparison everything uses (badge, B prompt, confirmation and
    // save()): true when the bytes save() would write differ from the loaded
    // ones. dirty() only means "something was touched".
    bool has_changes() const;
    // Number of payload bytes that differ (for the rare "other data" line).
    size_t changed_bytes() const;
    // Items whose collection flag goes from 0 to set (0 on 1.0.4: no flags).
    int newly_collected() const;
    // Name fields (0..8) that hold the active name, fixed at load time.
    const std::vector<int>& name_fields() const { return name_fields_; }

private:
    std::string path_;
    std::vector<uint8_t> header_;
    std::vector<uint8_t> data_;
    std::vector<uint8_t> original_data_;
    size_t original_file_size_ = 0;
    uint64_t original_hash_ = 0;
    // Fingerprint of the file the current save() verified before touching the
    // SD copy. Kept after a failure so disk_state() can tell a finished
    // promotion from an unknown state; cleared at the next save().
    size_t pending_size_ = 0;
    uint64_t pending_hash_ = 0;
    bool pending_valid_ = false;
    std::vector<ItemSlot> items_;
    const SaveLayout* layout_ = nullptr;
    std::vector<int> name_fields_;
    std::string loaded_name_;
    std::string player_name_;
    bool name_valid_ = true;
    bool loaded_ = false;
    bool dirty_ = false;
    bool recovered_ = false;
    std::string warning_;
};
