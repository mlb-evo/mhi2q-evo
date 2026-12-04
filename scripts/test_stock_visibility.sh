#!/bin/sh
# Host verification only; no renderer package or head-unit access.
set -eu
cd "$(dirname "$0")/.."
python3 tools/firmware/embed_stock_renderer_resources.py
mkdir -p build/stock-visibility
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_visibility_test.c -lm -o build/stock-visibility/visibility-test
build/stock-visibility/visibility-test
python3 tests/stock_visibility_resources_test.py
