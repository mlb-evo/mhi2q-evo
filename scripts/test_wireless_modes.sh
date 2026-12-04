#!/bin/sh
# Local model/codec verification; no HU connection.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d /tmp/wireless-modes.XXXXXX)
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/receiver_latency_test.c -o "$work/latency"
python3 tests/input_latency_summary_test.py
"$work/latency"
python3 - "$work/in.plist" <<'PY'
import plistlib, sys
with open(sys.argv[1], 'wb') as f:
    plistlib.dump({'params': {'resources': [{'resourceID': 1, 'entity': 1},
                                          {'resourceID': 2, 'entity': 2}],
                  'appStates': [{'appStateID': 1, 'entity': 1, 'speechMode': 2},
                                {'appStateID': 2, 'entity': 2},
                                {'appStateID': 3, 'entity': 1}]}}, f, fmt=plistlib.FMT_BINARY)
PY
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_modes_test.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/carplay_manager/dsicarplay/dsicarplay_provider.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c src/carplay_manager/airplay/clock.c \
    src/common/async_log.c -o "$work/modes"
"$work/modes" "$work/out.plist" "$work/in.plist"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/request_ui_url_test.c src/carplay_manager/dsicarplay/native_unicode.c \
    src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/dsicarplay/dsicarplay_provider.c src/carplay_manager/iap2/iap2_phone.c \
    src/carplay_manager/iap2/iap2_now_playing.c src/carplay_manager/airplay/clock.c \
    src/common/async_log.c -o "$work/ui-url"
"$work/ui-url" "$work"
python3 - "$work" <<'URL_VECTORS'
import pathlib, plistlib, sys
root = pathlib.Path(sys.argv[1])
for name, url in [('tel', 'tel:+37112345678'), ('utf8', 'maps:Москва'),
                  ('empty', ''), ('limit', 'a' * 1023), ('null', None)]:
    expected = {'type': 'requestUI'}
    if url is not None:
        expected['params'] = {'url': url}
    assert plistlib.loads((root / ('url-' + name)).read_bytes()) == expected
print('DSICarplay requestUI2: native callback, owned Unicode URL, literal plist vectors, bounds, errors, reconnect and private-log absence PASS')
URL_VECTORS
${CC:-cc} -std=c99 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    tests/wireless_rotary_batch_test.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/carplay_manager/dsicarplay/dsicarplay_provider.c \
    src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/carplay_manager/airplay/clock.c src/common/async_log.c -o "$work/rotary"
"$work/rotary"
python3 - "$work/out.plist" <<'PY'
import plistlib, sys
with open(sys.argv[1], 'rb') as f:
    actual = plistlib.load(f)
assert actual == {'type': 'changeModes', 'params': {
    'resources': [{'resourceID': 1, 'transferType': 1, 'transferPriority': 500,
                   'takeConstraint': 500, 'borrowConstraint': 1000},
                  {'resourceID': 2, 'transferType': 3, 'transferPriority': 100,
                   'unborrowConstraint': 500}],
    'appStates': [{'appStateID': 2, 'state': False}, {'appStateID': 3, 'state': True},
                  {'appStateID': 1, 'speechMode': 2}], 'reasonStr': 'test'}}, actual
for transfer in range(1, 5):
    with open(sys.argv[1] + '.' + str(transfer), 'rb') as f:
        variant = plistlib.load(f)
    resource = {'resourceID': 2, 'transferType': transfer}
    if transfer == 1:
        resource.update(transferPriority=100, takeConstraint=100, borrowConstraint=100)
    elif transfer == 3:
        resource.update(transferPriority=100, unborrowConstraint=100)
    params = {'resources': [resource]}
    if transfer == 1:
        params['appStates'] = [{'appStateID': 1, 'speechMode': -1}]
    assert variant == {'type': 'changeModes', 'params': params}, variant
print('DSICarplay: independent plist vector, bounded queue, copied arguments, reconnect and observe PASS')
PY

