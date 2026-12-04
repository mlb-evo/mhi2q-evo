#!/bin/sh
# Host only: real event dispatch, per-lane failures and private local CVR2 fixture.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d /tmp/wr-video-event.XXXXXX)
trap 'rm -rf "$work"' EXIT HUP INT TERM
WIRELESS_HOST_TEST_FLAGS="${WIRELESS_HOST_TEST_FLAGS:-} -DCV_CONTROL_PATH=\"$work/video.sock\"" \
WIRELESS_HOST_SOURCE=tests/wireless_event_sequence_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/event-sequence-test
build/wireless-receiver/event-sequence-test

# Exercise the real descriptor setup while modeling QNX positive setter success.
WIRELESS_HOST_TEST_FLAGS="${WIRELESS_HOST_TEST_FLAGS:-} -Dfcntl=cm_test_fcntl -DCV_CONTROL_PATH=\"$work/video.sock\"" \
WIRELESS_HOST_SOURCE="tests/wireless_event_sequence_test.c tests/carplay_manager_fcntl_shim.c" \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/event-sequence-qnx-fcntl-test
build/wireless-receiver/event-sequence-qnx-fcntl-test
