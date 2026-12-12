#!/usr/bin/env bash
# Host tests for the pure game data module (src/game_data.cpp).
# Needs a C++17 compiler. Run from the project root:
#   bash tests/run-game-data-tests.sh
set -euo pipefail
cd "$(dirname "$0")/.."

if [ ! -d romfs/data ] || [ ! -f romfs/items/es.txt ]; then
  echo "romfs/data or romfs/items missing: game-data tests skipped"
  exit 0
fi

CXX="${CXX:-g++}"

"$CXX" -std=c++17 -O2 -Wall -Wextra -I src \
  tests/game_data_test.cpp src/game_data.cpp src/i18n.cpp -o tests/game_data_test

./tests/game_data_test
