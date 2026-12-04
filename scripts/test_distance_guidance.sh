#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-kdk
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/distance_guidance_test.c -lm -o build/stock-kdk/distance_guidance_test
build/stock-kdk/distance_guidance_test
cc -std=c99 -Wall -Wextra -Werror -DPLATFORM_MACOS -Isrc/common \
    -ffunction-sections -fdata-sections -Wl,-dead_strip -fsanitize=address,undefined -g \
    tests/distance_owner_test.c src/common/navigation/scene_decision.c -lm -o build/stock-kdk/distance_owner_test
build/stock-kdk/distance_owner_test
