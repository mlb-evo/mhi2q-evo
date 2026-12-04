#!/bin/sh
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/cv-address.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g'
cc $flags -c tests/positive_fcntl_shim.c -o "$work/shim.o"
cc $flags -Dfcntl=cp_positive_fcntl -DCV_CONTROL_PATH=\"/tmp/cv-address-$$.sock\" \
    tests/carplay_video_address_test.c src/common/carplay_video/receiver_ipc.c "$work/shim.o" -o "$work/test"
"$work/test"
