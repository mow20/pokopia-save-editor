#!/usr/bin/env bash
# Host tests for the feature diff (src/feature_diff.cpp): Spanish lines for
# villager, ability, flag, catalogue and photo edits, against the real save in
# test-save/G00/CMNDAT.BIN (read-only fixture) plus a crude timing check.
# Needs a C++17 compiler and the vendored zlib sources (tests/third_party/zlib).
# Run from the project root:
#   bash tests/run-feature-diff-tests.sh
set -euo pipefail

if [ ! -d romfs/data ] || [ ! -f romfs/items/es.txt ]; then
  echo "romfs/data or romfs/items missing: feature-diff tests skipped"
  exit 0
fi

CXX="${CXX:-g++}"
ZLIB=tests/third_party/zlib

"$CXX" -std=c++17 -O2 -Wall -Wextra \
  -I src -I "$ZLIB" \
  tests/feature_diff_test.cpp src/feature_diff.cpp src/features.cpp src/game_data.cpp \
  src/save.cpp src/fsio.cpp src/log.cpp src/i18n.cpp \
  "$ZLIB"/adler32.c "$ZLIB"/compress.c "$ZLIB"/crc32.c "$ZLIB"/deflate.c \
  "$ZLIB"/inflate.c "$ZLIB"/inftrees.c "$ZLIB"/inffast.c "$ZLIB"/trees.c \
  "$ZLIB"/uncompr.c "$ZLIB"/zutil.c \
  -o tests/feature_diff_test

./tests/feature_diff_test
