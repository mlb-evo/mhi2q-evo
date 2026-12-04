#!/bin/sh
# Local only. Production service, FDK and encrypted UDP; modeled PCM consumption.
set -eu
cd "${0%/*}/.."
mkdir -p build/audio-playout-local
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/wireless_audio_clocked_driver_test.c src/common/async_log.c \
    -o build/audio-playout-local/model-self-test
build/audio-playout-local/model-self-test
sh scripts/build_carplay_audio_service_clocked_host.sh
"${PAIR_TEST_PYTHON:-python3}" tests/wireless_audio_playout_test.py "$@"
