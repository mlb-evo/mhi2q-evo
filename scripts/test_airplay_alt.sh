#!/bin/bash
set -euo pipefail
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/airplay-alt-test.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
flags=(-std=c99 -D_GNU_SOURCE -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-omit-frame-pointer -g)
sh scripts/test_vehicle.sh
sh scripts/test_route_guidance.sh
${CC:-cc} "${flags[@]}" -DVS_RENDERER_LOG=\""$test_dir/renderer.log"\" tests/video_renderer_child_test.c \
    src/carplay_video_service/renderer_child.c src/common/async_log.c -o "$test_dir/renderer_child"
"$test_dir/renderer_child" "$test_dir"
${CC:-cc} "${flags[@]}" src/common/async_log.c tests/bluetooth_handoff_initialization_test.c -o "$test_dir/bluetooth_handoff_initialization"
"$test_dir/bluetooth_handoff_initialization"
${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_manager/wlan/bluetooth_handoff_child.c tests/bluetooth_handoff_child_test.c -o "$test_dir/bluetooth_handoff_child"
"$test_dir/bluetooth_handoff_child"
${CC:-cc} "${flags[@]}" tests/airplay_frame_area_test.c -o "$test_dir/frame_area"
"$test_dir/frame_area"
${CC:-cc} "${flags[@]}" tests/airplay_alt_parser_test.c src/carplay_video_service/screen_parser.c src/carplay_video_service/video_pipeline.c src/carplay_video_service/apv_stream.c -o "$test_dir/parser"
"$test_dir/parser"
${CC:-cc} "${flags[@]}" tests/airplay_alt_video_test.c src/carplay_video_service/screen_parser.c src/carplay_video_service/video_pipeline.c src/carplay_video_service/apv_stream.c -o "$test_dir/video"
"$test_dir/video"
"${PAIR_TEST_PYTHON:-python3}" tests/video_service_receive_test.py
sh scripts/test_carplay_video_address.sh


${CC:-cc} "${flags[@]}" tests/airplay_config_identity_test.c -o "$test_dir/config_identity"
"$test_dir/config_identity"

${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_video_decoder/log.c tests/airplay_live_test.c src/carplay_video_service/apv_stream.c src/carplay_video_decoder/media.c -o "$test_dir/live"
"$test_dir/live"

${CC:-cc} "${flags[@]}" tests/airplay_delivery_metrics_test.c -o "$test_dir/delivery_metrics"
"$test_dir/delivery_metrics"

${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_video_decoder/log.c -Ithird_party/openmax-il-1.1.2 tests/airplay_video_ownership_test.c src/common/carplay_video/intent.c src/carplay_video_decoder/media.c src/carplay_video_decoder/metrics.c -o "$test_dir/ownership"
"$test_dir/ownership"

${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_video_decoder/log.c tests/airplay_media_buffer_test.c -o "$test_dir/media_buffers"
"$test_dir/media_buffers"


${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_video_decoder/log.c tests/airplay_metrics_test.c src/carplay_video_decoder/metrics.c src/carplay_video_decoder/overlay.c -o "$test_dir/metrics"
"$test_dir/metrics"

${CC:-cc} "${flags[@]}" src/common/async_log.c src/carplay_video_decoder/log.c tests/airplay_metrics_log_test.c -o "$test_dir/metrics_log"
"$test_dir/metrics_log"

${CC:-cc} "${flags[@]}" tests/carplay_video_token_test.c src/common/carplay_video/intent.c -o "$test_dir/token"
"$test_dir/token"
python3 tests/airplay_service_test.py
python3 tests/video_service_handoff_test.py
${CC:-cc} "${flags[@]}" tests/airplay_shell_art_test.c -o "$test_dir/shell_art"
"$test_dir/shell_art"

${CC:-cc} "${flags[@]}" tests/airplay_async_log_test.c src/common/async_log.c src/carplay_video_decoder/log.c -o "$test_dir/async_log"
"$test_dir/async_log"

python3 tests/video_servicemgr_test.py
python3 tests/video_supervisor_test.py

sh scripts/test_wireless_microphone.sh
sh scripts/test_wired_audio.sh
