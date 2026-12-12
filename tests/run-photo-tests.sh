#!/usr/bin/env bash
# Host tests for src/photo.cpp (G00/SCSHDAT.BIN photo ops).
# Needs a C++17 compiler and the vendored zlib sources
# (tests/third_party/zlib). Run from the project root:
#   bash tests/run-photo-tests.sh
set -euo pipefail

CXX="${CXX:-g++}"
ZLIB=tests/third_party/zlib

"$CXX" -std=c++17 -O2 -Wall -Wextra \
  -I src -I "$ZLIB" \
  tests/photo_test.cpp src/photo.cpp src/fsio.cpp src/log.cpp src/i18n.cpp \
  "$ZLIB"/adler32.c "$ZLIB"/compress.c "$ZLIB"/crc32.c "$ZLIB"/deflate.c \
  "$ZLIB"/inflate.c "$ZLIB"/inftrees.c "$ZLIB"/inffast.c "$ZLIB"/trees.c \
  "$ZLIB"/uncompr.c "$ZLIB"/zutil.c \
  -o tests/photo_test

./tests/photo_test
