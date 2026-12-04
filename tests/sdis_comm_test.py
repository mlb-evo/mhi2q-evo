#!/usr/bin/env python3
"""Independent literal vectors for reconstructed COMM framing; no network."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.sdis.comm import (FrameDecoder, call_method_message, create_stub_message,
                             decode_announce, decode_broker_ack, frame,
                             init_message, set_feature_message)


class CodecTest(unittest.TestCase):
    def test_literal_init_and_set(self):
        self.assertEqual(frame(init_message(0x123, 0x456)),
                         bytes.fromhex("00000006 000581230456"))
        self.assertEqual(frame(set_feature_message(0xA5)), bytes.fromhex("00000002 02a5"))
        self.assertEqual(decode_announce(bytes.fromhex("010064a50007")),
                         {"agent_id": 100, "feature": 0xA5, "epoch": 7})

    def test_all_stream_splits_and_coalescing(self):
        stream = bytes.fromhex("00000006 010064a50007 00000002 02a5")
        expected = [bytes.fromhex("010064a50007"), bytes.fromhex("02a5")]
        for split in range(len(stream) + 1):
            decoder = FrameDecoder()
            self.assertEqual(decoder.feed(stream[:split]) + decoder.feed(stream[split:]), expected)
            decoder.finish()
        decoder = FrameDecoder()
        output = []
        for byte in stream:
            output.extend(decoder.feed(bytes([byte])))
        self.assertEqual(output, expected)

    def test_bad_length_and_truncation(self):
        for header in ("00000000", "ffffffff", "00000021"):
            with self.assertRaises(ValueError):
                FrameDecoder(max_payload_bytes=32).feed(bytes.fromhex(header))
        decoder = FrameDecoder()
        decoder.feed(bytes.fromhex("00000006 010064"))
        with self.assertRaises(ValueError):
            decoder.finish()

    def test_literal_broker_ack(self):
        payload = bytes.fromhex("09 0064 00112233445566778899aabbccddeeff "
                                "01020304 ffeeddccbbaa99887766554433221100 0123 0456")
        self.assertEqual(decode_broker_ack(payload), {
            "broker_id": 100, "service_uuid": "00112233-4455-6677-8899-aabbccddeeff",
            "handle": 0x01020304, "interface_key": "ffeeddcc-bbaa-9988-7766-554433221100",
            "assigned_id": 0x123, "assigned_epoch": 0x456})
        with self.assertRaises(ValueError):
            decode_broker_ack(payload[:-1])
        with self.assertRaises(ValueError):
            decode_broker_ack(payload[:-4] + bytes.fromhex("81230456"))

    def test_literal_rpc(self):
        self.assertEqual(create_stub_message(0x123, 7,
            "00112233-4455-6677-8899-aabbccddeeff", 0x01020304),
            bytes.fromhex("03 0123 0007 00112233445566778899aabbccddeeff 01020304"))
        self.assertEqual(call_method_message(9, 3, bytes.fromhex("aabb")),
                         bytes.fromhex("06 0009 0003 aabb"))


if __name__ == "__main__":
    unittest.main()
