#!/bin/sh
# CPU-only integration; no original GPU program execution or head-unit access.
set -eu
cd "$(dirname "$0")/.."
python3 tools/firmware/embed_stock_renderer_resources.py
mkdir -p build/stock-runtime
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -ffunction-sections -fdata-sections -Wl,-dead_strip \
    tests/stock_live_geometry_test.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/scene_decision.c src/maneuver_render/maneuver.c \
    src/maneuver_render/route_path.c src/maneuver_render/stock_road_geometry.c \
    src/maneuver_render/stock_route_geometry.c src/maneuver_render/stock_original.c \
    src/maneuver_render/stock_camera_animation.c src/maneuver_render/stock_path_trim.c src/maneuver_render/stock_kdk_arrow.c src/maneuver_render/stock_kdk_geometry.c \
    src/maneuver_render/stock_kdk_crossing.c src/maneuver_render/stock_kdk_offset.c \
    src/maneuver_render/stock_material.c src/maneuver_render/stock_resources.c \
    -lm -o build/stock-runtime/live-geometry-test
build/stock-runtime/live-geometry-test
# Retained C scenes use independent current/next geometry with CPU render receivers.
for source in maneuver route_path stock_road_geometry stock_route_geometry stock_original \
    stock_camera_animation stock_path_trim stock_kdk_arrow stock_kdk_geometry stock_kdk_crossing stock_kdk_offset \
    stock_material stock_resources stock_kdk_camera stock_runtime_math; do
    cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/$source.c" \
        -o "build/stock-runtime/live-$source.o"
done
for source in scene geometry layout; do
    cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/scene/$source.c" \
        -o "build/stock-runtime/live-scene-$source.o"
done
c++ -std=c++11 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    -Wl,-dead_strip tests/stock_live_scene_test.cpp \
    build/stock-runtime/live-*.o \
    -lm -o build/stock-runtime/live-scene-test
build/stock-runtime/live-scene-test
c++ -std=c++11 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    -Wl,-dead_strip tools/maneuver/preview_stock_live_geometry.cpp \
    build/stock-runtime/live-*.o \
    -lm -o build/stock-runtime/preview-live-geometry
build/stock-runtime/preview-live-geometry > build/stock-runtime/live-camera-comparison.svg
