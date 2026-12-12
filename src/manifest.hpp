#pragma once

// Parser of the PokoEdit backup manifest (PokoEdit-backup.txt), shared by the
// restore backend (backup.cpp) and the Backups list (ui_state.cpp), so both
// read exactly the same thing. No file access.
//
// Strict where it matters for retirements: the first line must be
// "PokoEdit backup", every control field (format, app, created, source,
// save_version, complete, contents, restore) may appear at most once, and a
// malformed "file:" line fails the whole manifest. Other unknown keys are
// ignored (they carry no permission).

#include <cstdint>
#include <string>
#include <vector>

struct ManifestFile {
    std::string name;
    uint64_t size = 0;
    uint32_t crc = 0;
};

struct ManifestData {
    int format = -1;          // -1: absent or not a plain decimal number
    bool complete = false;    // only the exact line "complete: yes"
    std::string reason;       // "complete: no (reason)"
    std::string save_version;
    std::string created;
    std::string app;
    std::string source;
    std::vector<std::string> dirs;   // "dir: X/" lines
    std::vector<ManifestFile> files; // "file: size crc name" lines
};

bool manifest_parse(const std::string& text, ManifestData& out, std::string& error);
