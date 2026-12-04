#!/usr/bin/env python3
"""User-run, read-only wireless identity collection and stock USB hash check.

Never prints the authorization token on the first line of the target file.
Does not install files, stop services, or alter the head unit.
"""
import argparse
import re
import shlex
import sys
from pathlib import Path

from hu_remote import Remote

# Mirrored target-record fields from src/common/carplay_control_target.h.
WCC_ID_BYTES = 6
WCC_ID_HEX_BYTES = WCC_ID_BYTES * 2
WCC_TOKEN_BYTES = 32
# Mirrored defensive capture bound from carplay_usb_target.h, not a USB limit.
IAP2_CONTROL_STRING_MAX_BYTES = 256
WCU_HEX_PER_BYTE = 2
WCU_MAX_HEX_BYTES = (IAP2_CONTROL_STRING_MAX_BYTES - 1) * WCU_HEX_PER_BYTE

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'firmware'))
from carplay_usb_identity import matching_products


def capture_command(root='/tmp', usb=False):
    command = '''
wcb_found=0
for wcb_file in %s/wcp-auth-*.phone; do
    [ -f "$wcb_file" ] && [ ! -L "$wcb_file" ] || continue
    wcb_token=
    wcb_phone=
    {
        IFS= read -r wcb_token || :
        IFS= read -r wcb_phone || :
    } < "$wcb_file"
    [ "${#wcb_token}" -eq @TOKEN_BYTES@ ] || continue
    case "$wcb_token" in *[!0-9a-fA-F]*) continue;; esac
    [ "${#wcb_phone}" -eq @ID_HEX_BYTES@ ] || continue
    case "$wcb_phone" in *[!0-9a-fA-F]*) continue;; esac
    wcb_gate=${wcb_file%%.phone}
    [ -f "$wcb_gate" ] && [ ! -L "$wcb_gate" ] || continue
    wcb_gate_token=
    IFS= read -r wcb_gate_token < "$wcb_gate" || :
    [ "$wcb_gate_token" = "$wcb_token" ] || continue
    echo "wireless_phone_id=$wcb_phone"
    wcb_found=1
done
[ "$wcb_found" -eq 1 ] || echo wireless_phone_id=unavailable
'''.replace('@TOKEN_BYTES@', str(WCC_TOKEN_BYTES)).replace(
        '@ID_HEX_BYTES@', str(WCC_ID_HEX_BYTES)) % shlex.quote(root)
    if usb:
        command = command.replace('    echo "wireless_phone_id=$wcb_phone"', '''    wcb_usb_file=$wcb_gate.usb
    [ -f "$wcb_usb_file" ] && [ ! -L "$wcb_usb_file" ] || continue
    wcb_usb_token=
    wcb_usb=
    {
        IFS= read -r wcb_usb_token || :
        IFS= read -r wcb_usb || :
    } < "$wcb_usb_file"
    [ "$wcb_usb_token" = "$wcb_token" ] || continue
    [ "${#wcb_usb}" -ge 2 ] && [ "${#wcb_usb}" -le @MAX@ ] || continue
    case "$wcb_usb" in *[!0-9a-fA-F]*) continue;; esac
    [ "$(( ${#wcb_usb} % 2 ))" -eq 0 ] || continue
    echo "wireless_usb_hex=$wcb_usb"'''.replace('@MAX@', str(WCU_MAX_HEX_BYTES)))
        command = command.replace('echo wireless_phone_id=unavailable',
                                  'echo wireless_usb_hex=unavailable')
    return command


def parse_usb(raw):
    records = set()
    for line in raw.decode('ascii').splitlines():
        if line == 'wireless_usb_hex=unavailable':
            continue
        match = re.fullmatch(r'wireless_usb_hex=([0-9a-fA-F]{2,' +
                            str(WCU_MAX_HEX_BYTES) + r'})', line)
        if not match or len(match.group(1)) % 2:
            raise ValueError('Unexpected USB capture output')
        records.add(bytes.fromhex(match.group(1)))
    return sorted(records)


def parse_ids(raw):
    ids = set()
    for line in raw.decode('ascii').splitlines():
        if line == 'wireless_phone_id=unavailable':
            continue
        match = re.fullmatch(r'wireless_phone_id=([0-9a-fA-F]{' +
                            str(WCC_ID_HEX_BYTES) + r'})', line)
        if not match:
            raise ValueError('Unexpected capture output; not printing its contents')
        ids.add(match.group(1).upper())
    return sorted(ids)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', default='mmi')
    parser.add_argument('--expected-address', help='Compare USB field with saved TMDeviceID MD5')
    args = parser.parse_args()
    try:
        usb = args.expected_address is not None
        raw = Remote(args.target).run(capture_command(usb=usb), read_only=True)
        if usb:
            records = parse_usb(raw)
            if len(records) != 1:
                print('USB identifier unavailable or ambiguous; diagnostic hook required.',
                      file=sys.stderr)
                return 2
            products = matching_products(records[0], args.expected_address)
            if len(products) != 1:
                print('stock_usb_address_match=false')
                return 2
            print('stock_usb_address_match=true')
            print('usb_vendor_id=05ac')
            print('usb_product_id=%04x' % products[0])
            return 0
        ids = parse_ids(raw)
    except Exception:
        # Remote failure bytes could contain private data. Keep them off stdout/stderr.
        print('Capture failed; no identifier collected.', file=sys.stderr)
        return 1
    if not ids:
        print('wireless_phone_id=unavailable')
        print('Run while wireless CarPlay is connected.', file=sys.stderr)
        return 1
    for phone in ids:
        print('wireless_phone_id=' + phone)
    if len(ids) != 1:
        print('Multiple targets found; no automatic binding selected.', file=sys.stderr)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
