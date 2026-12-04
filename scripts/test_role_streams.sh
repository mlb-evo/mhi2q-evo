#!/bin/sh
# Local-only instance lifecycle integration, actual receiver/service/native focus.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/role-streams.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sh scripts/build_carplay_audio_service_host.sh "$work/helper-MOCK-DRIVER"
WIRELESS_HOST_SOURCE=tests/wireless_role_streams_test.c sh scripts/build_wireless_receiver_host.sh "$work/receiver"
"${PAIR_TEST_PYTHON:-python3}" - "$work/fixtures" <<'PY'
from pathlib import Path
import plistlib, struct, sys
buffered = {'type': 103, 'audioType': 'media', 'audioFormat': 0x800000,
            'audioFormatIndex': 23, 'packetFormatAPAP': True, 'spf': 1024, 'shk': bytes(range(32))}
alert = {'type': 100, 'audioType': 'alert', 'audioFormat': 0x10000000, 'streamConnectionID': 81}
phone = dict(alert, audioType='telephony', streamConnectionID=82)
objects = [[buffered], [alert], [phone], [{'type': 100}],
           [{'type': 103}, {'type': 100, 'streamConnectionID': 99}],
           [dict(alert, audioType='AlErT', streamConnectionID=84)],
           [{'type': 100, 'streamConnectionID': 81}],
           [{'type': 100, 'streamConnectionID': 84}, {'type': 100, 'streamConnectionID': 82}],
           [{'type': 103}]]
wire = [plistlib.dumps({'streams': value}, fmt=plistlib.FMT_BINARY) for value in objects]
Path(sys.argv[1]).write_bytes(b''.join(struct.pack('>H', len(x)) + x for x in wire))
PY
echo aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa > "$work/gate"
"$work/receiver" "$work/fixtures" "$work/gate" "$work/helper-MOCK-DRIVER"
