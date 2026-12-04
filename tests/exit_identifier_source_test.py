"""Saved native identifier/source regression, never an HU connection."""
import json
from pathlib import Path
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.emulate_p5092_exit_identifier import (
    PATHFINDER_SHA256, SavedELF, corpus, run, source_evidence, lane_number_probe,
)
ROOT = Path(__file__).resolve().parents[1]
LIBRARY = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so'
HUD = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/HUD/exitview_id_map.txt.gz'


class ExitIdentifierSourceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = SavedELF(LIBRARY, PATHFINDER_SHA256)

    def test_native_prepared_vectors(self):
        vectors = json.loads((ROOT / 'tests/fixtures/exit-identifier-prepared.json').read_text())
        self.assertEqual(vectors['library_sha256'], PATHFINDER_SHA256)
        for vector in vectors['cases']:
            with self.subTest(identifier=vector['native']['identifier']):
                self.assertEqual(run(self.elf, vector['native']['identifier']), vector['native'])

    def test_actual_hud_pattern_inventory(self):
        patterns = corpus(HUD)
        self.assertEqual(len(patterns), 2880)
        self.assertEqual({number for _, number in patterns}, set(range(1, 2881)))
        self.assertIn(('80-0801-0811-1700', 25), patterns)

    def test_static_source_call_edges(self):
        edges = source_evidence(self.elf)
        self.assertIn(dict(site='0x3fcbc0', target='0x3fa040', role='image-info type 8 publication'), edges)
        self.assertIn(dict(site='0x136ab40', target='0x136a468', role='prepared lane rows'), edges)

    def test_missing_lane_number_is_unknown(self):
        self.assertEqual(lane_number_probe(self.elf, False, False, False), 255)
        self.assertEqual(lane_number_probe(self.elf, True, False, False), 255)
        self.assertEqual(lane_number_probe(self.elf, True, True, True), 2)
        self.assertEqual(lane_number_probe(self.elf, True, True, False), 4)


if __name__ == '__main__':
    unittest.main()
