#!/bin/sh
# Host processes and synthetic peers only. No HU transport.
set -eu
cd "${0%/*}/.."
mkdir -p build/bt-phone-host
cc -std=c99 -Wall -Wextra -Werror -pthread -g -fsanitize=address,undefined \
    tests/bt_phone_lifecycle_test.c src/hook_btstack/bt_phone_lifecycle.c \
    src/common/async_log.c -o build/bt-phone-host/lifecycle-test
build/bt-phone-host/lifecycle-test
python3 tests/bt_phone_host_test.py
python3 tests/bt_phone_events_test.py
python3 tests/bt_phone_worker_test.py
