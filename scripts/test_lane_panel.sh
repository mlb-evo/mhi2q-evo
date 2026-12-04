#!/bin/sh
# Public C lane-panel API and draw receivers; no GL context.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/lane-panel
cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    tests/lane_panel_test.c src/maneuver_render/lane_panel.c -lm -o build/lane-panel/test
build/lane-panel/test
