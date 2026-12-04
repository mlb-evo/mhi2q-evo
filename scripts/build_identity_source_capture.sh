#!/bin/sh
# Host-only build. Does not connect to the head unit.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/identity-source-capture
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/identity-source-capture":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -O2 -Wall -Wextra -Werror \
    -I/out /src/src/identity_source_capture/identity_source_capture.c -o /out/identity_source_capture.part
arm-unknown-nto-qnx6.5.0eabi-readelf -h /out/identity_source_capture.part
mv /out/identity_source_capture.part /out/identity_source_capture
'
python3 - <<'PY'
import hashlib
from pathlib import Path
binary = Path('build/identity-source-capture/identity_source_capture')
digest = hashlib.sha256(binary.read_bytes()).hexdigest()
binary.with_suffix('.sha256').write_text(digest + '\n')
print('Identity capture SHA256: ' + digest)
PY
