#!/bin/sh
# Local build only; never connects to the head unit.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/bluetooth-handoff-helper
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/bluetooth-handoff-helper":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 \
    src/common/async_log.c src/bluetooth_handoff_helper/bluetooth_handoff_helper.c -o /out/bluetooth_handoff_helper
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/bluetooth_handoff_helper
'
cp deploy/wireless/handoff/framework.json build/bluetooth-handoff-helper/framework.json
