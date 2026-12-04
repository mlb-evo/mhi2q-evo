#!/bin/sh
# Host only: actual receiver teardown and local owner sockets, ASan/UBSan.
set -eu
cd "$(dirname "$0")/.."
WIRELESS_HOST_SOURCE=tests/wireless_teardown_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/teardown-test
build/wireless-receiver/teardown-test
echo 'Receiver selective/session teardown regressions PASS'
