#!/bin/sh
# Compile-only ABI check; no head-unit connection or playback.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/wireless-audio
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-audio":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cc=$QNX_HOST/usr/bin/arm-unknown-nto-qnx6.5.0eabi-gcc
for unit in wireless_audio_codec; do
    "$cc" -std=c99 -Wall -Wextra -Werror -O2 -c /src/src/common/wireless_audio/$unit.c -o /out/$unit.o
done
"$cc" -std=c99 -Wall -Wextra -Werror -O2 -c /src/src/carplay_audio_service/audio_session.c -o /out/audio_session.o
"$cc" -std=c99 -Wall -Wextra -Werror -O2 -c /src/src/carplay_audio_service/pcm_output.c -o /out/pcm_output.o
"$cc" -std=c99 -Wall -Wextra -Werror -O2 -c /src/tests/qnx_pcm_contract_abi.c -o /out/qnx_pcm_contract_abi.o
'
