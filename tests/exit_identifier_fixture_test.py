"""C single-maneuver ExitView identifier port against saved native results,
never an HU connection.

exit-identifier-native.jsonl holds native emulation results of
libPathfinderApp 0x3FBC28 (records, model, both rule types and the encoder)
chosen to cover every observed result and identifier shape. The full
differential run is tools/firmware/compare_exit_junction.py.
"""
import json
from pathlib import Path
import subprocess
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.compare_exit_records import line

DUMP = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
FIXTURE = Path(__file__).resolve().parent / 'fixtures/exit-identifier-native.jsonl'


class ExitIdentifierFixtureTest(unittest.TestCase):
    def test_native_results(self):
        expected = [json.loads(text) for text in FIXTURE.read_text().splitlines()]
        self.assertGreater(len(expected), 20)
        self.assertTrue(any(e['general'] != e['reduced'] for e in expected))
        text = subprocess.run([str(DUMP)], input=''.join(line(e['input']) for e in expected), text=True,
                              capture_output=True, check=True).stdout
        actual = [json.loads(t) for t in text.splitlines()]
        self.assertEqual(len(actual), len(expected))
        for e, a in zip(expected, actual):
            with self.subTest(junction=e['input']):
                self.assertEqual((a['result'], a['general'], a['reduced']),
                                 (e['result'], e['general'], e['reduced']))


if __name__ == '__main__':
    unittest.main()
