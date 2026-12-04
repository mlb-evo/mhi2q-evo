#!/bin/sh
# Production shared queue plus deterministic consuming PCM driver; no HU access.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/pcm-playout.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs tests/pcm_playout_test.c \
    src/carplay_audio_service/audio_session.c src/carplay_audio_service/pcm_playout.c src/carplay_audio_service/pcm_output.c \
    src/common/async_log.c src/common/wireless_audio/audio_ipc.c src/common/wireless_audio/wireless_audio_codec.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    -o "$work/test"
"$work/test"
