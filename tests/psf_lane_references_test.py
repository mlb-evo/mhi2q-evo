"""Saved native target vectors and ordinary/packed node-table boundaries."""
from collections import Counter
import json
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_psf_lane_references import (
    PATHFINDER_SHA256, LANE_BASIC_SHA256, SavedELF, NodeReferences,
    metadata, header, connectivity, native_connectivity,
)

ROOT = Path(__file__).resolve().parents[1]
BASIC = ROOT / 'local_logs/map-database-inspection/BalticStates/BalticStates_Basic.psf'
LIBRARY = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/libPathfinderApp.so'


class PsfLaneReferencesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        raw = BASIC.read_bytes()
        cls.properties, cls.schema, _ = metadata(header(raw))
        cls.references = NodeReferences(raw, cls.properties)
        cls.elf = SavedELF(LIBRARY, PATHFINDER_SHA256)
        cls.connections = json.loads((ROOT / 'tests/fixtures/psf-lane-connections.json').read_text())
        cls.targets = json.loads((ROOT / 'tests/fixtures/psf-lane-targets.json').read_text())

    def test_literal_resolved_native_objects(self):
        self.assertEqual(self.targets['pathfinder_sha256'], PATHFINDER_SHA256)
        self.assertEqual(self.targets['basic_sha256'], LANE_BASIC_SHA256)
        for case in self.targets['cases']:
            record = self.connections['cases'][case['connection_case']]
            nodes = self.references.endpoints(record['cluster_id'], record['edge_index'])
            self.assertEqual(nodes, case['node_ids'])
            context = dict(header_config=self.references.header_config, node_ids=nodes,
                           attributes=self.references.attributes)
            wire = bytes.fromhex(record['raw_hex'])
            native = native_connectivity(self.elf, wire, self.schema, context)
            self.assertEqual(native, case['native'])
            self.assertEqual(native.pop('missing_implicit_cache'), 0)
            self.assertEqual(self.references.resolve(connectivity(wire, self.schema), nodes), native)
            for row in native['rows']:
                for word in row['reference_words']:
                    self.assertTrue(self.references.check_edge(word))
        self.assertEqual(self.targets['cases'][0]['native']['rows'][2]['reference_words'], [0x90BD42])
        self.assertEqual(self.targets['cases'][1]['native']['rows'][0]['reference_words'], [0x60932259])

    def node_fixture(self, packed):
        # Literal synthetic five-node block. Node 4 has two local edges and
        # one foreign edge; packed index 1 additionally exercises its delta.
        data = bytearray(192)
        struct.pack_into('<H', data, 0, 0x8000 if packed else 0)
        data[4] = 5
        if packed:
            struct.pack_into('<HH', data, 15, 50, 90)
            data[143] = 10  # 15 + index 1 + bank 127 - floor(1 / 4).
            struct.pack_into('<H', data, 15, 50)
            data[50:58] = bytes.fromhex('2100303159229360')
            data[60:68] = bytes.fromhex('2100303159229360')
        else:
            struct.pack_into('<5H', data, 15, 50, 60, 70, 80, 90)
        data[90:98] = bytes.fromhex('2100303159229360')
        refs = NodeReferences.__new__(NodeReferences)
        refs.attributes = lambda cluster: bytes(data)
        refs.properties = {99: (2, 15), 103: (2, 2)}
        refs.kinds = Counter()
        return refs, bytes(data)

    def test_ordinary_and_packed_native_lookup(self):
        wire = bytes.fromhex('830b000100020001000100')
        header_config = bytearray(0x48)
        struct.pack_into('<H', header_config, 0, 15)
        struct.pack_into('<H', header_config, 14, 2)
        for packed in (False, True):
            refs, data = self.node_fixture(packed)
            node = 0x90BD04
            self.assertEqual([refs.target(node, n) for n in range(3)],
                             [0x90BD30, 0x90BD31, 0x60932259])
            if packed:
                self.assertEqual(refs.target(0x90BD01, 0), 0x90BD30)
            context = dict(header_config=header_config, node_ids=[node, node],
                           attributes=lambda cluster: data)
            actual = native_connectivity(self.elf, wire, self.schema, context)
            self.assertEqual(actual['rows'][0]['reference_words'], [0x90BD30])
            self.assertEqual(actual['missing_implicit_cache'], 0)
            foreign = native_connectivity(self.elf, bytes.fromhex('830b000100020001002100'),
                                          self.schema, context)
            self.assertEqual(foreign['rows'][0]['reference_words'], [0x60932259])
            if packed:
                context['node_ids'] = [0x90BD01, 0x90BD01]
                delta = native_connectivity(self.elf, wire, self.schema, context)
                self.assertEqual(delta['rows'][0]['reference_words'], [0x90BD30])

    def test_node_and_selector_bounds(self):
        for packed in (False, True):
            refs, _ = self.node_fixture(packed)
            for selector in (-1, 3, 255):
                with self.assertRaises(ValueError):
                    refs.target(0x90BD04, selector)
            with self.assertRaises(ValueError):
                refs.target(0x90BD05, 0)
        self.assertFalse(self.references.check_edge(0x00FFFFFF))


if __name__ == '__main__':
    unittest.main()
