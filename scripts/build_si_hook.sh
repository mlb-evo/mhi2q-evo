#!/bin/sh
# Local-only QNX build. No deployment or head-unit transport.
set -eu
cd "${0%/*}/.."
sh scripts/check_si_wireless_qnx.sh
mkdir -p build/si-wireless
python3 scripts/prepare_si_hook_host.py \
    local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator \
    build/si-wireless/smartphone_integrator.hook-host
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/si-wireless-check":/gates:ro \
    -v "$PWD/build/si-wireless":/out qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
cc=arm-unknown-nto-qnx6.5.0eabi-gcc
sources=""
for unit in runtime bt_bootstrap bt_discovery managed_profile arm_intercepts p5092_intercepts p5092_support wireless_payload p5092_owner callback_gate child_session child_transport child_timer child_reply child_native_lifetime child_registration child_lifecycle p5092_child p5092_child_registration native_queue native_strings dispatch_boundary p5092_md5 p5092_identity canonical_identity records p5092_records; do
    sources="$sources src/hook_smartphone_integrator/$unit.c"
done
$cc -shared -fPIC -marm -O2 -std=c99 -Wall -Wextra -Werror -I/gates \
    $sources src/common/local_process.c src/common/carplay_bt_bootstrap.c src/common/carplay_bt_channel.c src/common/carplay_session_channel.c src/common/local_peer.c src/common/carplay_session_descriptor.c src/common/async_log.c \
    -Wl,-z,defs -lsocket -lc -o /out/libsi_wireless.so.part
count=$(arm-unknown-nto-qnx6.5.0eabi-nm /out/libsi_wireless.so.part | grep -ci emutls || true)
[ "$count" = 0 ] || { echo "REJECTED: emutls present"; exit 1; }
arm-unknown-nto-qnx6.5.0eabi-readelf -h /out/libsi_wireless.so.part
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/libsi_wireless.so.part
mv /out/libsi_wireless.so.part /out/libsi_wireless.so
$cc -marm -O2 -std=c99 -Wall -Wextra -Werror \
    src/si_loader_launcher/si_loader_launcher.c src/common/async_log.c \
    -o /out/si_loader_launcher.part
mv /out/si_loader_launcher.part /out/si_loader_launcher
'
python3 - <<'PY'
import hashlib
import json
from pathlib import Path
p = Path('build/si-wireless/libsi_wireless.so')
(p.parent / 'manifest.json').write_text(json.dumps({
    'status': 'LOCAL_BUILD_REQUIRES_RUNTIME_ORACLE_AND_HU_VALIDATION',
    'firmware_sha256': 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239',
    p.name: hashlib.sha256(p.read_bytes()).hexdigest(),
    'smartphone_integrator.hook-host': hashlib.sha256((p.parent / 'smartphone_integrator.hook-host').read_bytes()).hexdigest(),
    'si_loader_launcher': hashlib.sha256((p.parent / 'si_loader_launcher').read_bytes()).hexdigest(),
    'sources': {str(f): hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(
        list(Path('src/hook_smartphone_integrator').glob('*.[ch]')) +
        list(Path('src/si_loader_launcher').glob('*.c')) +
        [Path('deploy/unified_manager/smartphone_integrator.json'),
         Path('src/common/local_process.c'), Path('src/common/local_process.h'),
         Path('src/common/carplay_bt_bootstrap.c'), Path('src/common/carplay_bt_bootstrap.h'),
         Path('src/common/carplay_bt_channel.c'), Path('src/common/carplay_bt_channel.h'),
         Path('src/common/carplay_session_channel.c'), Path('src/common/carplay_session_channel.h'),
         Path('src/common/local_peer.c'), Path('src/common/local_peer.h'),
         Path('src/common/carplay_session_descriptor.c'), Path('src/common/carplay_session_descriptor.h'),
         Path('src/common/smartphone_app_protocol.h'), Path('src/common/async_log.c'), Path('src/common/async_log.h'),
         Path('src/carplay_manager/dsicarplay/native_unicode.c'), Path('src/carplay_manager/dsicarplay/native_unicode.h'), Path('src/common/utf8.h')])},
    'oracles': {f.name: hashlib.sha256(f.read_bytes()).hexdigest()
                for f in sorted(Path('build/si-wireless-check').glob('*oracle.so'))},
}, indent=2) + '\n')
PY
echo 'Built local SI hook. This alone is not an installation bundle or a validated HU release.'
