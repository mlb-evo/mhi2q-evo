"""Independent MasterControl lock/block wire vectors, without UI policy."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools.sdis.comm import frame
from tools.sdis.master_control import (BlockState, LockState,
                                       decode_master_control_callback,
                                       master_control_notification_message)


class MasterControlTest(unittest.TestCase):
    def test_subscription_literal(self):
        self.assertEqual(frame(master_control_notification_message(12)),
                         bytes.fromhex("0000000506000c0005"))

    def test_lock_and_block_literals(self):
        self.assertEqual(decode_master_control_callback(11, bytes.fromhex("00000002ff")),
                         {"lock_state": 2, "is_valid": True})
        self.assertEqual(decode_master_control_callback(9, bytes.fromhex("0000000600")),
                         {"block_state": 6, "is_valid": False})
        self.assertEqual(int(LockState.LOCKED_ALLOW_CLIMATE), 2)
        self.assertEqual(int(BlockState.BLOCK_A2LS | BlockState.BLOCK_ENTERTAINMENT_SOURCES), 6)

    def test_unknown_values_are_preserved(self):
        self.assertEqual(decode_master_control_callback(11, bytes.fromhex("7fffffff01")),
                         {"lock_state": 0x7FFFFFFF, "is_valid": True})
        self.assertEqual(decode_master_control_callback(9, bytes.fromhex("80000040ff")),
                         {"block_state": -2147483584, "is_valid": True})

    def test_malformed_or_unsupported(self):
        for method in (9, 11):
            data = bytes.fromhex("00000001ff")
            for end in range(len(data)):
                with self.assertRaises(ValueError):
                    decode_master_control_callback(method, data[:end])
            with self.assertRaises(ValueError):
                decode_master_control_callback(method, data + b"\x00")
        with self.assertRaises(ValueError):
            decode_master_control_callback(4, b"")


if __name__ == "__main__":
    unittest.main()
