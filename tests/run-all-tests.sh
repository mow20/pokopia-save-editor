#!/usr/bin/env bash
# Every host test suite. Run from the project root (see run-host-tests.sh).
set -euo pipefail
bash tests/run-host-tests.sh
bash tests/run-i18n-tests.sh
bash tests/run-game-data-tests.sh
bash tests/run-features-tests.sh
bash tests/run-photo-tests.sh
bash tests/run-feature-diff-tests.sh
