#!/bin/sh
# Host-only dependencies for the wireless btstack library; no standalone BT probes.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/wireless-receiver
python3 tools/firmware/inspect_p5092_bt_phone_events.py \
    local_logs/wireless-btstack/files/eso/bin/apps/btstack
python3 tools/firmware/emulate_p5092_sdp_lifecycle.py \
    local_logs/wireless-btstack/files/eso/bin/apps/btstack
python3 tools/firmware/inspect_p5092_bt_peer_name.py \
    local_logs/wireless-btstack/files/eso/bin/apps/btstack
python3 tools/firmware/inspect_p5092_cm_context.py \
    local_logs/wireless-btstack/files/eso/bin/apps/btstack \
    local_logs/bt-loader.kfcrxzc8/files/eso/lib/libosal.so
python3 scripts/generate_btstack_fingerprint.py \
    local_logs/wireless-btstack/files/eso/bin/apps/btstack build/wireless-receiver/btstack_fingerprint.h
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-receiver":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cc=arm-unknown-nto-qnx6.5.0eabi-gcc
$cc -std=c99 -Wall -Wextra -Werror -O2 /src/src/bt_loader_launcher/bt_loader_launcher.c -o /out/bt_loader_launcher
$cc -std=c99 -Wall -Wextra -Werror -O2 /src/src/mfi_auth_helper/mfi_auth_helper.c /src/src/common/mfi/mfi_backend.c -o /out/mfi_auth_helper
'
python3 - <<'PYIMAGE'
from pathlib import Path
p=Path('build/wireless-receiver')
b=(p/'mfi_auth_helper').read_bytes()
(p/'bt_auth_helper_image.h').write_text('static const unsigned char auth_helper_image[] = {'+','.join(str(x) for x in b)+'};\n')
PYIMAGE
