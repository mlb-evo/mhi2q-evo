#!/bin/sh
# Real session actor/lifecycle, explicit native/transport boundary mocks.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/si-child-session.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/si_child_session_test.c src/hook_smartphone_integrator/child_session.c \
    src/hook_smartphone_integrator/child_lifecycle.c src/hook_smartphone_integrator/callback_gate.c \
    src/common/carplay_session_channel.c src/common/carplay_session_descriptor.c \
    src/common/carplay_bt_bootstrap.c src/common/local_peer.c src/common/async_log.c -o "$work/session"
"$work/session"