${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_dsi_errors_test.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/carplay_manager/dsicarplay/dsicarplay_provider.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c src/carplay_manager/airplay/clock.c \
    src/common/async_log.c -o "$work/errors"
"$work/errors"

${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_dsi_responses_test.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/carplay_manager/dsicarplay/dsicarplay_provider.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c src/carplay_manager/airplay/clock.c \
    src/carplay_manager/dsicarplay/dsicarplay_native.c src/common/async_log.c -o "$work/responses"
"$work/responses"

WIRELESS_HOST_SOURCE=tests/wireless_resource_event_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/resource-event-test
build/wireless-receiver/resource-event-test

WIRELESS_HOST_SOURCE=tests/wireless_media_buttons_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/media-buttons-test
build/wireless-receiver/media-buttons-test

WIRELESS_HOST_SOURCE=tests/wireless_dsi_startup_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/dsi-startup-test
build/wireless-receiver/dsi-startup-test "$work"
python3 - "$work" <<'PY'
import pathlib, plistlib, sys
root = pathlib.Path(sys.argv[1])
def read(name):
    return plistlib.loads((root / name).read_bytes())
assert read('profile_utf8')['name'] == 'Экран 🚗'
zero = read('profile_zero_metadata')
assert zero['name'] == ''
assert zero['displays'][0]['widthPhysical'] == 0
assert zero['displays'][0]['heightPhysical'] == 0
urls = [None, None, 'mobilephone:', 'maps:', 'music:', 'nowplaying:']
for i, url in enumerate(urls):
    expected = {'type': 'requestUI'}
    if url:
        expected['params'] = {'url': url}
    assert read('ui' + str(i)) == expected
assert read('hid') == {'type': 'hidSendReport', 'uuid': '68ff68ef-6c8f-4b01-ac10-f0dc993b7185', 'hidReport': bytes([2, 0, 0, 0])}
p = read('profile')
assert p['name'] == 'HMI Display' and p['nightMode'] is True and p['rightHandDrive'] == '1'
assert p['modes'] == {'resources': [{'resourceID': 1, 'transferType': 1, 'transferPriority': 500, 'takeConstraint': 500, 'borrowConstraint': 1000}], 'appStates': [{'appStateID': 2, 'state': True}]}
assert p['displays'][0]['widthPhysical'] == 189 and p['displays'][0]['heightPhysical'] == 89
print('DSICarplay startup: independent UI/HID/profile vectors, frozen profile, focus and release-overflow PASS')
PY
sh scripts/test_wireless_dsi_extension.sh

python3 - "$work" <<'VECTORS'
import pathlib, plistlib, sys
root = pathlib.Path(sys.argv[1])
values = [0, 1, 2, 0xffffffff, -1, 0x100000000, True, '1', [], {}, None, 1.5]
for i, value in enumerate(values):
    params = {'hidInputMode': value} if value is not None else {}
    (root / ('input' + str(i))).write_bytes(plistlib.dumps(
        {'type': 'hidSetInputMode', 'params': params}, fmt=plistlib.FMT_BINARY))
VECTORS
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_text_input_test.c src/carplay_manager/profile/modes.c \
    src/carplay_manager/airplay/plist.c src/carplay_manager/dsicarplay/dsicarplay_provider.c \
    src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/carplay_manager/airplay/clock.c src/common/async_log.c -o "$work/text-input"
"$work/text-input" "$work"
python3 - "$work" <<'VECTORS'
import pathlib, plistlib, sys
root = pathlib.Path(sys.argv[1])
for night in (0, 1):
    actual = plistlib.loads((root / ('night' + str(night))).read_bytes())
    assert actual == {'type': 'setNightMode', 'params': {'nightMode': bool(night)}}
    assert type(actual['params']['nightMode']) is bool
print('DSICarplay night/text input: independent plist vectors, reply ABI, invalidation, retries and reentrant publication PASS')
VECTORS

# Real receiver handlers with a caller-owned callback table and no DSI provider.
WIRELESS_HOST_SOURCE=tests/wlan_platform_test.c \
    sh scripts/build_wireless_receiver_host.sh build/wireless-receiver/platform-test
build/wireless-receiver/platform-test
