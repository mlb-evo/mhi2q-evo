#!/bin/sh
set -eu
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/carplay-vehicle-test.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-omit-frame-pointer -g tests/iap2_vehicle_test.c src/carplay_manager/iap2/iap2_vehicle.c \
    src/common/iap2/iap2_identity.c -o "$test_dir/codec"
"$test_dir/codec"
${CC:-cc} -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -pthread \
    -fsanitize=address,undefined -fno-omit-frame-pointer -g \
    tests/vehicle_session_test.c src/carplay_manager/vehicle_session.c \
    src/carplay_manager/iap2/iap2_vehicle.c src/common/async_log.c -o "$test_dir/session"
"$test_dir/session"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-omit-frame-pointer -g tests/vehicle_measurements_test.c \
    src/carplay_manager/vehicle_measurements.c src/carplay_manager/iap2/iap2_vehicle.c \
    -o "$test_dir/measurements"
"$test_dir/measurements"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-omit-frame-pointer -g tests/vehicle_provider_test.c \
    src/carplay_manager/vehicle_provider.c src/carplay_manager/vehicle_measurements.c \
    src/carplay_manager/iap2/iap2_vehicle.c -o "$test_dir/provider"
"$test_dir/provider"
PYTHONPATH=. python3 tests/vehicle_identity_test.py
