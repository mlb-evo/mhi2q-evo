#!/usr/bin/env python3
"""Literal projection, packed-offset, page-chain and exact area-query fixtures."""

from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_psf_roads import road_indices, subrecords
from tools.firmware.p5092_psf_coordinates import geographic_to_psf, rounded_integer
from tools.firmware.query_p5092_psf_area import segment_intersects

# Independent native literal values, not values obtained through the adapter.
CONSTANTS = {'longitude_scale': 111194.92664492001,
             'quarter_pi': 0.78539816339745,
             'half_degree_radians': 0.00872664625997, 'radius': 6371000.0}


def index_fixture():
    data = bytearray(4096)
    struct.pack_into('<I', data, 6, 242)
    # Two linked pages in group 0, then their two-row bounds directory;
    # one terminal group-7 page follows it at byte 374.
    for offset, next_page, previous, cluster_id in ((242, 286, 0, 1),
                                                    (286, 0, 242, 2),
                                                    (374, 0, 0, 0xe00001)):
        struct.pack_into('<III', data, offset, next_page, previous, 1)
        row = offset + 12
        struct.pack_into('<4i', data, row, 0, 10, 10, 0)
        data[row + 16:row + 20] = cluster_id.to_bytes(3, 'little') + b'\x03'
        struct.pack_into('<IH', data, row + 20, 1000, 14)
        struct.pack_into('<IH', data, row + 26, 2000, 14)
    struct.pack_into('<I', data, 330, 2)
    struct.pack_into('<4iI', data, 334, 0, 10, 10, 0, 242)
    struct.pack_into('<4iI', data, 354, 0, 10, 10, 0, 286)
    return data


class PsfGpsTest(unittest.TestCase):
    def test_native_projection_literal(self):
        self.assertEqual(geographic_to_psf(24.1, 56.95, CONSTANTS), [2679798, 7741234])
        self.assertEqual(geographic_to_psf(-24.1, -56.95, CONSTANTS), [-2679798, -7741234])
        self.assertEqual(geographic_to_psf(0, 0, CONSTANTS), [0, 0])

    def test_half_rounding(self):
        self.assertEqual([rounded_integer(v) for v in (-2.5, -0.5, 0, 0.5, 2.5)], [-3, -1, 0, 1, 3])

    def test_projection_domain(self):
        for longitude, latitude in ((181, 0), (0, 90), (0, -90), (float('nan'), 50), (20, float('inf'))):
            with self.assertRaises(ValueError):
                geographic_to_psf(longitude, latitude, CONSTANTS)

    def test_packed_base_plus_delta(self):
        data = bytearray(128)
        data[20] = 2
        struct.pack_into('<H', data, 26, 100)  # base for indices 8..15
        data[95] = 6                       # delta for index 9
        data[106:111] = bytes.fromhex('00 01 03 80 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        self.assertEqual(subrecords(data, schema, 9), [108])

    def test_linked_pages_and_bounds_directory(self):
        groups = road_indices(index_fixture())
        self.assertEqual([g['group'] for g in groups], [0, 7])
        self.assertEqual(groups[0]['pages'], [242, 286])
        self.assertEqual(groups[0]['end'], 374)
        self.assertEqual([e['cluster_id'] for e in groups[0]['entries']], [1, 2])
        self.assertEqual(groups[1]['end'], 418)

    def test_corrupt_page_links_and_directory(self):
        for offset, value in ((290, 0), (350, 999), (334, 1)):
            data = index_fixture()
            struct.pack_into('<I', data, offset, value)
            with self.assertRaises(ValueError):
                road_indices(data)

    def test_exact_segment_area_intersection(self):
        bounds = [0, 0, 1, 1]
        self.assertTrue(segment_intersects([-1, 0.5], [2, 0.5], bounds))
        self.assertTrue(segment_intersects([1, 2], [1, 0], bounds))
        # Bounding boxes overlap, but the actual segment stays above the area.
        self.assertFalse(segment_intersects([-1, 3], [3, 1], bounds))
        self.assertTrue(segment_intersects([0, 0], [0, 0], bounds))
        self.assertFalse(segment_intersects([2, 2], [2, 2], bounds))


if __name__ == '__main__':
    unittest.main()
