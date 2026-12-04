#!/bin/sh
# Host-only synthetic artwork and iAP2 tests; never connects to the head unit.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-coverart.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_coverart_transfer_test.c src/carplay_manager/coverart/coverart_transfer.c \
    src/carplay_manager/coverart/jpeg_safety.c -o "$work/transfer"
"$work/transfer"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc/common \
    tests/wireless_coverart_network_test.c src/carplay_manager/wlan/iap2_tunnel_session.c src/carplay_manager/iap2/iap2_application_router.c \
    src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/vehicle_session.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/iap2/iap2_scheduler.c src/carplay_manager/telephony/phone_lists.c src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
    src/common/async_log.c third_party/monocypher/monocypher.c -o "$work/network"
"$work/network"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DCOVERART_DIR=\""$work"\" tests/wireless_coverart_worker_test.c \
    src/carplay_manager/coverart/coverart_transfer.c \
    src/carplay_manager/coverart/jpeg_safety.c src/common/async_log.c -lz -o "$work/worker"
"$work/worker"
