#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/kdk-arrow
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -Isrc/maneuver_render tests/kdk_arrow_test.c src/maneuver_render/kdk_arrow.c \
    src/common/async_log.c -pthread -lm -o build/kdk-arrow/geometry-test
build/kdk-arrow/geometry-test
if [ "$(uname -s)" = Darwin ]; then
    cc -std=c99 -Wall -Wextra -Werror -DGL_SILENCE_DEPRECATION \
        -Isrc/maneuver_render tools/maneuver/preview_kdk_arrow.c \
        src/maneuver_render/kdk_arrow.c tools/maneuver/mesh_preview.c src/common/async_log.c -pthread \
        -framework OpenGL -framework CoreGraphics -framework ImageIO \
        -framework CoreFoundation -o build/kdk-arrow/preview
    build/kdk-arrow/preview build/kdk-arrow
fi
