#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-exit-axis.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_exit_axis_test.c src/carplay_manager/navigation/view_selection.c \
    src/maneuver_render/stock_exit_axis.c \
    src/maneuver_render/stock_exit_curve.c src/maneuver_render/stock_resources.c \
    -lm -o "$work/axis"
"$work/axis"
