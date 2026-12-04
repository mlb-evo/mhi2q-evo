"""Independent literal vectors for the confirmed HMISync instance subset."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools.sdis.comm import frame
from tools.sdis.hmisync import (decode_instance_response, optional_string,
                                request_instance_message, media_notification_message)
from tools.sdis.hmisync import decode_media_callback


class HmiSyncTest(unittest.TestCase):
    def test_scalar_media_callbacks(self):
        self.assertEqual(decode_media_callback(27, bytes.fromhex("00000001ff")),
                         {"state": 1, "is_valid": True})
        self.assertEqual(decode_media_callback(37, bytes.fromhex("ffffffff00")),
                         {"possible": -1, "is_valid": False})
        self.assertEqual(decode_media_callback(35, bytes.fromhex("00000001")),
                         {"reason": 1})
        self.assertEqual(decode_media_callback(27, bytes.fromhex("1234567801")),
                         {"state": 0x12345678, "is_valid": True})

    def test_scalar_media_callback_errors(self):
        for method, literal in ((27, "00000001ff"), (35, "00000001"),
                                (37, "ffffffff00")):
            data = bytes.fromhex(literal)
            for end in range(len(data)):
                with self.assertRaises(ValueError):
                    decode_media_callback(method, data[:end])
            with self.assertRaises(ValueError):
                decode_media_callback(method, data + b"\x00")
        with self.assertRaises(ValueError):
            decode_media_callback(99, b"")

    def test_media_notification_literal(self):
        self.assertEqual(frame(media_notification_message(12)),
                         bytes.fromhex("0000000506000c000e"))

    def test_request_literal(self):
        self.assertEqual(frame(request_instance_message(12, "media", "DEV123")),
                         bytes.fromhex("0000001806000c0003"
                                       "000000056d65646961"
                                       "00000006444556313233"))

    def test_utf8_null_and_empty(self):
        self.assertEqual(optional_string(None), b"\xff")
        self.assertEqual(optional_string(""), bytes.fromhex("00000000"))
        self.assertEqual(optional_string("é"), bytes.fromhex("00000002c3a9"))
        self.assertEqual(frame(request_instance_message(12, None, "é")),
                         bytes.fromhex("0000000c06000c0003ff00000002c3a9"))
        with self.assertRaises(ValueError):
            optional_string("x" * 32768)

    def test_response_literal(self):
        arguments = bytes.fromhex("000000056d65646961"
                                  "00000006444556313233"
                                  "01020304ffffffff")
        self.assertEqual(decode_instance_response(arguments), {
            "asi_id": "media", "device_id": "DEV123",
            "instance_id": 0x01020304, "result_code": -1,
        })
        self.assertEqual(decode_instance_response(bytes.fromhex(
            "ffff0000000000000000")), {
            "asi_id": None, "device_id": None,
            "instance_id": 0, "result_code": 0,
        })

    def test_malformed_response(self):
        arguments = bytes.fromhex("000000056d65646961"
                                  "00000006444556313233"
                                  "01020304ffffffff")
        for end in range(len(arguments)):
            with self.assertRaises(ValueError):
                decode_instance_response(arguments[:end])
        for bad in (arguments + b"\x00", bytes.fromhex("0000ffff"),
                    bytes.fromhex("00010000"), bytes.fromhex("00000001ff")):
            with self.assertRaises(ValueError):
                decode_instance_response(bad)


if __name__ == "__main__":
    unittest.main()
