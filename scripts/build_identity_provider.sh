#!/bin/sh
# Host-only build; no deployment or saved identity values.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/identity-provider
python3 - <<'PY'
from pathlib import Path
import sys,zlib
sys.path.insert(0,'.')
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_loader import UTIL
elf=SavedELF(Path('local_logs/bt-loader.kfcrxzc8/files/eso/lib/libutil.so'),UTIL)
Path('build/identity-provider/identity_util_fingerprint.h').write_text(
    '/* SHA256-pinned on host; full size/CRC match on unit (compatibility, not authentication). */\n'
    '#define P5092_UTIL_FILE_BYTES %du\n#define P5092_UTIL_FILE_CRC32 0x%08xu\n' % (len(elf.raw),zlib.crc32(elf.raw)))
PY
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/identity-provider":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -I/out \
    /src/src/identity_provider/identity_provider.c /src/src/identity_provider/p5092_identity.c \
    /src/src/common/iap2/iap2_identity.c -Wl,-rpath,/eso/lib -o /out/identity_provider
'
