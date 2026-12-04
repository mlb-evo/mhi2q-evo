#!/bin/sh
# Actual in-process core against independent simulated iPhone, localhost only.
set -eu
cd "${0%/*}/.."
WIRELESS_HOST_SOURCE=tests/wireless_receiver_core_harness.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/receiver-embedded-host
"${PAIR_TEST_PYTHON:-python3}" tests/wireless_receiver_test.py \
    build/wireless-receiver/receiver-embedded-host
