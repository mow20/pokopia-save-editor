// Small CLI used to validate the ZIP writer with external tools (Python zipfile).
// Usage: zip_cli <save-dir> <backup-dir>
// Build: g++ -std=c++17 -Isrc -Itests/third_party/zlib tests/zip_cli.cpp src/backup.cpp src/manifest.cpp src/fsio.cpp src/log.cpp
//        src/zip.cpp src/save.cpp tests/third_party/zlib/*.c -o zip_cli

#include "backup.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <save-dir> <backup-dir>\n", argv[0]);
        return 2;
    }
    std::string zip;
    std::string error;
    if (!backup_full_save(argv[1], argv[2], zip, error)) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        return 1;
    }
    std::printf("%s\n", zip.c_str());
    return 0;
}
