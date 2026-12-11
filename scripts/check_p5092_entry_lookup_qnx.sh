#!/bin/sh
# Compile the offline lookup kernel for ABI inspection; no preload entry or deployment.
set -eu
cd "${0%/*}/.."
mkdir -p build/p5092-fileplayer-entry-lookup
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/p5092-fileplayer-entry-lookup":/out \
    qnx65-armv7-toolchain:latest sh -c '
    set -eu
    export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
    export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
    arm-unknown-nto-qnx6.5.0eabi-gcc -shared -fPIC -marm -O2 -std=c99 \
        -Wall -Wextra -Werror -fno-builtin -Wl,-z,defs \
        /src/tools/firmware/fileplayer/p5092_entry_lookup.c -o /out/lookup.so.part
    count=$(arm-unknown-nto-qnx6.5.0eabi-nm /out/lookup.so.part | grep -ci emutls || true)
    [ "$count" = 0 ] || { echo "REJECTED: emutls present"; exit 1; }
    mv /out/lookup.so.part /out/lookup.so
    '
echo 'P5092 native lookup kernel: QNX ARM compile PASS (not a loadable media hook)'
