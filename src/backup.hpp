#pragma once

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

constexpr const char* kPokoEditVersion = "0.8.0";
// Text file at the root of every full-save ZIP: format, save version and the
// inventory (path, size, CRC-32) of every file. Restoring never writes it:
// only G00/B00/S00 are copied back, and only those folders are archived, so
// a manifest left in the save folder by a manual extraction is harmless.
constexpr const char* kBackupManifest = "PokoEdit-backup.txt";
// Journal left by the multi-file restore of PokoEdit 0.4/0.5 (removed in
// 0.6). 0.6 never writes, resolves or deletes it: it only detects it and
// blocks the folder it names (see legacy_journal_check).
constexpr const char* kRestoreJournal = "restore-journal.txt";

struct InventoryEntry {
    std::string name;  // relative to the save folder, '/'-separated
    uint64_t size = 0;
    uint32_t crc = 0;
};

// Compresses G00/B00/S00 (files and folders, empty ones included) into a
// verified ZIP under backup_dir, with the manifest. The ZIP is written as
// ".part", verified, compared with a final inventory of the save (path, size,
// CRC; a file added or changed after it was listed fails the backup) and only
// then published under its final name.
// Refused while backup_dir holds a 0.4/0.5 restore journal for this save
// folder (or one whose folder cannot be read): the save may be half restored.
// Leftover .old copies mark the manifest as partial.
bool backup_full_save(const std::string& save_dir, const std::string& backup_dir,
                      std::string& zip_path, std::string& error);
// Same, also returning the stored inventory (files only). allow_empty: a
// save without any file gives a ZIP with only its folders and the manifest
// (marked partial) instead of failing.
bool backup_full_save_ex(const std::string& save_dir, const std::string& backup_dir,
                         std::string& zip_path, std::vector<InventoryEntry>& inventory,
                         std::string& error, bool allow_empty = false);

struct BackupInfo {
    std::string name;   // file name (save-YYYYMMDD-HHMMSS[-n].zip / CMNDAT-...BIN)
    std::string path;   // full path
    uint64_t size = 0;
    time_t mtime = 0;
    bool full = false;  // true: full-save ZIP, false: loose CMNDAT copy
    bool broken = false;  // too small to be valid (e.g. 0-byte leftover)
    std::string stamp;  // "YYYYMMDD-HHMMSS" taken from the name ("" if absent)
    int suffix = 0;
};

// Lists full ZIPs and loose CMNDAT copies in backup_dir, newest first.
// A missing folder is an empty list, not an error. ".part" files, folders and
// hidden names are ignored; truncated files are listed with broken = true.
bool list_backups(const std::string& backup_dir, std::vector<BackupInfo>& out,
                  std::string& error);
// "2026-12-06 10:20:30" from the name stamp, or from mtime as a fallback.
std::string backup_display_date(const BackupInfo& info);
// Free bytes on the filesystem holding path (statvfs).
bool disk_free_bytes(const std::string& path, uint64_t& free_bytes);

// The one spelling of a save folder used to open, compare, archive, write
// and resolve it: "//" and "/./" collapsed, ".." resolved lexically (never
// above the root), trailing '/' dropped ("sdmc:/" keeps its slash). Case is
// kept. Applied once, before anything is opened.
std::string normalize_save_folder(const std::string& path);
// Folder identity on sdmc:/FAT: the normalized path, ASCII lowercased. Two
// spellings of the same folder give the same key.
std::string save_folder_key(const std::string& path);
bool same_save_folder(const std::string& a, const std::string& b);
// Structure the editor needs before it may edit: G00/CMNDAT.BIN (or its .old,
// recovered on load) and the S00 folder. why: what is missing.
bool save_folder_complete(const std::string& dir, std::string& why);

// ------------------------------------------------------------------ restore
//
// Two simple paths, no journal:
//  - loose CMNDAT (CMNDAT-*.BIN): the only in-place restore. The backup is
//    validated, the current CMNDAT is copied to backup_dir first, the new
//    bytes go to CMNDAT.BIN.tmp (read back), the current file is set aside as
//    CMNDAT.BIN.old, the .tmp is promoted and compared. Any failure puts the
//    original back (or leaves it as .old and says so).
//  - full ZIP (save-*.zip): two folder renames. The ZIP is extracted into a
//    sibling folder "<save>.restored-<stamp>" and checked; the save is
//    renamed to "<save>-old-<stamp>"; the extracted folder is renamed to
//    "<save>". If the last rename fails, the old folder is renamed back.
//    Nothing is ever deleted: the old folder is the rollback (the user
//    deletes it by hand once Pokopia loads), and a temporary folder left by a
//    failure is kept and reported.

// Outcome of a restore. Ok: done and verified completely (or nothing to do).
// Warning: the save was replaced but its integrity is NOT confirmed (the final
// read-back failed or differs); the previous data is kept and must not be
// deleted. Error: the restore failed (execute_restore returned false).
enum class RestoreStatus { Ok, Warning, Error };

// State of the save's current G00/CMNDAT.BIN when a restore is planned.
enum class CurrentCommon { Valid, Absent, Unreadable, Corrupt, UnknownVersion };
const char* current_common_text(CurrentCommon state);

