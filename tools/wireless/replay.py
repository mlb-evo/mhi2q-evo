#!/usr/bin/env python3
"""Replay synthetic post-authentication wireless CSM events without networking.

JSONL replay supports open, authorize, receiver_ready, receiver_down, rx and
close. Only redacted message IDs/lengths are emitted. It never sends packets.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.wireless.control import (
    Control, Decoder, Endpoint, ProtocolError, ReceiverReady, frame, tlv,
)


def demo():
    yield {'event': 'open'}
    yield {'event': 'authorize', 'identified': True,
           'authenticated': True, 'subscribed': True}
    # No receiver: availability must not produce a fictitious endpoint.
    yield {'event': 'rx', 'hex': frame(0x4300, tlv(1, tlv(0, b'\1'))).hex()}
    yield {'event': 'receiver_ready', 'token': 'synthetic-receiver', 'endpoint': {
        'ssid': 'TEST-AP', 'passphrase': 'synthetic-only', 'channel': 36,
        'addresses': ['192.0.2.1'], 'port': 7000,
        'device_id': '02:00:00:00:00:01', 'public_key': 'synthetic-public-key',
        'source_version': 'offline-test'}}
    for wire in (frame(0x5702), frame(0x4300, tlv(1, tlv(0, b'\1'))),
                 frame(0x4e0d, tlv(0, b'\1')),
                 frame(0x4e0e, tlv(0, b'02:00:00:00:00:02\0'))):
        yield {'event': 'rx', 'hex': wire[:3].hex()}
        yield {'event': 'rx', 'hex': wire[3:].hex()}
    yield {'event': 'close'}


def events(path):
    with path.open() as stream:
        for index in range(4097):
            line = stream.readline(150001)
            if not line:
                return
            if index == 4096 or len(line) > 150000:
                raise ProtocolError('Replay exceeds limit')
            yield json.loads(line)


def replay(source):
    control = Control()
    decoder = Decoder()
    epoch = None
    generated = 0
    for index, event in enumerate(source):
        kind = event['event']
        output = []
        if kind == 'open':
            epoch = control.open()
            decoder = Decoder()
        elif kind == 'authorize':
            flags = {name: event[name] for name in
                     ('identified', 'authenticated', 'subscribed')}
            if any(type(value) is not bool for value in flags.values()):
                raise ProtocolError('Authorization flags must be booleans')
            control.authorize(epoch, **flags)
        elif kind == 'receiver_ready':
            control.set_receiver(ReceiverReady(event['token'], Endpoint(**event['endpoint'])))
        elif kind == 'receiver_down':
            control.set_receiver(None)
        elif kind == 'rx':
            for wire in decoder.feed(bytes.fromhex(event['hex'])):
                output.extend(control.receive(epoch, wire))
        elif kind == 'close':
            if decoder.buffer:
                raise ProtocolError('Control closed with a truncated CSM')
            control.close()
        else:
            raise ProtocolError('Unknown replay event')
        generated += len(output)
        yield {'step': index + 1, 'event': kind, 'epoch': control.epoch,
               'control_open': control.opened,
               'receiver_asserted_ready': control.receiver is not None,
               'generated': [item.summary() for item in output]}
    if decoder.buffer:
        raise ProtocolError('Replay ended with a truncated CSM')
    yield {'result': 'offline_replay_complete', 'generated_frames': generated,
           'sent_frames': 0, 'live_carplay_verified': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--demo', action='store_true')
    choice.add_argument('--trace', type=Path, help='private JSONL post-link events')
    args = parser.parse_args()
    try:
        for record in replay(demo() if args.demo else events(args.trace)):
            print(json.dumps(record))
    except (OSError, ValueError, KeyError, TypeError, OverflowError):
        # Do not echo input or JSON decoder errors: traces can contain credentials.
        parser.exit(1, 'Replay failed: invalid event, endpoint or CSM; input omitted.\n')


if __name__ == '__main__':
    main()
