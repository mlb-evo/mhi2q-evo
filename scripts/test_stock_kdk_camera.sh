#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-kdk
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_kdk_camera_test.c src/maneuver_render/stock_kdk_camera.c \
    src/maneuver_render/stock_resources.c -lm -o build/stock-kdk/stock_kdk_camera_test
build/stock-kdk/stock_kdk_camera_test
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_camera_animation_test.c src/maneuver_render/stock_camera_animation.c \
    src/maneuver_render/stock_resources.c -lm -o build/stock-kdk/stock_camera_animation_test
build/stock-kdk/stock_camera_animation_test
