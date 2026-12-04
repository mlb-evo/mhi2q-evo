#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-material
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_material_test.c src/maneuver_render/stock_material.c \
    src/maneuver_render/stock_resources.c -lm -o build/stock-material/material-test
build/stock-material/material-test
# Real platform GL declarations, mocked entry points: no context or GPU needed.
cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    tests/stock_specular_test.c src/maneuver_render/stock_specular.c src/maneuver_render/stock_program.c \
    src/maneuver_render/stock_material.c src/maneuver_render/stock_resources.c \
    -lm -o build/stock-material/specular-test
build/stock-material/specular-test

cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    tests/stock_scene_test.c tools/maneuver/research/stock_scene.c tools/maneuver/research/stock_scene_prepare.c \
    src/maneuver_render/stock_program.c tools/maneuver/research/stock_road.c src/maneuver_render/stock_specular.c \
    src/maneuver_render/stock_material.c src/maneuver_render/stock_resources.c \
    src/maneuver_render/stock_kdk_geometry.c src/maneuver_render/stock_kdk_crossing.c \
    src/maneuver_render/stock_kdk_offset.c src/maneuver_render/stock_kdk_arrow.c \
    src/maneuver_render/stock_kdk_camera.c -lm -o build/stock-material/scene-test
build/stock-material/scene-test
