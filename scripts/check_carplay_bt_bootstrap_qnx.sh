#!/bin/sh
# Local SDK object/link/oracle verification; no installed binaries or HU probes.
set -eu
cd "${0%/*}/.."
mkdir -p build/bt-bootstrap-abi
docker run --rm --network none --platform=linux/amd64 -v "$PWD":/src:ro \
    -v "$PWD/build/bt-bootstrap-abi":/out qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
for unit in local_peer local_process carplay_bt_bootstrap carplay_bt_channel; do
    arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror -fPIC -marm \
        -c src/common/$unit.c -o /out/$unit.o
done
arm-unknown-nto-qnx6.5.0eabi-gcc -shared /out/local_peer.o /out/local_process.o \
    /out/carplay_bt_bootstrap.o /out/carplay_bt_channel.o -Wl,-z,defs -lsocket -lc \
    -o /out/bt-bootstrap-link-check.so
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -nostdlib -std=c99 -O2 -Wall -Wextra -Werror -fPIC -marm \
    tests/local_process_arm_oracle.c /out/local_process.o /out/local_peer.o -o /out/local-process-oracle.so
'
PYTHONPATH="$PWD/build/firmware-python${PYTHONPATH:+:$PYTHONPATH}" \
    python3 tools/firmware/emulate_local_process.py build/bt-bootstrap-abi/local-process-oracle.so \
    > build/bt-bootstrap-abi/process-verification.json
echo 'BT authenticated bootstrap: QNX objects and full link PASS (no install bundle)'
