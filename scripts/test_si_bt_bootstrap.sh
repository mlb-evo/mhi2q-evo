#!/bin/sh
# Actual Unix listener/process identity/queue; no head-unit access.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-bt-bootstrap.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread'
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/hook_smartphone_integrator/bt_bootstrap.c -o "$work/listener.o"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/carplay_bt_channel.c -o "$work/channel.o"
${CC:-cc} $flags -Dfcntl=cp_positive_fcntl -c src/common/local_process.c -o "$work/process.o"
${CC:-cc} $flags tests/si_bt_bootstrap_test.c "$work/listener.o" "$work/channel.o" "$work/process.o" \
    src/common/carplay_bt_bootstrap.c src/common/local_peer.c src/common/async_log.c \
    tests/positive_fcntl_shim.c -o "$work/test"
"$work/test"
echo 'SI BT bootstrap listener: authenticated offers, generations, ACK/loss, owned socket cleanup PASS'
