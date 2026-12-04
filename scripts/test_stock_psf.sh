#!/bin/sh
# Local sample only. Argument is a saved Basic PSF; no head-unit connection.
set -eu
cd "$(dirname "$0")/.."
[ "$#" -eq 1 ] || { echo "usage: $0 /path/to/BalticStates_Basic.psf" >&2; exit 2; }
python3 tools/firmware/embed_stock_renderer_resources.py
mkdir -p build/stock-psf
PSF_OBJECTS="build/stock-psf/stock_psf.o build/stock-psf/stock_psf_scene.o build/stock-psf/map_match.o build/stock-psf/LzmaDec.o build/stock-psf/monocypher.o build/stock-psf/monocypher-ed25519.o"
for source in stock_psf stock_psf_scene map_match; do
    cc -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -c "src/carplay_manager/navigation/$source.c" -o "build/stock-psf/$source.o"
done
for source in third_party/lzma/LzmaDec.c third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c; do
    cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g -c "$source" \
        -o "build/stock-psf/$(basename "$source" .c).o"
done
cc -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_psf_provider_test.c $PSF_OBJECTS -lm -lpthread -o build/stock-psf/provider-test
build/stock-psf/provider-test "$1"
# Build the same retained scene in isolation; do not reuse stale suite outputs.
for source in maneuver route_path stock_road_geometry stock_route_geometry stock_original \
    stock_camera_animation stock_path_trim stock_kdk_arrow stock_kdk_geometry stock_kdk_crossing stock_kdk_offset \
    stock_material stock_resources stock_kdk_camera stock_runtime_math; do
    cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/$source.c" \
        -o "build/stock-psf/scene-$source.o"
done
for source in scene geometry layout; do
    cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
        -ffunction-sections -fdata-sections -c "src/maneuver_render/scene/$source.c" \
        -o "build/stock-psf/scene-lib-$source.o"
done
c++ -std=c++11 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    -Wl,-dead_strip tests/stock_psf_scene_test.cpp build/stock-psf/scene-*.o \
    $PSF_OBJECTS -lm -o build/stock-psf/scene-test
build/stock-psf/scene-test "$1"
cc -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tools/maneuver/query_stock_psf.c $PSF_OBJECTS -lm -o build/stock-psf/query
build/stock-psf/query "$1" 569499905 241002608 30 > build/stock-psf/area.json

c++ -std=c++11 -Wall -Wextra -Werror -DPLATFORM_MACOS -fsanitize=address,undefined -g \
    -Wl,-dead_strip tests/stock_psf_animation_test.cpp tools/maneuver/live_animation_receiver.cpp \
    build/stock-psf/scene-*.o $PSF_OBJECTS -lm -o build/stock-psf/animation-test
build/stock-psf/animation-test "$1" > build/stock-psf/animation.json

cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -Isrc/common \
    -ffunction-sections -fdata-sections -fsanitize=address,undefined -g \
    -c tests/stock_psf_handoff_test.c -o build/stock-psf/handoff-test.o
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -c src/common/navigation/scene_decision.c -o build/stock-psf/wire-decision.o
c++ -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -DPLATFORM_MACOS -Wl,-dead_strip \
    build/stock-psf/handoff-test.o tools/maneuver/live_animation_receiver.cpp \
    build/stock-psf/wire-decision.o \
    build/stock-psf/scene-*.o $PSF_OBJECTS -lm -o build/stock-psf/handoff-test
build/stock-psf/handoff-test "$1"
