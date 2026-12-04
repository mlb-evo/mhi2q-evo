#!/usr/bin/env python3
"""Broker optional IDL and reverse-registration tests, with literal inputs."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.sdis.broker import (InstanceID, Reader, decode_agent_updates,
                               decode_service_updates, optional_instance,
                               read_instance, service_request_payload)
from tools.sdis.comm import call_method_message, create_stub_message, frame
from tools.sdis.hmisync import pause_message
from tools.sdis.registration import BrokerLink


IDENTITY = InstanceID("00112233-4455-6677-8899-aabbccddeeff", 0x01020304,
                      "ffeeddcc-bbaa-9988-7766-554433221100")
INSTANCE_LITERAL = bytes.fromhex("00 00 00 00000010 00112233445566778899aabbccddeeff "
                                 "01020304 00 00 00000010 ffeeddccbbaa99887766554433221100")
UPDATE_LITERAL = bytes.fromhex("00 00000001 00 00000000 00000000") + INSTANCE_LITERAL + bytes.fromhex("00c8")


class BrokerTest(unittest.TestCase):
    def test_optional_instance_and_requests(self):
        self.assertEqual(optional_instance(IDENTITY), INSTANCE_LITERAL)
        reader = Reader(INSTANCE_LITERAL)
        self.assertEqual(read_instance(reader), IDENTITY)
        reader.finish()
        self.assertEqual(optional_instance(None), b"\xff")
        self.assertEqual(frame(call_method_message(9, 1, service_request_payload(IDENTITY, 0x123))),
            bytes.fromhex("00000038 06 0009 0001") + INSTANCE_LITERAL + bytes.fromhex("0123"))

    def test_callback_literals(self):
        self.assertEqual(decode_service_updates(UPDATE_LITERAL), [{"action": 0, "reason": 0,
            "instance": IDENTITY, "home_agent_id": 200}])
        self.assertEqual(decode_agent_updates(bytes.fromhex("00 00000001 00 0123 0456")),
                         [{"agent_id": 0x123, "agent_epoch": 0x456}])
        self.assertIsNone(decode_service_updates(b"\xff"))
        self.assertEqual(decode_service_updates(bytes.fromhex("00 00000001 ff")), [None])
        self.assertEqual(decode_service_updates(bytes.fromhex("00 00000000")), [])

    def test_truncation_bad_counts_uuid_and_trailing_data(self):
        for length in range(len(UPDATE_LITERAL)):
            with self.assertRaises(ValueError):
                decode_service_updates(UPDATE_LITERAL[:length])
        for bad in (bytes.fromhex("00 ffffffff"), bytes.fromhex("00 7fffffff"), UPDATE_LITERAL + b"\x00"):
            with self.assertRaises(ValueError):
                decode_service_updates(bad)
        bad_uuid = INSTANCE_LITERAL[:3] + bytes.fromhex("0000000f") + INSTANCE_LITERAL[7:]
        with self.assertRaises(ValueError):
            read_instance(Reader(bad_uuid))

    def test_reverse_link_required_before_lookup(self):
        link = BrokerLink(0x123, 100, 7, 11)
        link.begin()
        self.assertFalse(link.operational)
        self.assertEqual(link.accept(bytes.fromhex("04 0007 0009"))[0], bytes.fromhex("07 0009"))
        self.assertFalse(link.operational)
        with self.assertRaises(ValueError):
            link.lookup(IDENTITY)
        request = bytes.fromhex("03 0064 0008 78a07e56255a43098bdeb1e1c73bc71c 00000123")
        self.assertEqual(link.accept(request), [bytes.fromhex("04 0008 000b")])
        self.assertFalse(link.operational)
        link.accept(bytes.fromhex("07 000b"))
        self.assertTrue(link.operational)
        self.assertEqual(link.lookup(IDENTITY), bytes.fromhex("06 0009 0001") +
                         INSTANCE_LITERAL + bytes.fromhex("0123"))
        link.accept(bytes.fromhex("06 000b 0002") + UPDATE_LITERAL)
        self.assertEqual(link.services[IDENTITY], 200)

    def test_reject_wrong_callback_without_state_change(self):
        link = BrokerLink(0x123, 100, 7, 11)
        link.begin()
        link.accept(bytes.fromhex("04 0007 0009"))
        for agent, handle in ((101, 0x123), (100, 0x124)):
            request = create_stub_message(agent, 8, "78a07e56-255a-4309-8bde-b1e1c73bc71c", handle)
            with self.assertRaises(ValueError):
                link.accept(request)
            self.assertFalse(link.callback_created)

    def test_media_pause_uses_connected_stub(self):
        self.assertEqual(frame(pause_message(12)), bytes.fromhex("00000005 06 000c 0006"))


if __name__ == "__main__":
    unittest.main()
