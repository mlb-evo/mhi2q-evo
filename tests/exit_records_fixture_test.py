"""C ExitView record builder against saved native results, never an HU connection.

The fixture holds native emulation results of libPathfinderApp 0x3FAFB8 for
synthetic junctions covering its three paths and every observed record kind
and flag; the full differential run is tools/firmware/compare_exit_records.py.
"""
import json
from pathlib import Path
import subprocess
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.compare_exit_records import line, path

DUMP = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
FIXTURE = Path(__file__).resolve().parent / 'fixtures/exit-records-native.jsonl'


class ExitRecordsFixtureTest(unittest.TestCase):
    def test_native_results(self):
        expected = [json.loads(text) for text in FIXTURE.read_text().splitlines()]
        self.assertEqual({path(e) for e in expected}, {'connected', 'special', 'split'})
        text = subprocess.run([str(DUMP)], input=''.join(line(e['input']) for e in expected),
                              text=True, capture_output=True, check=True).stdout
        actual = [json.loads(t) for t in text.splitlines()]
        self.assertEqual(len(actual), len(expected))
        for e, a in zip(expected, actual):
            with self.subTest(junction=e['input']):
                self.assertEqual((a['result'], a['records']), (e['result'], e['records']))


if __name__ == '__main__':
    unittest.main()
