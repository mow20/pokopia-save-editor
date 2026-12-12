#!/usr/bin/env bash
# Host tests for the features layer (src/features.cpp): villagers, function
# flags, abilities, catalogue, item paint and photos, against synthetic 2.0.1
# payloads and the real save in test-save/G00/CMNDAT.BIN.
# Needs a C++17 compiler and the vendored zlib sources (tests/third_party/zlib).
# Run from the project root:
#   bash tests/run-features-tests.sh
set -euo pipefail

CXX="${CXX:-g++}"
ZLIB=tests/third_party/zlib

"$CXX" -std=c++17 -O2 -Wall -Wextra \
  -I src -I "$ZLIB" \
  tests/features_test.cpp src/features.cpp src/save.cpp src/fsio.cpp src/log.cpp src/i18n.cpp \
  "$ZLIB"/adler32.c "$ZLIB"/compress.c "$ZLIB"/crc32.c "$ZLIB"/deflate.c \
  "$ZLIB"/inflate.c "$ZLIB"/inftrees.c "$ZLIB"/inffast.c "$ZLIB"/trees.c \
  "$ZLIB"/uncompr.c "$ZLIB"/zutil.c \
  -o tests/features_test

./tests/features_test
