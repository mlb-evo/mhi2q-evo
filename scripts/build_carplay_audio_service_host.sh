#!/bin/sh
# Sanitizer host helper with a mock PCM driver; never deploy this executable.
set -eu
cd "${0%/*}/.."
out=${1:-build/wireless-media-test/helper-MOCK-DRIVER}
mkdir -p "${out%/*}"
python3 scripts/build_fdk_aac.py --sanitize build/fdk-host-sanitize
python3 scripts/build_opus.py --sanitize build/opus-host-sanitize
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs -Ithird_party/opus/include -Ithird_party/fdk-aac/libSYS/include \
    ${WAI_HOST_SOURCE:-src/carplay_audio_service/carplay_audio_service.c} tests/wireless_audio_driver_stub.c \
    src/carplay_audio_service/microphone.c src/common/wireless_audio/microphone_protocol.c \
    src/carplay_audio_service/buffered_session.c src/common/wireless_audio/buffered_audio.c \
    src/carplay_audio_service/aac_decoder.c src/common/wireless_audio/audio_ipc.c \
    src/carplay_audio_service/audio_session.c src/carplay_audio_service/speech_playout.c src/carplay_audio_service/pcm_playout.c src/carplay_audio_service/pcm_output.c \
    src/common/wireless_audio/wireless_audio_codec.c src/common/async_log.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    build/fdk-host-sanitize/libfdk-aac.a build/opus-host-sanitize/libopus.a -lm -o "$out"
