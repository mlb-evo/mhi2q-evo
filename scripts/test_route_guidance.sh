#!/bin/sh
# Host route-guidance checks: decoder/state text vectors and the CPHB client.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/route-guidance.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -fsanitize=address,undefined -g tests/route_guidance_test.c \
    src/carplay_manager/route_guidance/rgd_tlv.c src/carplay_manager/route_guidance/rgd_state.c \
    src/carplay_manager/route_guidance/carplay_rgd.c \
    src/carplay_manager/navigation/guidance.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/exit_junction.c src/common/navigation/exit_identifier.c src/common/navigation/exit_records.c src/common/navigation/exit_rules.c src/common/navigation/exit_model.c src/common/navigation/scene_decision.c \
    src/carplay_manager/navigation/map_match.c src/carplay_manager/navigation/stock_psf.c \
    src/carplay_manager/navigation/stock_psf_scene.c src/carplay_manager/navigation/stock_psf_provider.c \
    third_party/lzma/LzmaDec.c src/common/async_log.c -lpthread -lm \
    -o "$work/route_guidance"
"$work/route_guidance"
${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -Wall -Wextra -Werror \
    -fsanitize=address,undefined -g tests/cluster_bus_test.c \
    src/carplay_manager/cluster/cluster_bus.c src/common/async_log.c -lpthread -lm \
    -o "$work/cluster_bus"
"$work/cluster_bus"
