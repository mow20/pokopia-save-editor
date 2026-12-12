#!/usr/bin/env bash
# Host tests for the pure i18n module (src/i18n.cpp).
# Needs a C++17 compiler. Run from the project root:
#   bash tests/run-i18n-tests.sh
set -euo pipefail
cd "$(dirname "$0")/.."

CXX="${CXX:-g++}"

"$CXX" -std=c++17 -O2 -Wall -Wextra -I src \
  tests/i18n_test.cpp src/i18n.cpp -o tests/i18n_test

./tests/i18n_test
