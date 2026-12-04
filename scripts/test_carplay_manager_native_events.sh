#!/bin/sh
# Local QNX oracle + ARM emulation only; no HU, firmware loading or full rebuild.
set -eu
cd "$(dirname "$0")/.."
if [ -d build/firmware-python ]; then
    export PYTHONPATH="$PWD/build/firmware-python${PYTHONPATH:+:$PYTHONPATH}"
fi
python3 -c 'import unicorn'
mkdir -p build/carplay-manager-research
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/carplay-manager-research":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -fPIC -shared \
    tests/carplay_manager_native_events_fixture.c -o /out/native-events-oracle.so
'
python3 tools/firmware/emulate_carplay_manager_events.py \
    build/carplay-manager-research/native-events-oracle.so \
    > build/carplay-manager-research/native-events-verification.json
cat build/carplay-manager-research/native-events-verification.json
