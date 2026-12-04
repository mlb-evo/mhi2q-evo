#!/bin/sh
# Host-only checks for the recovered prefix/suffix clipping kernel.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-kdk
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_path_trim_test.c src/maneuver_render/stock_path_trim.c \
    -lm -o build/stock-kdk/stock_path_trim_test
build/stock-kdk/stock_path_trim_test
