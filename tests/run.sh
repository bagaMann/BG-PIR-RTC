#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
for suite in tests/test_*.py; do python3 "$suite"; done
node tests/test_converter.mjs
