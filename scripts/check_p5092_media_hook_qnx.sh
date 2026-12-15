#!/bin/sh
# Build a candidate preload locally; this script never installs or loads it.
set -eu
cd "${0%/*}/.."
mkdir -p build/p5092-media-hook
python3 scripts/prepare_p5092_media_hook.py "$1" build/p5092-media-hook/p5092_media_gates.h
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/p5092-media-hook":/out \
    qnx65-armv7-toolchain:latest sh -c '
    set -eu
    export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
    export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
    arm-unknown-nto-qnx6.5.0eabi-gcc -shared -fPIC -marm -O2 -std=c99 \
        -fvisibility=hidden -Wall -Wextra -Werror -I/out -Wl,-z,defs \
        /src/src/hook_media/media_preload.c /src/src/hook_media/p5092_entry_adapter.c \
        /src/src/hook_media/p5092_entry_lookup.c /src/src/common/async_log.c \
        /src/src/hook_media/media_image.c \
        /src/third_party/monocypher/monocypher.c \
        /src/third_party/monocypher/monocypher-ed25519.c -lc -o /out/libcarplay_media.so.part
    count=$(arm-unknown-nto-qnx6.5.0eabi-nm /out/libcarplay_media.so.part | grep -ci emutls || true)
    [ "$count" = 0 ] || { echo "REJECTED: emutls present"; exit 1; }
    mv /out/libcarplay_media.so.part /out/libcarplay_media.so
    '
echo 'P5092 media preload candidate: QNX compile PASS; not installed or loaded'