// What a restore would do, computed without touching anything. Shown to the
// user before confirming; execute_restore re-checks it.
struct RestorePlan {
    std::string source;            // backup path
    std::string save_dir;          // normalized
    bool full = false;             // ZIP (true) or loose CMNDAT
    bool has_manifest = false;     // ZIP: PokoEdit manifest whose inventory matches
    bool complete = false;         // ZIP: that manifest says complete
    std::string backup_version;    // CMNDAT version in the backup
    uint32_t backup_version_raw = 0;  // its raw u32 (0 when unknown)
    std::string current_version;   // CMNDAT version in the save ("" unless Valid)
    CurrentCommon current_state = CurrentCommon::Absent;
    uint32_t current_raw_version = 0;  // header version as read (0 if not readable)
    std::string current_state_text;    // detail for the dialog
    // Consent (X) required: a valid CMNDAT of another version, or one that is
    // unreadable, corrupt or of an unknown version. An absent one is not.
    bool version_mismatch = false;
    // Nothing to do: the CMNDAT (or the whole G00/B00/S00 tree) already
    // holds exactly the backup. Executing it changes nothing.
    bool identical = false;
    // CMNDAT restore: the backup and the save's CMNDAT as confirmed.
    std::string common_path;       // save's CMNDAT.BIN (its own case)
    uint64_t backup_size = 0;
    uint32_t backup_crc = 0;
    bool current_present = false;
    uint64_t current_size = 0;
    uint32_t current_crc = 0;
    // ZIP restore: G00/B00/S00 files (size + CRC) and folders to extract.
    std::vector<InventoryEntry> contents;
    std::vector<std::string> folders;
    // ZIP restore: top-level names of the save that are not G00/B00/S00; they
    // move to the old folder with everything else.
    std::vector<std::string> extra;
    // ZIP restore: the destination as confirmed (G00/B00/S00 files with size
    // and CRC, folders, .tmp/.old names). The swap is refused if it changes
    // before the folders are exchanged. current_scanned: false when it could
    // not be read (then any later read must fail the same way).
    bool current_scanned = false;
    std::vector<InventoryEntry> current_files;
    std::vector<std::string> current_dirs;
    std::vector<std::string> current_temps;
    std::string temp_dir;          // ZIP: "<save>.restored-<stamp>" (name chosen on execution)
    std::string old_dir;           // ZIP: "<save>-old-<stamp>" (name chosen on execution)
    uint64_t write_bytes = 0;      // bytes written
    uint64_t needed_bytes = 0;     // free space required
    std::vector<std::string> notes;  // informative lines for the dialog
};

struct RestoreOptions {
    // Required when plan.version_mismatch (other or unidentifiable version).
    bool allow_version_change = false;
};

struct RestoreResult {
    RestoreStatus status = RestoreStatus::Error;
    bool changed = false;     // something was written / the folder was replaced
    // CMNDAT: verified copy of the previous CMNDAT in backup_dir.
    // ZIP: the previous save folder, "<save>-old-<stamp>" (kept, never deleted).
    std::string previous;
    // ZIP: temporary folder kept after a failure ("" when none is left).
    std::string temp_dir;
    // ZIP: the save is NOT at its path (both the last rename and the rollback
    // failed): it is in `previous`, the restored copy in `temp_dir`.
    bool save_missing = false;
    // The save is not in a verified state (CMNDAT: the principal is absent or
    // unverified after a failed rollback; ZIP: save_missing). The editor must
    // stay in recovery mode.
    bool recovery = false;
    int files = 0;            // files written
    std::string warning;      // non-fatal notes
};

bool plan_restore(const std::string& backup_path, bool full, const std::string& save_dir,
                  RestorePlan& plan, std::string& error);
// Runs a confirmed plan. Refuses (without changes) when a 0.4/0.5 journal
// blocks the folder, when the backup or the save changed since the plan, or
// when the version changes without consent. An identical plan changes
// nothing. See the overview above for each path.
bool execute_restore(const RestorePlan& plan, const std::string& backup_dir,
                     const RestoreOptions& options, RestoreResult& result,
                     std::string& error);

// Convenience wrappers: plan + execute (the plan is accepted as is).
bool restore_full_zip(const std::string& zip_path, const std::string& save_dir,
                      const std::string& backup_dir, RestoreResult& result,
                      std::string& error, const RestoreOptions& options = {});
bool restore_cmndat(const std::string& bin_path, const std::string& save_dir,
                    const std::string& backup_dir, RestoreResult& result,
                    std::string& error, const RestoreOptions& options = {});

// ------------------------------------------------- 0.4/0.5 restore journal

// A restore journal left by PokoEdit 0.4/0.5 under backup_dir. 0.6+ cannot
// resolve it: it is only detected, never changed or removed. It is readable
// only with a known header ("PokoEdit restore journal 1" or "2") and exactly
// one complete "save: <folder>" line (ended by a newline; a trailing CR is
// dropped). Anything else (truncated, repeated or missing line, unknown
// format, read error) is unreadable and blocks every folder.
struct LegacyJournal {
    bool present = false;   // the file exists (or its state cannot be checked)
    bool readable = false;  // the save folder it names could be read
    std::string path;
    std::string save_dir;   // folder named by the journal ("" when unreadable)
};
LegacyJournal legacy_journal_check(const std::string& backup_dir);
// True when the journal may concern save_dir: it names that folder, or the
// folder it names cannot be read (then it blocks every folder).
bool legacy_journal_blocks(const LegacyJournal& journal, const std::string& save_dir);

// Test hook: called at every step of execute_restore. CMNDAT: "validated",
// "backup", "staged", "set_aside", "promoted". ZIP: "extract", "extracted",
// "rename_old", "rename_new", "verify" (after both renames, before the final
// read-back), "done". Returning false simulates a crash
// right there (the function returns without any cleanup).
void restore_set_test_hook(std::function<bool(const std::string& step)> hook);

// UI progress: called with the same step names as the test hook, right before
// it. Informative only (no return value): it cannot stop or change a restore.
void restore_set_progress_hook(std::function<void(const std::string& step)> progress);
