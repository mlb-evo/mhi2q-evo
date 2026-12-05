"""Literal map-lane records, bounds and independent saved native comparisons."""
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_psf_lanes import (
    PATHFINDER_SHA256, LANE_BASIC_SHA256, SavedELF, metadata, native_schema,
    connectivity, native_connectivity, base_number, number_override,
    native_number_override, header, digest,
)

from tools.firmware.inspect_p5092_psf_roads import (
    road_indices, decompress, EDGE_COUNT_OFFSET, NODE_INDEX_BITS, NODE_INDEX_MASK,
)

ROOT = Path(__file__).resolve().parents[1]
LIBRARY = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so'
BASIC = ROOT / 'local_logs/map-database-inspection/BalticStates/BalticStates_Basic.psf'
FIXTURE = ROOT / 'tests/fixtures/psf-lane-connections.json'


class PsfLanesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = json.loads(FIXTURE.read_text())
        cls.schema = bytes.fromhex(cls.fixture['schema_hex'])
        cls.elf = SavedELF(LIBRARY, PATHFINDER_SHA256)

    def test_literal_native_connection_objects(self):
        self.assertEqual(self.fixture['pathfinder_sha256'], PATHFINDER_SHA256)
        self.assertEqual(self.fixture['basic_sha256'], LANE_BASIC_SHA256)
        for case in self.fixture['cases']:
            with self.subTest(edge=case['edge_index'], subedge=case['subedge_index']):
                raw = bytes.fromhex(case['raw_hex'])
                actual = native_connectivity(self.elf, raw, self.schema)
                self.assertEqual(actual, case['native'])
                host = connectivity(raw, self.schema)
                for row in host['rows']:
                    row.pop('implicit_selector')
                actual.pop('missing_implicit_cache')
                self.assertEqual(host, actual)

    def test_explicit_references_and_unresolved_selectors(self):
        case = self.fixture['cases'][0]
        decoded = connectivity(bytes.fromhex(case['raw_hex']), self.schema)
        self.assertEqual(decoded['rows'][0]['reference_words'], [0x609323AB, 0x0090BD3F])
        self.assertEqual(decoded['rows'][1]['reference_words'], [0x609323AB, 0x60932259])
        self.assertIsNone(decoded['rows'][0]['implicit_selector'])
        self.assertEqual(decoded['rows'][2]['implicit_selector'], 1)
        self.assertEqual(decoded['rows'][2]['reference_words'], [])

    def test_literal_references_identify_real_graph_edges(self):
        raw = BASIC.read_bytes()
        self.assertEqual(digest(raw), LANE_BASIC_SHA256)
        index = {entry['cluster_id']: entry for group in road_indices(raw)
                 for entry in group['entries']}
        references = {word for case in self.fixture['cases']
                      for row in case['native']['rows'] for word in row['reference_words']}
        self.assertEqual(len(references), 13)
        for word in references:
            cluster = word >> NODE_INDEX_BITS
            self.assertIn(cluster, index)
            count = decompress(raw, *index[cluster]['geometry'])[EDGE_COUNT_OFFSET]
            self.assertLess(word & NODE_INDEX_MASK, count)

    def test_unknown_and_zero_are_distinct(self):
        for value in range(256):
            self.assertEqual(base_number(value), None if value % 8 == 7 else value % 8)
        self.assertEqual(number_override(bytes.fromhex('8d0201')), [2, 1])
        self.assertEqual(number_override(bytes.fromhex('0d00ff')), [0, None])
        for raw in ('8d0201', '0d00ff', '0d0700'):
            wire = bytes.fromhex(raw)
            self.assertEqual(native_number_override(self.elf, wire, 1, [[1, 255, 3], [3, 255, 1]]),
                             [[1, wire[1], 3], [3, wire[2], 1]])

    def test_invalid_connections_fail_closed(self):
        valid = bytes.fromhex(self.fixture['cases'][0]['raw_hex'])
        for size in range(len(valid)):
            with self.assertRaises(ValueError):
                connectivity(valid[:size], self.schema)
        malformed = bytearray(valid)
        malformed[9:11] = bytes([4, 2])  # Decreasing cumulative ranges.
        with self.assertRaises(ValueError):
            connectivity(malformed, self.schema)
        malformed = bytearray(valid)
        malformed[-6] = 0xF2  # Explicit range selector 15, with only two ranges.
        with self.assertRaises(ValueError):
            connectivity(malformed, self.schema)
        with self.assertRaises(ValueError):
            connectivity(valid + b'\0', self.schema)
        with self.assertRaises(ValueError):
            number_override(bytes.fromhex('8d02'))

    def test_map_metadata_sizes_are_native_assignments(self):
        raw = BASIC.read_bytes()
        self.assertEqual(digest(raw), LANE_BASIC_SHA256)
        properties, schema, end = metadata(header(raw))
        self.assertEqual(schema[:0x1A], self.schema)
        self.assertEqual({k: properties[k] for k in (189, 212, 333, 334, 336, 337, 364)},
                         {189: (1, 5), 212: (1, 3), 333: (1, 1), 334: (1, 2),
                          336: (1, 2), 337: (1, 4), 364: (1, 6)})
        self.assertEqual(native_schema(self.elf, properties, schema), 22)
        with self.assertRaises(ValueError):
            metadata(header(raw)[:end - 1])


if __name__ == '__main__':
    unittest.main()
