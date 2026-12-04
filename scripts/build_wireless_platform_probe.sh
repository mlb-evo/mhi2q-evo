#!/bin/sh
# Host only. Creates standalone QNX executable; no connection to MMI.
set -eu
cd "$(dirname "$0")/.."
sh scripts/test_crypto_primitives.sh build/wireless-platform
cp third_party/monocypher/LICENCE.md build/wireless-platform/Monocypher-LICENCE.md
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-platform":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -I/out \
    /src/third_party/monocypher/monocypher.c \
    /src/third_party/monocypher/monocypher-ed25519.c \
    /src/src/common/crypto/crypto_primitives.c \
    /src/src/carplay_manager/airplay/pairing/pair_verify.c \
    /src/src/carplay_manager/wlan/iap2_tunnel_rx.c \
    /src/src/common/iap2/iap2_tunnel_key.c \
    /src/src/carplay_manager/wlan/crypto_selftest.c \
    /src/tests/wireless_platform_test.c \
    -lsocket -o /out/wireless_platform_probe
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/wireless_platform_probe
'
python3 - <<'PY'
import hashlib,json
from pathlib import Path
p=Path('build/wireless-platform')
(p/'manifest.json').write_text(json.dumps({'wireless_platform_probe':hashlib.sha256((p/'wireless_platform_probe').read_bytes()).hexdigest()},indent=2)+'\n')
PY
