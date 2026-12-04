#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-kdk
for source in tests/stock_kdk_geometry_test.c tests/stock_kdk_crossing_test.c tests/stock_kdk_path_test.c tests/stock_kdk_arrow_test.c; do
    binary="build/stock-kdk/$(basename "$source" .c)"
    cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        "$source" src/maneuver_render/stock_kdk_geometry.c \
        src/maneuver_render/stock_kdk_crossing.c src/maneuver_render/stock_kdk_offset.c src/maneuver_render/stock_kdk_arrow.c src/maneuver_render/stock_resources.c -lm -o "$binary"
    "$binary"
done
