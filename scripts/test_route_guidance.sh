#!/bin/sh
# Host route-guidance checks: decoder/state text vectors and the CPHB client.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/route-guidance.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -fsanitize=address,undefined -g tests/route_guidance_test.c \
    src/carplay_manager/route_guidance/rgd_tlv.c src/carplay_manager/route_guidance/rgd_state.c \
    src/carplay_manager/route_guidance/carplay_rgd.c src/common/async_log.c -lpthread \
    -o "$work/route_guidance"
"$work/route_guidance"
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -fsanitize=address,undefined -g tests/cluster_bus_test.c \
    src/carplay_manager/cluster/cluster_bus.c src/common/async_log.c -lpthread \
    -o "$work/cluster_bus"
"$work/cluster_bus"
