#!/bin/sh
# QNX/O2 link verification only, not an executable/install bundle.
set -eu
cd "${0%/*}/.."
python3 scripts/prepare_dsicarplay.py
mkdir -p build/carplay-manager-research
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/carplay-manager-research":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
# Supply the manager clock to the isolated link without pulling in either transport.
cat > /out/shared-services-clock.c <<EOF
#include "airplay/clock.h"
uint64_t cm_now_ms(void) { return airplay_clock_now_ms(); }
EOF
arm-unknown-nto-qnx6.5.0eabi-gcc -shared -fPIC -O2 -std=c99 -Wall -Wextra -Werror \
    -Isrc/carplay_manager -Isrc/common -I/src/build/wireless-receiver /out/shared-services-clock.c \
    src/carplay_manager/shared_services.c src/carplay_manager/smartphone_native.c \
    $(cat src/carplay_manager/dsicarplay/sources.list) \
    src/carplay_manager/vehicle_provider.c \
    src/carplay_manager/vehicle_measurements.c src/carplay_manager/iap2/iap2_vehicle.c \
    src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/airplay/clock.c src/carplay_manager/dsicarplay/native_unicode.c \
    src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c src/common/async_log.c \
    -Wl,-z,defs -lsocket -lc -o /out/shared-services-link-check.so
'
echo 'Shared smartphone-app/DSICarplay QNX/O2 link: PASS (verification module only)'
