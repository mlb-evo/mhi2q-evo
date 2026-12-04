#!/bin/sh
# Actual Unix parent/child channel, no HU connections.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/session-channel.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sources="tests/carplay_session_channel_test.c src/common/carplay_bt_bootstrap.c src/common/carplay_session_channel.c
src/common/carplay_session_descriptor.c src/common/local_peer.c"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    $sources -o "$work/channel"
"$work/channel"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Dfcntl=wd_test_fcntl $sources tests/wireless_dsi_fcntl_shim.c -o "$work/channel-fcntl"
"$work/channel-fcntl"
