"""C ExitView model port against saved native results, never an HU connection.

The fixture holds native emulation results of libPathfinderApp chosen to
cover every observed event, width, fork, link and result case; the full
differential run is tools/firmware/compare_exit_model.py.
"""
import json
from pathlib import Path
import subprocess
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.compare_exit_model import normalized

DUMP = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
FIXTURE = Path(__file__).resolve().parent / 'fixtures/exit-model-native.jsonl'


class ExitModelFixtureTest(unittest.TestCase):
    def test_native_results(self):
        expected = [json.loads(line) for line in FIXTURE.read_text().splitlines()]
        self.assertGreater(len(expected), 20)
        text = subprocess.run([str(DUMP)], input=''.join(e['identifier'] + '\n' for e in expected),
                              text=True, capture_output=True, check=True).stdout
        actual = [normalized(json.loads(line)) for line in text.splitlines()]
        self.assertEqual(len(actual), len(expected))
        for e, a in zip(expected, actual):
            with self.subTest(identifier=e['identifier']):
                self.assertEqual(a, e)


if __name__ == '__main__':
    unittest.main()
