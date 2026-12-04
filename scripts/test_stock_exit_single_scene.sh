#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-exit-single.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_exit_single_scene_test.c src/maneuver_render/stock_exit_scene.c \
    src/maneuver_render/stock_exitview.c src/maneuver_render/stock_exit_axis.c \
    src/maneuver_render/stock_exit_curve.c src/maneuver_render/stock_exit_strip.c \
    src/maneuver_render/stock_material.c src/maneuver_render/stock_resources.c \
    src/maneuver_render/stock_kdk_camera.c src/maneuver_render/stock_kdk_arrow.c \
    src/maneuver_render/stock_kdk_geometry.c src/maneuver_render/stock_kdk_crossing.c \
    src/maneuver_render/stock_kdk_offset.c -lm -o "$work/single"
"$work/single"
