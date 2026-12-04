#!/bin/sh
# Host integration only, no HU access; independent literal wire/plist vectors.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-audio-receiver.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${PAIR_TEST_PYTHON:-python3}" - "$work/fixtures" <<'PY'
import plistlib, struct, sys
from pathlib import Path
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
streams = [{'type': 100, 'audioType': 'telephony', 'audioFormat': 16, 'streamConnectionID': 41},
           {'type': 101, 'audioType': 'default', 'audioFormat': 32768, 'streamConnectionID': 42}]
fixtures = [plistlib.dumps({'streams': streams}, fmt=plistlib.FMT_BINARY),
            plistlib.dumps({'streams': [{'type': 100}]}, fmt=plistlib.FMT_BINARY)]
for stream, size in zip(streams, (320, 1920)):
    key = HKDF(algorithm=hashes.SHA512(), length=32,
               salt=('DataStream-Salt'+str(stream['streamConnectionID'])).encode(),
               info=b'DataStream-Output-Encryption-Key').derive(bytes(range(32)))
    header = bytes.fromhex('806400000000000000000007')
    pcm = bytes.fromhex('01020304') * (size // 4)
    fixtures.append(header + ChaCha20Poly1305(key).encrypt(bytes(12), pcm, header[4:12]) + bytes(8))
fixtures.append(plistlib.dumps({'streams': [{'type': 102, 'audioType': 'media', 'audioFormat': 8388608, 'streamConnectionID': 43}]}, fmt=plistlib.FMT_BINARY))
fixtures.append(plistlib.dumps({'streams': [dict(streams[0], streamConnectionID=44)]}, fmt=plistlib.FMT_BINARY))
Path(sys.argv[1]).write_bytes(b''.join(struct.pack('>H', len(x))+x for x in fixtures))
PY
sh scripts/build_carplay_audio_service_host.sh "$work/helper-MOCK-DRIVER"
WIRELESS_HOST_SOURCE=tests/wireless_audio_receiver_test.c WIRELESS_HOST_TEST_FLAGS=-DWCP_TEST_FIXED_PORTS \
    sh scripts/build_wireless_receiver_host.sh "$work/test"
echo aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa > "$work/gate"
"$work/test" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER"

WAI_TEST_PARAMS_FAIL=1 "$work/test" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER"
WAI_TEST_OPEN_FAIL=1 "$work/test" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER"
WAI_TEST_BIND_RACE=1 "$work/test" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER"
