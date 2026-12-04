#!/bin/sh
# Local object/full-link checks using existing private generated inputs; no install bundle.
set -eu
cd "${0%/*}/.."
for name in bt_wireless_config.h bt_wireless_images.h bt_auth_helper_image.h btstack_fingerprint.h; do
    [ -f "build/wireless-receiver/$name" ] || {
        echo "Missing generated BT input: $name"
        exit 1
    }
done
python3 scripts/prepare_bt_wifi.py
mkdir -p build/bt-bootstrap-check
python3 - <<'PY'
from pathlib import Path
import sys
sys.path.insert(0, 'scripts')
from bt_bootstrap_bundle import write_images
write_images(Path('build/wireless-receiver'), Path('build/bt-bootstrap-check/bt_wireless_images.h'))
PY
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-receiver":/inputs:ro \
    -v "$PWD/build/bt-bootstrap-check":/out qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -fPIC -shared -Wl,-z,defs \
    -I/out -I/inputs \
    src/hook_btstack/bt_preload.c src/hook_btstack/bt_phone_events.c \
    src/hook_btstack/bt_phone_lifecycle.c src/hook_btstack/bt_sdp.c \
    src/hook_btstack/bt_rfcomm.c src/hook_btstack/bt_bootstrap_client.c \
    src/hook_btstack/bt_wifi_config.c src/common/crypto/wpa_psk.c \
    src/common/local_peer.c src/common/local_process.c \
    src/common/carplay_bootstrap_paths.c src/common/carplay_bt_bootstrap.c src/common/carplay_bt_channel.c \
    src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
    src/common/carplay_video/receiver_ipc.c \
    src/common/iap2/iap2_identity.c src/common/async_log.c -lsocket -lc -o /out/libbt-unified-manager.so
'
python3 - <<'PYVERIFY'
from pathlib import Path
import hashlib, sys, tempfile
sys.path.insert(0, 'scripts')
from bt_bootstrap_bundle import (HELPERS, UNIFIED_PROFILE, validate_unified)
with tempfile.TemporaryDirectory(prefix='bt-unified-link-') as directory:
    output = Path(directory)
    inputs = Path('build/wireless-receiver').resolve()
    for name in (*HELPERS, 'wireless_receiver'):
        (output / name).symlink_to(inputs / name)
    (output / 'libbt_wireless.so').symlink_to(
        Path('build/bt-bootstrap-check/libbt-unified-manager.so').resolve())
    manifest = {'native_bt_bootstrap': UNIFIED_PROFILE}
    for name in (*HELPERS, 'libbt_wireless.so'):
        manifest[name] = hashlib.sha256((output / name).read_bytes()).hexdigest()
    validate_unified(output, manifest)

print('Actual QNX unified BT hook: complete existing helper bytes, ownership marker, receiver exclusion PASS')
PYVERIFY
echo 'BT bootstrap: QNX unified full link PASS (existing generated inputs; no install bundle)'
