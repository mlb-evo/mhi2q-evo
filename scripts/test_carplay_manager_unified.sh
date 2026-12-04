#!/bin/sh
# Real runtime/descriptor exchange; native service and receiver boundary mocks.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/unified-manager.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Dcp_process_identity_read=cm_fixture_process_identity -c src/carplay_manager/wlan_bootstrap.c -o "$work/bootstrap.o"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/carplay_manager_unified_test.c "$work/bootstrap.o" src/carplay_manager/unified_runtime.c \
    src/carplay_manager/usb/supervisor.c \
    src/common/carplay_bootstrap_paths.c src/common/carplay_bt_bootstrap.c src/common/carplay_session_channel.c src/common/carplay_session_descriptor.c \
    src/common/local_process.c src/common/local_peer.c src/common/async_log.c -o "$work/unified"
"$work/unified"
