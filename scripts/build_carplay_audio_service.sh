#!/bin/sh
# Offline ARM/QNX link, pinned portable decoder; never contacts HU.
set -eu
cd "${0%/*}/.."
mkdir -p build/carplay-audio-service
cp third_party/opus/COPYING build/carplay-audio-service/OPUS-COPYING
cp third_party/fdk-aac/NOTICE build/carplay-audio-service/FDK-AAC-NOTICE
# Complete, unmodified codec sources must accompany redistributed binaries.
tar -czf build/carplay-audio-service/fdk-aac-2.0.3-source.tar.gz -C third_party fdk-aac
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/carplay-audio-service":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
export PATH=$QNX_HOST/usr/bin:$PATH
cd /src
python3 scripts/build_fdk_aac.py --qnx /out/fdk
python3 scripts/build_opus.py --qnx /out/opus
cc=arm-unknown-nto-qnx6.5.0eabi-gcc
$cc -std=c99 -Wall -Wextra -Werror -O2 -Ithird_party/opus/include -Ithird_party/fdk-aac/libSYS/include \
    src/carplay_audio_service/carplay_audio_service.c \
    src/carplay_audio_service/microphone.c src/common/wireless_audio/microphone_protocol.c \
    src/carplay_audio_service/buffered_session.c src/common/wireless_audio/buffered_audio.c \
    src/carplay_audio_service/aac_decoder.c src/common/wireless_audio/audio_ipc.c \
    src/carplay_audio_service/audio_session.c src/carplay_audio_service/speech_playout.c \
    src/carplay_audio_service/pcm_playout.c src/carplay_audio_service/pcm_output.c src/common/wireless_audio/wireless_audio_codec.c \
    src/common/async_log.c src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    /out/fdk/libfdk-aac.a /out/opus/libopus.a -lsocket -lasound -lm -o /out/carplay_audio_service
arm-unknown-nto-qnx6.5.0eabi-readelf -d /out/carplay_audio_service
'
