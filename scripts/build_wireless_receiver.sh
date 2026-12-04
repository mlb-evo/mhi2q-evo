#!/bin/sh
# Offline build. Does not contact or change the head unit.
set -eu
[ -z "${WIRELESS_VIDEO:-}" ] || { echo "WIRELESS_VIDEO retired; select screens with --video=main|cluster|both|none"; exit 2; }
cd "$(dirname "$0")/.."
mkdir -p build/wireless-receiver
python3 scripts/prepare_dsicarplay.py
sh scripts/test_crypto_primitives.sh build/wireless-receiver
sh scripts/test_wireless_srp.sh
cp third_party/monocypher/LICENCE.md build/wireless-receiver/Monocypher-LICENCE.md
cp third_party/mbedtls/LICENSE build/wireless-receiver/MbedTLS-LICENSE
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-receiver":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
cc=arm-unknown-nto-qnx6.5.0eabi-gcc
$cc -std=c99 -Wall -Wextra -Werror -O2 \
    -DMBEDTLS_CONFIG_FILE=\"airplay/pairing/pair_mbedtls_config.h\" \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include -I/out \
    $(cat src/carplay_manager/airplay/sources.list src/carplay_manager/dsicarplay/sources.list src/carplay_manager/shared_sources.list) $(sed "/^src\/carplay_manager\/wlan\/receiver.c$/d" src/carplay_manager/wlan/sources.list) tools/wireless/receiver_main.c \
    -lz -lsocket -lm -o /out/wireless_receiver
$cc -std=c99 -Wall -Wextra -Werror -O2 src/wireless_net_observer/wireless_net_observer.c -o /out/wireless_net_observer
$cc -std=c99 -Wall -Wextra -Werror -O2 src/mfi_sap_helper/mfi_sap_helper.c src/common/mfi/mfi_backend.c -o /out/mfi_sap_helper
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/wireless_receiver
'
python3 - <<'PY'
import hashlib,json
from pathlib import Path
p=Path('build/wireless-receiver')
(p/'manifest.json').write_text(json.dumps({name:hashlib.sha256((p/name).read_bytes()).hexdigest() for name in ('wireless_receiver','mfi_sap_helper','stock-framework.sha256')},indent=2)+'\n')
PY
