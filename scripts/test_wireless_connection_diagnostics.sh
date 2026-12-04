#!/bin/sh
# Host loopback only; actual receiver IO, TCP RST and bounded metadata history.
set -eu
cd "${0%/*}/.."
WIRELESS_HOST_SOURCE=tests/wireless_connection_diagnostic_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/connection-diagnostic-test
build/wireless-receiver/connection-diagnostic-test
echo 'Connection diagnostics: real TCP reset, socket writes, history bounds/privacy and cleanup PASS'
