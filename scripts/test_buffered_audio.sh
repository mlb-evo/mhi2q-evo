#!/bin/sh
# Local loopback only: real FDK, independent Python APAP/plist vectors, sanitizers.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/buffered-audio.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    tests/buffered_audio_codec_test.c src/common/wireless_audio/buffered_audio.c \
    third_party/monocypher/monocypher.c src/common/async_log.c -o "$work/codec"
"${PAIR_TEST_PYTHON:-python3}" tests/buffered_audio_vectors.py "$work/vectors"
"$work/codec" "$work/vectors"
sh scripts/build_carplay_audio_service_host.sh "$work/helper-MOCK-DRIVER"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs -Ithird_party/fdk-aac/libSYS/include \
    tests/buffered_fcntl_test.c tests/wireless_audio_driver_stub.c \
    src/carplay_audio_service/aac_decoder.c src/carplay_audio_service/pcm_output.c \
    src/common/wireless_audio/buffered_audio.c src/common/wireless_audio/audio_ipc.c src/common/wireless_audio/wireless_audio_codec.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c src/common/async_log.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    build/fdk-host-sanitize/libfdk-aac.a -lm -o "$work/fcntl"
"$work/fcntl"
"${PAIR_TEST_PYTHON:-python3}" tests/buffered_audio_service_test.py "$work/helper-MOCK-DRIVER"
WIRELESS_HOST_SOURCE=tests/buffered_receiver_test.c \
    sh scripts/build_wireless_receiver_host.sh "$work/receiver"
"${PAIR_TEST_PYTHON:-python3}" - "$work/fixtures" <<'PY'
import plistlib
from pathlib import Path
import struct
import sys
sys.path.insert(0, 'tests')
from buffered_audio_service_test import COOKIE
setup = {'type': 103, 'audioType': 'media', 'audioFormat': 0x800000,
         'audioFormatIndex': 23, 'packetFormatAPAP': True, 'spf': 1024, 'shk': bytes(range(32))}
objects = [
    {'streams': [dict(setup, shk=bytes(31))]},
    {'streams': [setup]},
    {'magicCookieID': 41, 'magicCookie': COOKIE},
    {'rate': 1.0, 'mediaTimeValue': 0, 'mediaTimeScale': 48000},
    {'rate': 1.0},
    {'rate': 0.0},
    {'flushUntilSeq': 1, 'flushUntilMediaTimeValue': 1024, 'flushUntilMediaTimeScale': 48000},
    {'rate': 2.0},
    {'streams': [{'type': 102}]},
    {'streams': [{'type': 103}]},
    # Non-default metadata on a reopened RTP lane (synthetic mode value).
    {'streams': [dict(setup, packetFormatAPAP=False, audioMode='PRIVATE-BUFFERED-MODE\n')]},
    {'streams': [{'type': 103}]},
    # Media handover on the shared WLAN lane (car log 2026-12-03): the phone
    # sets up the next media stream before it tears down the current one.
    {'streams': [dict(setup, packetFormatAPAP=False, streamConnectionID=1031)]},
    {'streams': [{'type': 102, 'audioType': 'media', 'audioFormat': 0x800000,
                  'audioLatencyMs': 1000, 'controlPort': 60655,
                  'streamConnectionID': 1021}]},
    {'streams': [{'type': 103, 'streamConnectionID': 1031}]},
    {'streams': [dict(setup, packetFormatAPAP=False, streamConnectionID=1032)]},
    {'streams': [{'type': 102, 'audioType': 'media', 'streamConnectionID': 1021}]},
    {'streams': [{'type': 103, 'streamConnectionID': 1032}]},
]
wire = [plistlib.dumps(value, fmt=plistlib.FMT_BINARY) for value in objects]
Path(sys.argv[1]).write_bytes(b''.join(struct.pack('>H', len(value)) + value for value in wire))
PY
echo aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa > "$work/gate"
# No pipefail in POSIX sh: capture to a file so a receiver failure still fails.
status=0
"$work/receiver" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER" >"$work/receiver.log" 2>&1 || status=$?
cat "$work/receiver.log"
[ "$status" -eq 0 ]
grep -q 'buffered_setup accepted=aac_lc_48000_stereo packet_format=apap ' "$work/receiver.log"
grep -q 'buffered_setup accepted=aac_lc_48000_stereo packet_format=rtp ' "$work/receiver.log"
grep -q 'audio_state lane=2 type=103 .*reason=media_handover' "$work/receiver.log"
grep -q 'audio_state lane=2 type=102 .*reason=media_handover' "$work/receiver.log"
! grep -q 'PRIVATE-BUFFERED-MODE' "$work/receiver.log"
