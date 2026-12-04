#!/bin/sh
# Actual BT client + SI listener/process identity; no head-unit access.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-bt-bootstrap.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread'
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/hook_smartphone_integrator/bt_bootstrap.c -o "$work/listener.o"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/carplay_bt_channel.c -o "$work/channel.o"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/local_process.c -o "$work/process.o"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/hook_btstack/bt_bootstrap_client.c -o "$work/client.o"
${CC:-cc} $flags tests/bt_bootstrap_client_test.c "$work/client.o" "$work/listener.o" "$work/channel.o" "$work/process.o" \
    src/common/carplay_bt_bootstrap.c src/common/local_peer.c src/common/async_log.c \
    tests/positive_fcntl_shim.c -o "$work/test"
"$work/test"
echo 'BT bootstrap client: real SI listener, ACK/heartbeat, immutable generation and auth loss PASS'
