#!/bin/sh
# Real Opus, production receive/PCM queues and clocked P5092 phone driver.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/speech-playout.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
python3 scripts/build_opus.py --sanitize build/opus-host-sanitize
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs -Ithird_party/opus/include tests/speech_playout_test.c \
    src/carplay_audio_service/microphone.c src/common/wireless_audio/microphone_protocol.c \
    src/carplay_audio_service/speech_playout.c src/carplay_audio_service/audio_session.c \
    src/carplay_audio_service/pcm_playout.c src/carplay_audio_service/pcm_output.c \
    src/common/async_log.c src/common/wireless_audio/audio_ipc.c \
    src/common/wireless_audio/wireless_audio_codec.c src/common/crypto/crypto_primitives.c \
    src/common/iap2/iap2_tunnel_key.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c build/opus-host-sanitize/libopus.a -lm \
    -o "$work/test"
"$work/test"
