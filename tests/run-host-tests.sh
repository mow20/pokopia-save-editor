#!/usr/bin/env bash
# Host tests for src/save.cpp, zip/backup/restore and the pure UI logic
# (src/ui_state.cpp). Needs a C++17 compiler and the vendored zlib sources
# (tests/third_party/zlib). Run from the project root:
#   bash tests/run-host-tests.sh
set -euo pipefail

CXX="${CXX:-g++}"
ZLIB=tests/third_party/zlib

"$CXX" -std=c++17 -O2 -Wall -Wextra \
  -I src -I "$ZLIB" \
  tests/host_test.cpp src/save.cpp src/features.cpp src/zip.cpp src/backup.cpp \
  src/manifest.cpp src/log.cpp src/fsio.cpp src/i18n.cpp \
  "$ZLIB"/adler32.c "$ZLIB"/compress.c "$ZLIB"/crc32.c "$ZLIB"/deflate.c \
  "$ZLIB"/inflate.c "$ZLIB"/inftrees.c "$ZLIB"/inffast.c "$ZLIB"/trees.c \
  "$ZLIB"/uncompr.c "$ZLIB"/zutil.c \
  -o tests/host_test

"$CXX" -std=c++17 -O2 -Wall -Wextra -I src \
  tests/ui_test.cpp src/ui_state.cpp src/manifest.cpp src/i18n.cpp \
  -o tests/ui_test

./tests/host_test
./tests/ui_test
