#!/bin/sh
# Local sustained service load only; never connects to a head unit.
set -eu
cd "${0%/*}/.."
sh scripts/build_carplay_audio_service_host.sh build/wireless-media-test/helper-MOCK-DRIVER
"${PAIR_TEST_PYTHON:-python3}" tests/wireless_audio_load_test.py "$@"
