#!/bin/sh
# Actual composition code with GL receivers only; no native GPU or package.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-composition
cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -Isrc/common \
    -ffunction-sections -fdata-sections -Wl,-dead_strip -fsanitize=address,undefined -g \
    tests/renderer_composition_test.c -lm -o build/stock-composition/composition-test
build/stock-composition/composition-test
