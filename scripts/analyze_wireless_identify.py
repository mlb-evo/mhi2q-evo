#!/usr/bin/env python3
"""Offline APDIAG Identify comparison; never print payload strings/identifiers."""
import argparse
import json
from pathlib import Path
import re
import struct

# IdentificationInformation fields used by the source audit; checked against literal vectors.
IAP2_IDENTIFICATION_HEADER_BYTES = 6
IAP2_IDENTIFICATION_NAME = 0
IAP2_IDENTIFICATION_MODEL = 1
IAP2_IDENTIFICATION_MANUFACTURER = 2
IAP2_IDENTIFICATION_SERIAL = 3
IAP2_IDENTIFICATION_FIRMWARE_VERSION = 4
IAP2_IDENTIFICATION_HARDWARE_VERSION = 5
IAP2_IDENTIFICATION_CURRENT_LANGUAGE = 12
IAP2_IDENTIFICATION_SUPPORTED_LANGUAGE = 13

STAGES = ('identify.encode.before', 'identify.encode.after', 'identify.transport.return')
# Names from local carplay-wifi-extractor identification.py; not a full spec.
TRANSPORTS = {14: 'serial', 15: 'usb_device', 16: 'usb_host',
              17: 'bluetooth', 24: 'wireless_carplay'}
WIRELESS_IDS = {0x4300, 0x4301, 0x4e0d, 0x4e0e, 0x5702, 0x5703}


def tlvs(data):
    out = []
    offset = 0
    while offset < len(data):
        if len(data) - offset < 4:
            raise ValueError('Truncated TLV header')
        length, tag = struct.unpack_from('>HH', data, offset)
        if length < 4 or offset + length > len(data):
            raise ValueError('Invalid TLV length')
        out.append((tag, data[offset + 4:offset + length]))
        offset += length
    return out


def extracts(text):
    events = {}
    for line in text.splitlines():
        if '[APDIAG]' not in line:
            continue
        match = re.search(r'pid=(\d+).*?event=(\d+).*? (identify\.(?:encode\.before|encode\.after|transport\.return)) session=\S+ (.*)', line)
        if not match:
            continue
        key = (match[1], match[2], match[3])
        event = events.setdefault(key, {'data': bytearray(), 'done': False})
        chunk = re.fullmatch(r'offset=(\d+) count=(\d+) hex=([0-9a-fA-F ]+)', match[4])
        end = re.fullmatch(r'end captured=(\d+) total=(\d+) truncated=(\d+)', match[4])
        if chunk:
            data = bytes.fromhex(chunk[3])
            if event['done'] or int(chunk[1]) != len(event['data']) or int(chunk[2]) != len(data):
                raise ValueError('Out-of-order, duplicate or invalid chunk')
            event['data'].extend(data)
        elif end:
            if event['done'] or int(end[3]) or int(end[1]) != int(end[2]) or int(end[1]) != len(event['data']):
                raise ValueError('Incomplete or duplicate Identify dump')
            event['done'] = True
    output = {}
    for (pid, event_id, stage), event in events.items():
        if not event['done']:
            raise ValueError('Missing complete Identify dump: ' + stage)
        data = bytes(event['data'])
        if len(data) < 6 or data[:2] != b'@@' or int.from_bytes(data[2:4], 'big') != len(data) or data[4:6] != b'\x1d\x01':
            raise ValueError('Invalid Identify frame header')
        if stage in output:
            raise ValueError('Multiple Identify exchanges; supply a single-exchange log')
        output[stage] = (pid, data)
    if set(output) != set(STAGES) or len({x[0] for x in output.values()}) != 1:
        raise ValueError('Need before/after/sent from one PID')
    return [output[stage][1] for stage in STAGES]


def describe(data):
    fields = tlvs(data[6:])
    result = {'bytes': len(data), 'tlvs': [{'id': f'0x{tag:04x}', 'bytes': len(value) + 4}
                                         for tag, value in fields], 'transports': [], 'messages': {}}
    for tag, value in fields:
        if tag in TRANSPORTS:
            children = tlvs(value)
            result['transports'].append({'kind': TRANSPORTS[tag],
                                         'child_ids': [f'0x{x:04x}' for x, _ in children]})
        if tag in (6, 7):
            if len(value) % 2:
                raise ValueError('Odd message ID list length')
            ids = [int.from_bytes(value[i:i + 2], 'big') for i in range(0, len(value), 2)]
            result['messages']['sent' if tag == 6 else 'received'] = {
                'ids': [f'0x{x:04x}' for x in ids],
                'wireless_subset': [f'0x{x:04x}' for x in ids if x in WIRELESS_IDS]}
    return result


def analyze(text):
    before, after, sent = extracts(text)
    original_fields = tlvs(before[6:])
    new_fields = tlvs(after[6:])
    prefix_preserved = new_fields[:len(original_fields)] == original_fields
    return {'before': describe(before), 'after': describe(after),
            'original_tlvs_preserved_as_prefix': prefix_preserved,
            'appended_ids': [f'0x{tag:04x}' for tag, _ in new_fields[len(original_fields):]] if prefix_preserved else None,
            'after_equals_transport': after == sent}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.log.read_text()), indent=2))
