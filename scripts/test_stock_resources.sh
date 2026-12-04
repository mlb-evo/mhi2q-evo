#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/stock-resources
resource_test_dir=$(mktemp -d)
trap 'rm -rf "$resource_test_dir"' EXIT HUP INT TERM
cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    tests/stock_resources_test.c src/maneuver_render/stock_resources.c \
    src/maneuver_render/stock_resource_png.c -lm -o build/stock-resources/resource-test
build/stock-resources/resource-test "$resource_test_dir" local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview
