#!/bin/sh
# Host-only replay of actual maneuver animation, with CPU geometry receivers.
set -eu
cd "$(dirname "$0")/.."
python3 tools/firmware/embed_stock_renderer_resources.py
mkdir -p build/stock-animation
for source in maneuver route_path stock_road_geometry stock_route_geometry stock_original \
    stock_camera_animation stock_path_trim stock_kdk_arrow stock_kdk_geometry stock_kdk_crossing stock_kdk_offset \
    stock_material stock_resources stock_kdk_camera stock_runtime_math; do
    cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g -O1 \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/$source.c" \
        -o "build/stock-animation/$source.o"
done
for source in scene geometry layout; do
    cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/scene/$source.c" \
        -o "build/stock-animation/scene-$source.o"
done
c++ -std=c++11 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g -O1 \
    -Wl,-dead_strip tests/stock_live_animation_test.cpp \
    tools/maneuver/live_animation_receiver.cpp \
    build/stock-animation/*.o \
    -lm -o build/stock-animation/replay-test
build/stock-animation/replay-test > build/stock-animation/replay.json
python3 tools/maneuver/preview_stock_live_animation.py
