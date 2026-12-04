#!/bin/sh
# Original saved resource bytes + controlled GL receivers, not GPU execution.
set -eu
cd "$(dirname "$0")/.."
python3 tools/firmware/embed_stock_renderer_resources.py
mkdir -p build/stock-runtime
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_runtime_math_test.c src/maneuver_render/stock_runtime_math.c -lm -o build/stock-runtime/math-test
build/stock-runtime/math-test
cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    tests/stock_runtime_test.c src/maneuver_render/stock_original.c src/maneuver_render/stock_runtime.c src/maneuver_render/stock_runtime_math.c \
    src/maneuver_render/stock_texture.c src/maneuver_render/stock_specular.c \
    src/maneuver_render/stock_program.c src/maneuver_render/stock_material.c \
    src/maneuver_render/stock_resources.c -lm -o build/stock-runtime/runtime-test
build/stock-runtime/runtime-test
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_arrival_test.c src/maneuver_render/stock_original.c \
    src/maneuver_render/stock_material.c src/maneuver_render/stock_resources.c \
    src/maneuver_render/stock_resource_png.c -lm -o build/stock-runtime/arrival-test
build/stock-runtime/arrival-test
