#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
[ "$#" -ge 1 ] && [ "$#" -le 2 ] || {
    echo "usage: $0 /path/to/P470/BalticStates_Basic.psf [/path/to/saved/exitview]" >&2
    exit 2
}
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-psf-lanes.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_psf_lane_split_test.c src/carplay_manager/navigation/map_match.c \
    src/carplay_manager/navigation/stock_psf_scene.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/scene_decision.c third_party/lzma/LzmaDec.c \
    src/maneuver_render/stock_exit_scene.c src/maneuver_render/stock_exitview.c \
    src/maneuver_render/stock_exit_axis.c src/maneuver_render/stock_exit_curve.c \
    src/maneuver_render/stock_exit_strip.c src/maneuver_render/stock_material.c \
    src/maneuver_render/stock_resources.c src/maneuver_render/stock_kdk_camera.c \
    src/maneuver_render/stock_kdk_arrow.c src/maneuver_render/stock_kdk_geometry.c \
    src/maneuver_render/stock_kdk_crossing.c src/maneuver_render/stock_kdk_offset.c \
    -lm -o "$work/split"
"$work/split" "$@"
