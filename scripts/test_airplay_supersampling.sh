#!/bin/bash
set -euo pipefail
cd "${0%/*}/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/airplay-ssaa-test.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
flags=(-std=c99 -D_GNU_SOURCE -DVS_MEDIA_TEST_LOG -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-omit-frame-pointer -g)
for scale in 100 125 200; do
    cc "${flags[@]}" -DCARPLAY_SS_PERCENT=$scale tests/airplay_supersampling_test.c -o "$test_dir/geometry"
    "$test_dir/geometry"
    cc "${flags[@]}" -DCARPLAY_SS_PERCENT=$scale src/common/async_log.c src/carplay_video_decoder/log.c tests/airplay_metrics_test.c src/carplay_video_decoder/metrics.c src/carplay_video_decoder/overlay.c -o "$test_dir/metrics"
    "$test_dir/metrics"
done
