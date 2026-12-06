#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
[ "$#" -eq 1 ] || {
    echo "usage: $0 /path/to/P470/BalticStates_Basic.psf" >&2
    exit 2
}
work=$(mktemp -d "${TMPDIR:-/tmp}/stock-psf-lanes.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_psf_lane_split_test.c src/carplay_manager/navigation/map_match.c \
    src/carplay_manager/navigation/stock_psf_scene.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/scene_decision.c third_party/lzma/LzmaDec.c \
    src/common/navigation/exit_junction.c src/common/navigation/exit_identifier.c \
    src/common/navigation/exit_records.c src/common/navigation/exit_rules.c \
    src/common/navigation/exit_model.c \
    -lm -o "$work/split"
"$work/split" "$@"
