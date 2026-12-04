#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/carplay-control-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    src/carplay_manager/dnssd/runtime.c src/common/async_log.c tests/wireless_carplay_control_test.c -o "$work/control"
"$work/control"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -c tests/carplay_manager_fcntl_shim.c -o "$work/fcntl.o"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Dfcntl=cm_test_fcntl src/carplay_manager/dnssd/runtime.c src/common/async_log.c \
    tests/wireless_carplay_control_test.c "$work/fcntl.o" -o "$work/control-positive"
"$work/control-positive"
