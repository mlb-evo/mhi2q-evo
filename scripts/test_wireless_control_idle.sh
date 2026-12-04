#!/bin/sh
# Host only: actual receiver logic, controlled monotonic time, local socketpair.
set -eu
cd "$(dirname "$0")/.."
WIRELESS_HOST_SOURCE=tests/wireless_control_idle_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/control-idle-test
build/wireless-receiver/control-idle-test
echo 'Receiver control establishment idle regressions PASS'
