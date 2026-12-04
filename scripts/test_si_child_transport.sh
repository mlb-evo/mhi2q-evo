#!/bin/sh
# Actual local SI listener and manager child, no HU connections.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-child-transport.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sources="tests/si_child_transport_test.c src/hook_smartphone_integrator/child_transport.c
src/hook_smartphone_integrator/callback_gate.c src/common/carplay_bt_bootstrap.c src/common/carplay_session_channel.c
src/common/carplay_session_descriptor.c src/common/local_peer.c src/common/async_log.c"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    $sources -o "$work/transport"
"$work/transport"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    -Dfcntl=wd_test_fcntl $sources tests/wireless_dsi_fcntl_shim.c -o "$work/positive-fcntl"
"$work/positive-fcntl"
