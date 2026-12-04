#!/bin/sh
# Local process/IPC regression only; never connects to firmware.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/carplay-audio-helper.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -Wall -Wextra -Werror -g -pthread -fsanitize=address,undefined'
${CC:-cc} $flags -c tests/carplay_manager_fcntl_shim.c -o "$work/fcntl.o"
${CC:-cc} $flags -Dfcntl=cm_test_fcntl \
    tests/carplay_audio_helper_test.c src/carplay_manager/audio_helper.c \
    src/common/wireless_audio/audio_ipc.c src/common/async_log.c \
    third_party/monocypher/monocypher.c "$work/fcntl.o" -o "$work/test"
"$work/test"
echo 'Audio helper: spawn/IPC, positive fcntl, generation, stop/escalation/reap/restart PASS'
