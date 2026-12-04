#!/bin/sh
# Local sanitizer/loopback only, synthetic PCM and mock QNX driver; no HU access.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wired-pcm.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
flags='-std=c99 -Wall -Wextra -Werror -g -pthread -fsanitize=address,undefined'
${CC:-cc} $flags -c tests/carplay_manager_fcntl_shim.c -o "$work/fcntl.o"
${CC:-cc} $flags -Dfcntl=cm_test_fcntl -Dsnd_pcm_plugin_write=pcm_test_driver_write \
    -c tests/wireless_audio_driver_stub.c -o "$work/driver.o"
${CC:-cc} $flags -Dfcntl=cm_test_fcntl -Itests/audio_qnx_stubs \
    tests/wired_pcm_session_test.c src/carplay_audio_service/audio_session.c \
    src/carplay_audio_service/pcm_output.c src/common/wireless_audio/wireless_audio_codec.c \
    src/common/async_log.c src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    "$work/fcntl.o" "$work/driver.o" -o "$work/test"
"$work/test"
