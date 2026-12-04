#!/bin/sh
# Local discovery/record ownership; no HU connections.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-bt-discovery.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    tests/si_bt_discovery_test.c src/hook_smartphone_integrator/bt_discovery.c \
    src/hook_smartphone_integrator/records.c src/common/carplay_session_channel.c \
    src/common/carplay_session_descriptor.c src/common/carplay_bt_bootstrap.c \
    src/common/local_process.c src/common/local_peer.c -o "$work/test"
"$work/test"
echo 'SI BT discovery: owned snapshots, source loss, deferred row cleanup, USB precedence PASS (native strings/ID mocked)'
