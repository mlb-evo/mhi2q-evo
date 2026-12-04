#!/bin/sh
# Offline sanitizer microphone protocol/capture test; no HU access.
set -eu
cd "${0%/*}/.."
mkdir -p build/wireless-microphone-test
python3 scripts/build_opus.py --sanitize build/opus-host-sanitize
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs -Ithird_party/opus/include \
    tests/wireless_microphone_test.c src/carplay_audio_service/microphone.c \
    src/common/wireless_audio/microphone_protocol.c src/common/crypto/crypto_primitives.c \
    src/common/iap2/iap2_tunnel_key.c src/common/async_log.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    build/opus-host-sanitize/libopus.a -lm -o build/wireless-microphone-test/test
build/wireless-microphone-test/test
sh scripts/build_carplay_microphone_service_host.sh
WIRELESS_HOST_SOURCE=tests/wireless_microphone_receiver_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-microphone-test/receiver
build/wireless-microphone-test/receiver "$PWD/build/wireless-microphone-test/helper-MOCK-CAPTURE"
