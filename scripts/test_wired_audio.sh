#!/bin/sh
# Host only: real manager protocol/helper sockets, synthetic SAP/focus/PCM driver.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wired-playback.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sh scripts/build_carplay_audio_service_host.sh
flags='-std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -g'
${CC:-cc} $flags tests/mfi_sap_session_helper_fixture.c src/common/mfi/mfi_sap_session_protocol.c src/common/async_log.c -o "$work/sap"
${CC:-cc} $flags tests/wired_server_test.c $(cat tests/wired_server_sources.list) -o "$work/server"
${CC:-cc} $flags -Dfcntl=cm_test_fcntl -Itests/audio_qnx_stubs -Ithird_party/opus/include \
    tests/wired_microphone_test.c tests/wireless_audio_driver_stub.c tests/carplay_manager_fcntl_shim.c \
    src/carplay_audio_service/microphone.c src/common/wireless_audio/microphone_protocol.c \
    src/common/crypto/crypto_primitives.c src/common/async_log.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    build/opus-host-sanitize/libopus.a -lm -o "$work/microphone"
${CC:-cc} $flags tests/wired_audio_start_test.c src/carplay_manager/usb/airplay/audio.c src/carplay_manager/session/audio.c \
    src/common/wireless_audio/audio_ipc.c src/common/async_log.c \
    src/carplay_manager/session/buffered.c src/common/wireless_audio/buffered_audio.c \
    src/carplay_manager/airplay/clock.c src/carplay_manager/airplay/plist.c src/carplay_manager/airplay/http.c src/carplay_manager/session/streams.c src/carplay_manager/airplay/setup.c \
    third_party/monocypher/monocypher.c -o "$work/start-order"
"$work/start-order"
"$work/microphone"
"${PAIR_TEST_PYTHON:-python3}" tests/wired_audio_session_test.py "$work/server" "$work/sap"
