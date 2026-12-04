"""Literal RR wire vectors and bounded request/reply lifecycle checks."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools.sdis.broker import InstanceID
from tools.sdis.comm import (create_rrstub_message, decode_create_rrstub,
                             decode_rrstub_created, frame, rrstub_created_message)
from tools.sdis.request_reply import RequestReplyLink


REQUEST_UUID = "00112233-4455-6677-8899-aabbccddeeff"
REPLY_UUID = "ffeeddcc-bbaa-9988-7766-554433221100"
CREATE_LITERAL = bytes.fromhex("0c01230007"
                               "00112233445566778899aabbccddeeff01020304"
                               "ffeeddccbbaa9988776655443322110005060708"
                               "000b")


def new_link():
    return RequestReplyLink(0x123, 7, 11,
                            InstanceID(REQUEST_UUID, 0x01020304, None),
                            InstanceID(REPLY_UUID, 0x05060708, None))


class RequestReplyTest(unittest.TestCase):
    def test_wire_literals(self):
        self.assertEqual(create_rrstub_message(0x123, 7, 11, REQUEST_UUID,
                         0x01020304, REPLY_UUID, 0x05060708), CREATE_LITERAL)
        self.assertEqual(frame(CREATE_LITERAL), bytes.fromhex("0000002f") + CREATE_LITERAL)
        self.assertEqual(decode_create_rrstub(CREATE_LITERAL), {
            "agent_id": 0x123, "proxy_id": 7, "service_uuid": REQUEST_UUID,
            "handle": 0x01020304, "reply_uuid": REPLY_UUID,
            "reply_handle": 0x05060708, "reply_stub_id": 11,
        })
        self.assertEqual(frame(rrstub_created_message(7, 9, 8)),
                         bytes.fromhex("000000070d000700090008"))
        self.assertEqual(decode_rrstub_created(bytes.fromhex("0d000700090008")),
                         {"proxy_id": 7, "request_stub_id": 9, "reply_proxy_id": 8})

    def test_malformed_envelopes(self):
        for decoder, literal in ((decode_create_rrstub, CREATE_LITERAL),
                                 (decode_rrstub_created, bytes.fromhex("0d000700090008"))):
            for end in range(len(literal)):
                with self.assertRaises(ValueError):
                    decoder(literal[:end])
            for bad in (literal + b"\x00", b"\xff" + literal[1:]):
                with self.assertRaises(ValueError):
                    decoder(bad)

    def test_pair_binding_before_calls_and_replies(self):
        link = new_link()
        self.assertEqual(link.begin(), CREATE_LITERAL)
        self.assertFalse(link.operational)
        with self.assertRaises(ValueError):
            link.call(3, b"\xff\xff")
        with self.assertRaises(ValueError):
            link.accept(bytes.fromhex("06000b0004ffff0000000000000000"))
        self.assertEqual(link.accept(bytes.fromhex("0d000700090008")),
                         [bytes.fromhex("070009")])
        self.assertTrue(link.operational)
        self.assertEqual(link.reply_proxy_id, 8)
        self.assertEqual(link.call(3, b"\xff\xff"), bytes.fromhex("0600090003ffff"))
        arguments = bytes.fromhex("ffff0000000000000000")
        link.accept(bytes.fromhex("06000b0004") + arguments)
        self.assertEqual(link.replies, [(4, arguments)])

    def test_wrong_proxy_duplicate_and_reply_target(self):
        link = new_link()
        link.begin()
        with self.assertRaises(ValueError):
            link.accept(bytes.fromhex("0d000600090008"))
        for bad in ("0d0007ffff0008", "0d00070009ffff"):
            with self.assertRaises(ValueError):
                link.accept(bytes.fromhex(bad))
        self.assertFalse(link.operational)
        link.accept(bytes.fromhex("0d000700090008"))
        with self.assertRaises(ValueError):
            link.accept(bytes.fromhex("0d0007000a0008"))
        with self.assertRaises(ValueError):
            link.accept(bytes.fromhex("06000c0004"))
        self.assertEqual(link.request_stub_id, 9)
        self.assertEqual(link.replies, [])


if __name__ == "__main__":
    unittest.main()
