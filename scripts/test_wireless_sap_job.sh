#!/bin/sh
# Host only: actual receiver and child lifecycle, synthetic SAP1 and local sockets.
set -eu
cd "${0%/*}/.."
WIRELESS_HOST_SOURCE=tests/wireless_sap_job_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/sap-job-test
"$PWD/build/wireless-receiver/sap-job-test"
