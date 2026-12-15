#!/bin/sh
# Actual USB worker + parent application + shared artwork worker; host fixtures only.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wired-iap2.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sh scripts/test_wired_usb_bridge.sh
flags='-std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g'
${CC:-cc} $flags -Dfcntl=cm_test_fcntl -DCOVERART_DIR=\""$work"\" \
    tests/wired_iap2_fixture.c tests/carplay_manager_fcntl_shim.c src/carplay_manager/usb/iap2_application.c src/carplay_manager/iap2/iap2_application_router.c \
    src/carplay_manager/coverart/carplay_coverart.c src/carplay_manager/coverart/coverart_transfer.c \
    src/carplay_manager/coverart/jpeg_safety.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/vehicle_session.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/iap2/iap2_scheduler.c src/carplay_manager/telephony/phone_lists.c src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
    src/carplay_manager/route_guidance/rgd_tlv.c src/carplay_manager/route_guidance/rgd_state.c \
    src/carplay_manager/cluster/carplay_cluster.c third_party/ireader-hls/hls-parser.c third_party/ireader-hls/hls-string.c src/carplay_manager/cluster/iphone_relay.c src/carplay_manager/cluster/playback_bus.c src/carplay_manager/airplay/playback_reply.c src/carplay_manager/telephony/carplay_phone.c src/carplay_manager/cluster/cluster_bus.c src/carplay_manager/route_guidance/carplay_rgd.c \
    src/carplay_manager/navigation/guidance.c src/carplay_manager/navigation/view_selection.c \
    src/common/navigation/exit_junction.c src/common/navigation/exit_identifier.c src/common/navigation/exit_records.c src/common/navigation/exit_rules.c src/common/navigation/exit_model.c src/common/navigation/scene_decision.c \
    src/carplay_manager/navigation/map_match.c src/carplay_manager/navigation/stock_psf.c \
    src/carplay_manager/navigation/stock_psf_scene.c src/carplay_manager/navigation/stock_psf_provider.c \
    third_party/lzma/LzmaDec.c \
    src/carplay_manager/profile/modes.c src/carplay_manager/airplay/clock.c src/carplay_manager/airplay/plist.c src/common/async_log.c -lz -o "$work/parent"
${CC:-cc} $flags -Dfcntl=cm_test_fcntl tests/wired_iap2_ipc_test.c \
    tests/carplay_manager_fcntl_shim.c -o "$work/ipc"
"$work/ipc"
"${PAIR_TEST_PYTHON:-python3}" tests/wired_iap2_test.py build/wired-usb-bridge/carplay_manager "$work/parent" "$work"
