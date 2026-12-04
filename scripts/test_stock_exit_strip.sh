#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-exit-strip.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_exit_strip_test.c src/maneuver_render/stock_exit_strip.c \
    src/maneuver_render/stock_exit_curve.c -lm -o "$work/strips"
"$work/strips"
