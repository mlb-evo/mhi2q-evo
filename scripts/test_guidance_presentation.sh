#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/guidance-presentation.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cc -std=c99 -DPLATFORM_MACOS -Isrc/common -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections -Wl,-dead_strip -fsanitize=address,undefined -g \
    tests/guidance_presentation_test.c -lm -o "$work/dispatch"
"$work/dispatch"
