#!/bin/sh
# QNX header/SDK/compiled ABI check, not an installed hook or head-unit probe.
set -eu
cd "${0%/*}/.."
mkdir -p build/local-peer-abi
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/local-peer-abi":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror -fPIC -marm \
    -shared -nostdlib src/common/local_peer.c -o /out/local-peer-oracle.so
arm-unknown-nto-qnx6.5.0eabi-objdump -d --start-address=0xf170 --stop-address=0xf1d4 \
    /opt/qnx650/target/qnx6/armle-v7/lib/libsocket.so.3 > /out/sdk-getpeereid-arm.txt
'
PYTHONPATH="$PWD/build/firmware-python${PYTHONPATH:+:$PYTHONPATH}" \
    python3 tools/firmware/emulate_local_peer.py build/local-peer-abi/local-peer-oracle.so \
    > build/local-peer-abi/verification.json
cat build/local-peer-abi/verification.json
