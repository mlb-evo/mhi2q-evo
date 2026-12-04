#!/usr/bin/env python3
"""Host-only protocol and lifecycle regressions, with synthetic credentials."""
import dataclasses
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.wireless.control import (
    Control, Decoder, Endpoint, ProtocolError, ReceiverReady, decode, frame,
    parameters, tlv,
)
from tools.wireless.replay import demo, replay


def endpoint():
    return Endpoint('LIVI', 'secret123', 36, ('192.0.2.1',), 7000,
                    '02:00:00:00:00:01', 'test-public-key', 'test-version')


def available(value=1):
    return frame(0x4300, tlv(1, tlv(0, bytes([value]))))


class WirelessControlTest(unittest.TestCase):
    def setUp(self):
        self.control = Control()
        self.epoch = self.control.open()
        self.control.set_receiver(ReceiverReady('receiver-1', endpoint()))
        self.authorize()

    def authorize(self, authenticated=True):
        self.control.authorize(self.epoch, identified=True,
                               authenticated=authenticated, subscribed=True)

    def receive(self, wire):
        return self.control.receive(self.epoch, wire)

    def test_usb_identifier_preserved_and_epoch_conflicts_rejected(self):
        self.receive(frame(0x4e0e, tlv(1, b'A-bC012\0')))
        self.receive(frame(0x4e0e, tlv(0, b'02:00:00:00:00:02\0')))
        self.assertEqual(self.control.identifiers[1], 'A-bC012')
        before = dict(self.control.identifiers)
        with self.assertRaises(ProtocolError):
            self.receive(frame(0x4e0e, tlv(1, b'A-bC013\0')))
        self.assertEqual(self.control.identifiers, before)

    def test_reference_wifi_vector(self):
        # xcertplay golden vector with security changed from WPA3=3 to WPA2=2.
        self.assertEqual(endpoint().wifi_frame().hex(),
            '404000275703000900014c49564900000e000273656372657431323300'
            '00050003020005000424')

    def test_start_session_fields_and_port_width(self):
        mid, body = decode(endpoint().start_frame())
        self.assertEqual(mid, 0x4301)
        top = parameters(body)
        self.assertEqual(top[2], bytes.fromhex('00001b58'))  # u32 port, not u16
        self.assertEqual(top[3], b'02:00:00:00:00:01\0')
        group = parameters(top[1])
        self.assertEqual(group, {0: b'LIVI\0', 1: b'secret123\0',
                               2: b'$', 3: b'192.0.2.1\0', 4: b'\2'})
        self.assertNotIn(0, top)  # no wired transport group

    def test_every_fragment_boundary_and_coalescing(self):
        wire = endpoint().start_frame()
        for cut in range(len(wire) + 1):
            decoder = Decoder()
            got = decoder.feed(wire[:cut]) + decoder.feed(wire[cut:])
            self.assertEqual(got, [wire])
        self.assertEqual(Decoder().feed(wire * 3), [wire] * 3)

    def test_bad_wire_fails_closed(self):
        for wire in (b'@@\0\5xx', b'xx\0\6xx'):
            decoder = Decoder()
            with self.assertRaises(ProtocolError):
                decoder.feed(wire)
            with self.assertRaises(ProtocolError):
                decoder.feed(frame(0x5702))
        for body in (b'\0', b'\0\3\0\1', b'\0\7\0\1x',
                     tlv(0, b'\1') * 2):
            with self.assertRaises(ProtocolError):
                parameters(body)

    def test_authentication_and_receiver_gates(self):
        self.authorize(False)
        self.assertEqual(self.receive(frame(0xaa05)), [])
        self.assertEqual(self.receive(frame(0x5702)), [])
        self.authorize()
        self.control.set_receiver(None)
        self.assertEqual(self.receive(available()), [])
        self.assertEqual(self.control.starts, 0)
        self.control.set_receiver(ReceiverReady('receiver-2', endpoint()))
        self.assertEqual(len(self.receive(available())), 1)

    def test_negative_availability_and_start_limit(self):
        self.assertEqual(self.receive(available(0)), [])
        self.assertEqual(self.receive(frame(0x4300)), [])
        with self.assertRaises(ProtocolError):
            self.receive(available(2))
        self.assertEqual(len(self.receive(available())), 1)
        self.assertEqual(self.receive(available()), [])

    def test_transport_notification_and_bounded_responses(self):
        for _ in range(5):
            self.assertEqual(len(self.receive(frame(0x5702))), 1)
        self.assertEqual(self.receive(frame(0x5702)), [])
        notify = frame(0x4e0e, tlv(0, b'02:00:00:00:00:02\0'))
        for _ in range(2):
            self.assertEqual(len(self.receive(notify)), 1)
        self.assertEqual(self.receive(notify), [])
        self.assertEqual(self.receive(frame(0x5702)), [])
        self.assertTrue(self.control.transport_seen)

    def test_malformed_notification_does_not_change_state(self):
        for body in (b'', tlv(0, b'no-terminator'), tlv(1, b'\0')):
            with self.assertRaises(ProtocolError):
                self.receive(frame(0x4e0e, body))
            self.assertFalse(self.control.transport_seen)
            self.assertEqual(self.control.identifiers, {})

    def test_stale_output_cannot_revive_after_receiver_or_auth_reset(self):
        output = self.receive(frame(0x5702))[0]
        self.assertTrue(self.control.can_send(output))
        receiver = self.control.receiver
        self.control.set_receiver(None)
        self.control.set_receiver(receiver)
        self.assertFalse(self.control.can_send(output))
        output = self.receive(frame(0x5702))[0]
        self.authorize(False)
        self.authorize()
        self.assertFalse(self.control.can_send(output))

    def test_bluetooth_close_preserves_receiver_but_invalidates_epoch(self):
        output = self.receive(available())[0]
        receiver = self.control.receiver
        self.control.close()
        self.assertIs(self.control.receiver, receiver)
        self.assertFalse(self.control.can_send(output))
        old_epoch = self.epoch
        self.epoch = self.control.open()
        self.authorize()
        self.assertFalse(self.control.can_send(output))
        with self.assertRaises(ProtocolError):
            self.control.receive(old_epoch, frame(0x5702))
        self.assertEqual(len(self.receive(available())), 1)

    def test_unavailable_invalidates_pending_start(self):
        output = self.receive(available())[0]
        self.receive(frame(0x4e0d, tlv(0, b'\0')))
        self.receive(frame(0x4e0d, tlv(0, b'\1')))
        self.assertFalse(self.control.can_send(output))

    def test_endpoint_validation_and_redaction(self):
        original = endpoint()
        for changes in ({'addresses': ('0.0.0.0',)}, {'port': 0},
                        {'ssid': 'x\0y'}, {'channel': 256}):
            with self.assertRaises(ProtocolError):
                dataclasses.replace(original, **changes)
        changed = dataclasses.replace(original, port=7001)
        with self.assertRaises(ProtocolError):
            self.control.set_receiver(ReceiverReady('receiver-1', changed))
        output = self.receive(frame(0x5702))[0]
        for text in (repr(original), repr(self.control.receiver),
                     repr(output), str(output.summary())):
            self.assertNotIn('secret123', text)
            self.assertNotIn('LIVI', text)

    def test_demo_exchange_and_truncated_replay(self):
        result = list(replay(demo()))
        self.assertEqual(result[2]['generated'], [])
        generated = [item['id'] for row in result for item in row.get('generated', [])]
        self.assertEqual(generated, ['5703', '4301', '5703'])
        self.assertEqual(result[-1]['sent_frames'], 0)
        self.assertFalse(result[-1]['live_carplay_verified'])
        self.assertTrue(result[-2]['receiver_asserted_ready'])
        with self.assertRaises(ProtocolError):
            list(replay([{'event': 'open'}, {'event': 'rx', 'hex': '404000'}]))

    def test_identification_end_invalidates_pending_output(self):
        output = self.receive(frame(0x5702))[0]
        self.receive(frame(0x1d03))
        self.assertFalse(self.control.can_send(output))
        with self.assertRaises(ProtocolError):
            self.receive(frame(0x5702))


if __name__ == '__main__':
    unittest.main()
