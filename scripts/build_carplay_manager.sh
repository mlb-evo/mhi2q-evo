#!/bin/sh
# Development target only, not an installation bundle and no HU connections.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/carplay-manager
python3 scripts/prepare_dsicarplay.py
sh scripts/build_identity_provider.sh
cp build/identity-provider/identity_provider build/carplay-manager/identity_provider
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/carplay-manager":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -DMSS_SESSION_EMBEDDED \
    -DMBEDTLS_CONFIG_FILE=\"airplay/pairing/pair_mbedtls_config.h\" \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include -I/src/build/wireless-receiver \
    src/carplay_manager/carplay_manager.c \
    src/carplay_manager/smartphone_native.c \
    src/carplay_manager/usb/iap2_link.c \
    src/carplay_manager/usb/supervisor.c \
    src/carplay_manager/usb/worker.c \
    src/carplay_manager/usb/iap2_identity.c \
    src/carplay_manager/usb/identity_child.c \
    src/common/carplay_session_descriptor.c \
    src/carplay_manager/usb/airplay/mdns.c \
    src/carplay_manager/usb/airplay/server.c \
    src/carplay_manager/usb/airplay/settings.c src/carplay_manager/usb/airplay/audio.c src/carplay_manager/usb/airplay/session.c src/carplay_manager/usb/airplay/control.c \
    src/carplay_manager/usb/airplay/sap.c \
    src/carplay_manager/usb/airplay/screen_keys.c \
    src/carplay_manager/usb/airplay/mfi_sap_session_client.c \
    src/common/mfi/mfi_sap_session_protocol.c \
    src/common/mfi/mfi_sap_session_backend.c \
    src/common/mfi/mfi_backend.c \
    src/mfi_sap_session_helper/mfi_sap_session_helper.c \
    src/carplay_manager/shared_services.c src/carplay_manager/usb/runtime.c src/carplay_manager/usb/iap2_application.c \
    src/carplay_manager/wlan_bootstrap.c src/carplay_manager/unified_runtime.c \
    src/common/local_process.c src/common/local_peer.c \
    src/common/carplay_bootstrap_paths.c src/common/carplay_bt_bootstrap.c src/common/carplay_session_channel.c \
    $(cat src/carplay_manager/airplay/sources.list src/carplay_manager/dsicarplay/sources.list src/carplay_manager/shared_sources.list src/carplay_manager/wlan/sources.list) \
    -lz -lsocket -lm -o /out/carplay_manager
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 \
    src/mfi_auth_helper/mfi_auth_helper.c src/common/mfi/mfi_backend.c -o /out/mfi_auth_helper
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 \
    src/si_loader_launcher/si_loader_launcher.c src/common/async_log.c -o /out/file_verifier
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/carplay_manager
'
python3 - <<'PY'
from pathlib import Path
import hashlib,json
p=Path('build/carplay-manager')
files=('carplay_manager','identity_provider','mfi_auth_helper','file_verifier')
manifest={name:hashlib.sha256((p/name).read_bytes()).hexdigest() for name in files}
sources = set()
for directory in ('src/carplay_manager', 'src/identity_provider', 'src/mfi_auth_helper',
                  'src/common/iap2', 'src/common/mfi', 'src/si_loader_launcher',
                  'src/mfi_sap_session_helper', 'src/common/crypto', 'third_party/monocypher'):
    sources.update(path for path in Path(directory).rglob('*') if path.suffix in ('.c', '.h'))
sources.update(Path('src/common').glob('*.h'))
sources.add(Path('src/common/carplay_bootstrap_paths.c'))
for listing in ('src/carplay_manager/airplay/sources.list', 'src/carplay_manager/dsicarplay/sources.list',
                'src/carplay_manager/shared_sources.list', 'src/carplay_manager/wlan/sources.list'):
    sources.add(Path(listing))
    sources.update(Path(source) for source in Path(listing).read_text().splitlines())
for directory in ('src/carplay_manager/wlan', 'src/common/airplay', 'src/carplay_manager/dnssd', 'src/common/wireless_audio', 'src/common/carplay_video', 'src/common/net', 'src/common/navigation'):
    sources.update(path for path in Path(directory).rglob('*') if path.suffix in ('.c', '.h'))
sources.update(Path('third_party/mbedtls/include').rglob('*.h'))
sources.add(Path('build/wireless-receiver/dsicarplay_config.h'))
sources.update((Path('src/common/local_peer.c'), Path('src/common/local_process.c'), Path('src/common/local_process.h'), Path('src/bluetooth_handoff_helper/framework_config.h'), Path('src/bluetooth_handoff_helper/p5092_abi.h'), Path('src/common/carplay_bt_bootstrap.c'), Path('src/common/carplay_bt_bootstrap.h'), Path('src/common/carplay_session_channel.c'), Path('src/common/carplay_session_channel.h'), Path('src/common/carplay_session_descriptor.h'), Path('src/common/local_peer.h'), Path('src/common/carplay_session_descriptor.c'), Path('src/common/async_log.c'), Path('scripts/build_carplay_manager.sh'),
                Path('scripts/build_identity_provider.sh'), Path('scripts/prepare_dsicarplay.py'), Path('scripts/stock_framework.py'),
                Path('build/identity-provider/identity_util_fingerprint.h')))
manifest['sources']={str(path):hashlib.sha256(path.read_bytes()).hexdigest()
                     for path in sorted(sources)}
(p/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
assert all(hashlib.sha256((p/name).read_bytes()).hexdigest()==manifest[name] for name in files)
print('carplay_manager development target: three runtime binaries and bundle-only verifier checked; not an install bundle')
PY
