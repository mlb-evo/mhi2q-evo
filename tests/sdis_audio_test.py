"""Independent audio context and audibility wire vectors."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools.sdis.audio import audio_notification_message, decode_audio_callback
from tools.sdis.comm import frame


class AudioTest(unittest.TestCase):
    def test_subscription(self):
        self.assertEqual(frame(audio_notification_message(12)),
                         bytes.fromhex("0000000506000c0009"))

    def test_contexts_null_and_validity(self):
        self.assertEqual(decode_audio_callback(14, bytes.fromhex("000000000300000001ff")), {
            "context_state": {"audio_context": 3, "audio_state": 1}, "is_valid": True,
        })
        self.assertEqual(decode_audio_callback(15, bytes.fromhex("00000000020000000000")), {
            "context_state": {"audio_context": 2, "audio_state": 0}, "is_valid": False,
        })
        self.assertEqual(decode_audio_callback(14, bytes.fromhex("ffff")), {
            "context_state": None, "is_valid": True,
        })

    def test_audible_and_unknown(self):
        self.assertEqual(decode_audio_callback(24, bytes.fromhex("00000020ff")),
                         {"audible_state": 32, "is_valid": True})
        self.assertEqual(decode_audio_callback(24, bytes.fromhex("ffffffff01")),
                         {"audible_state": -1, "is_valid": True})

    def test_malformed(self):
        for method, literal in ((14, "000000000300000001ff"),
                                (15, "ffff"), (24, "00000020ff")):
            data = bytes.fromhex(literal)
            for end in range(len(data)):
                with self.assertRaises(ValueError):
                    decode_audio_callback(method, data[:end])
            with self.assertRaises(ValueError):
                decode_audio_callback(method, data + b"\x00")
        with self.assertRaises(ValueError):
            decode_audio_callback(7, bytes.fromhex("00000000"))


if __name__ == "__main__":
    unittest.main()
