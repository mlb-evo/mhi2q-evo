#!/bin/sh
set -eu
cd "${0%/*}/.."
python3 scripts/prepare_dsicarplay.py
mkdir -p build/vehicle-native-test
docker run --rm --network none --platform=linux/amd64 -v "$PWD":/src:ro \
    -v "$PWD/build/vehicle-native-test":/out qnx65-armv7-toolchain:latest sh -c '
set -eu
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
/opt/qnx650/host/linux/x86/usr/bin/arm-unknown-nto-qnx6.5.0eabi-gcc \
    -std=c99 -Wall -Wextra -Werror -O2 -shared -fPIC -Isrc/common -Ibuild/wireless-receiver \
    tests/vehicle_native_arm_oracle.c src/carplay_manager/vehicle_provider.c \
    src/carplay_manager/vehicle_measurements.c src/carplay_manager/iap2/iap2_vehicle.c \
    src/carplay_manager/dsicarplay/native_unicode.c -o /out/callbacks.so
'
PYTHONPATH=build/host-python-deps python3 tests/vehicle_native_arm_test.py build/vehicle-native-test/callbacks.so
