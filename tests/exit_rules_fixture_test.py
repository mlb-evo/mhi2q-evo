"""C ExitView validity-rule port against saved native results, never an HU connection.

exit-rules-native.jsonl holds native emulation results of libPathfinderApp
0xA2A278 and the identifier encoder 0xA258D0, chosen to cover every
observed rule effect; exit-rules-table.jsonl
is the rule table read from the saved validityrules.xml. The full
differential run is tools/firmware/compare_exit_rules.py.
"""
import json
from pathlib import Path
import subprocess
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.compare_exit_rules import normalized

DUMP = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else None
FIXTURES = Path(__file__).resolve().parent / 'fixtures'


def dump(lines):
    text = subprocess.run([str(DUMP)], input=''.join(line + '\n' for line in lines), text=True,
                          capture_output=True, check=True).stdout
    return [json.loads(line) for line in text.splitlines()]


class ExitRulesFixtureTest(unittest.TestCase):
    def test_table_matches_saved_xml(self):
        expected = [json.loads(line) for line in (FIXTURES / 'exit-rules-table.jsonl').read_text().splitlines()]
        self.assertEqual(dump(['table']), expected)

    def test_native_results(self):
        expected = [json.loads(line) for line in (FIXTURES / 'exit-rules-native.jsonl').read_text().splitlines()]
        self.assertGreater(len(expected), 20)
        self.assertTrue(any(s['result'] == 11 for e in expected for s in e['stages']))
        actual = [normalized(r) for r in dump(['%s %s' % (','.join(map(str, e['rule_types'])), e['identifier'])
                                               for e in expected])]
        self.assertEqual(len(actual), len(expected))
        for e, a in zip(expected, actual):
            with self.subTest(identifier=e['identifier'], rule_types=e['rule_types']):
                self.assertEqual(a, e)


if __name__ == '__main__':
    unittest.main()
