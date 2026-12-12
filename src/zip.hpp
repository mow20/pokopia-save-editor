#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// Minimal ZIP writer/reader for save-folder backups (stored/deflate, no ZIP64).
//
// Everything is streamed: the reader only loads the end-of-central-directory
// record and the central directory, and each entry is inflated/copied and
// CRC-checked through 64 KiB buffers. The archive itself is never held in RAM.
//
// Limits (classic ZIP, 32-bit fields):
//   - whole archive  < 4 GiB (offsets are 32 bits; ZIP64 is rejected)
//   - one entry      <= zip_max_entry_bytes() (default 512 MiB, configurable)
//   - all entries    <= zip_max_total_bytes() uncompressed (default 2 GiB),
//                       checked from the central directory before inflating
//   - entries        <= 65535
// Rejected with a specific message: encryption, data descriptors (flag bit 3),
// multi-disk archives, overlapping entries (local records measured with their
// own name/extra lengths; each entry's data must end before the next record)
// and unsupported methods.

constexpr uint64_t kZipMaxArchiveBytes = 0xFFFFFFFFull;
constexpr uint32_t kZipDefaultMaxEntryBytes = 512u * 1024u * 1024u;
constexpr uint64_t kZipDefaultMaxTotalBytes = 2048ull * 1024u * 1024u;

void zip_set_max_entry_bytes(uint32_t bytes);
uint32_t zip_max_entry_bytes();
void zip_set_max_total_bytes(uint64_t bytes);
uint64_t zip_max_total_bytes();

// Extra in-memory entry written after the folder contents.
struct ZipExtraEntry {
    std::string name;
    std::string data;
};

// One central-directory entry. Directories end with '/'.
struct ZipEntryInfo {
    std::string name;
    uint32_t size = 0;  // uncompressed
    uint32_t crc = 0;
    bool dir = false;
};

struct ZipCreateOptions {
    // Top-level folders to archive (e.g. G00, B00, S00); missing ones
    // (ENOENT) are skipped, any other lstat error fails. Empty: the whole
    // source folder.
    std::vector<std::string> roots;
    std::vector<ZipExtraEntry> extra;
    // Optional entry built after every file was written, from the list of
    // entries actually stored (sizes and CRCs as read). Used for the manifest.
    std::string manifest_name;
    std::function<std::string(const std::vector<ZipEntryInfo>&)> manifest;
    // Fails instead of writing a manifest larger than this (0 = no limit).
    uint32_t manifest_max = 0;
    // An archive without any regular file (only folders and the extra/
    // manifest entries) is accepted instead of failing as "vacía".
    bool allow_empty = false;
};

// Writes every regular file and every directory (also empty ones, as "dir/"
// entries). Fails if a file changes size while it is read. flush/fsync/close
// errors are reported and the partial ZIP is removed. entries (optional)
// receives the stored folder entries (not the extra ones).
bool zip_create(const std::string& source_dir, const std::string& zip_path,
                std::string& error, const ZipCreateOptions& options = {},
                std::vector<ZipEntryInfo>* entries = nullptr);
bool zip_verify(const std::string& zip_path, std::string& error);
// Central directory listing (no data read).
bool zip_list(const std::string& zip_path, std::vector<ZipEntryInfo>& out, std::string& error);
// Reads one entry into memory. max_bytes = 0 uses zip_max_entry_bytes(); the
// size is checked before any allocation.
bool zip_read_entry(const std::string& zip_path, const std::string& name,
                    std::vector<uint8_t>& out, std::string& error, uint32_t max_bytes = 0);
// Extracts every entry under dest_dir (which must exist). Names are validated
// before anything is written: absolute paths, "..", ".", empty components,
// ':' , '\\', control characters and case-insensitive duplicates are rejected.
// files receives the relative names of the regular files written.
bool zip_extract_all(const std::string& zip_path, const std::string& dest_dir,
                     std::vector<std::string>& files, std::string& error);
// Extracts the named entries to explicit destination files (entry name ->
// path). Every destination must not exist (O_EXCL). Each file is CRC-checked,
// flushed and fsync'ed; created receives the destinations that were written
// completely (a failing one is removed). Stops at the first error.
bool zip_extract_entries(const std::string& zip_path,
                         const std::vector<std::pair<std::string, std::string>>& items,
                         std::vector<std::string>& created, std::string& error);
// Test hook: called with the full path of every regular file right before
// zip_create reads it (lets host tests change a file mid-backup).
void zip_set_test_hook(std::function<void(const std::string& path)> before_read);
// UI progress: called with the full path of every regular file zip_create is
// about to read. Informative only; it cannot change the result.
void zip_set_progress_hook(std::function<void(const std::string& path)> progress);
// True when name is a safe relative '/'-separated path (see zip_extract_all).
bool zip_safe_name(const std::string& name);
