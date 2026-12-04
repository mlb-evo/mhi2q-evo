#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-iap.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
 tests/iap2_scheduler_test.c src/carplay_manager/iap2/iap2_scheduler.c \
 src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/telephony/phone_lists.c \
 src/common/iap2/iap2_control_codec.c -o "$work/scheduler"
"$work/scheduler"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc/common \
 tests/iap2_network_session_test.c src/carplay_manager/wlan/iap2_tunnel_session.c src/carplay_manager/iap2/iap2_application_router.c src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/vehicle_session.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
 src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/iap2/iap2_scheduler.c src/carplay_manager/telephony/phone_lists.c src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
 src/common/async_log.c third_party/monocypher/monocypher.c -o "$work/session"
"$work/session"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc/common \
 tests/mfi_auth_job_test.c src/carplay_manager/mfi_auth_job.c \
 src/common/async_log.c third_party/monocypher/monocypher.c -o "$work/job"
ln -s "$work/job" "$work/bad"
ln -s "$work/job" "$work/slow"
"$work/job" "$work/job" "$work/bad" "$work/slow"

# Compare independent literal BT/network vectors. Network vectors include the
# StartRouteGuidanceUpdates subscription after CallState.
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc/common \
 tests/iap2_adapter_vectors_test.c src/carplay_manager/wlan/iap2_tunnel_session.c src/carplay_manager/iap2/iap2_application_router.c src/common/iap2/iap2_identity.c src/carplay_manager/iap2/iap2_vehicle.c src/carplay_manager/vehicle_session.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
 src/carplay_manager/iap2/iap2_subscriptions.c src/carplay_manager/iap2/iap2_scheduler.c src/carplay_manager/telephony/phone_lists.c src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
 src/common/async_log.c third_party/monocypher/monocypher.c -o "$work/vectors"
"$work/vectors" > "$work/vectors.txt"
cmp tests/iap2_adapter_vectors.txt "$work/vectors.txt"
echo "Shared iAP2 core: 10 BT/network wire and state vectors matched (network RGI subscribed)"
