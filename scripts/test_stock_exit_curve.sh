#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-exit-curve.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_exit_curve_test.c src/maneuver_render/stock_exit_curve.c \
    src/maneuver_render/stock_kdk_geometry.c src/maneuver_render/stock_kdk_crossing.c \
    src/maneuver_render/stock_kdk_offset.c src/maneuver_render/stock_kdk_arrow.c \
    src/maneuver_render/stock_resources.c -lm -o "$work/curves"
"$work/curves"
