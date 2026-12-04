#!/bin/sh
# Real local kernel process/socket identity and framing; no HU connections.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/carplay-bt-bootstrap.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined'
${CC:-cc} $flags tests/carplay_bt_bootstrap_test.c src/common/carplay_bt_bootstrap.c -o "$work/codec"
${CC:-cc} $flags tests/carplay_bt_listener_test.c src/common/carplay_bt_bootstrap.c -o "$work/listener-codec"
"$work/listener-codec"
"$work/codec"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/local_process.c -o "$work/process.o"
${CC:-cc} $flags tests/local_process_test.c "$work/process.o" src/common/local_peer.c \
    tests/positive_fcntl_shim.c -o "$work/process"
"$work/process"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/carplay_bt_channel.c -o "$work/channel.o"
${CC:-cc} $flags tests/carplay_bt_channel_test.c "$work/channel.o" "$work/process.o" \
    src/common/carplay_bt_bootstrap.c src/common/local_peer.c tests/positive_fcntl_shim.c -o "$work/channel"
"$work/channel"
${CC:-cc} $flags tests/carplay_bt_status_channel_test.c "$work/channel.o" "$work/process.o" \
    src/common/carplay_bt_bootstrap.c src/common/local_peer.c tests/positive_fcntl_shim.c -o "$work/status"
"$work/status"
echo 'BT bootstrap: literal codec, kernel peer credentials/birth, positive fcntl, ACK/heartbeat/replay/loss PASS'
