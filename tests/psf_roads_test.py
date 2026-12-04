#!/usr/bin/env python3
"""Literal byte vectors and malformed-input checks for the bounded PSF reader."""

import lzma
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_psf_roads import (
    decode_part, decompress, endpoint_ids, query_clusters, region, road_style, stitch_network, subrecords,
)


class PsfRoadsTest(unittest.TestCase):
    def test_lzma_full_consumption(self):
        packed = bytearray(lzma.compress(b'road points', format=lzma.FORMAT_ALONE,
                                          filters=[{'id': lzma.FILTER_LZMA1, 'dict_size': 4096}]))
        packed[5:13] = (11).to_bytes(8, 'little')
        self.assertEqual(decompress(bytes(packed), 0, len(packed)), b'road points')
        with self.assertRaises(ValueError):
            decompress(bytes(packed) + b'x', 0, len(packed) + 1)
        with self.assertRaises(ValueError):
            decompress(bytes(packed[:-1]), 0, len(packed) - 1)

    def test_unbounded_expansion_rejected(self):
        with self.assertRaises(ValueError):
            decompress(b'\x5d' + bytes(4) + b'\xff' * 8, 0, 13)

    def test_bounds(self):
        for start, size in ((-1, 1), (0, -1), (1, 2)):
            with self.assertRaises(ValueError):
                region(b'ab', start, size)

    def test_signed_deltas_and_explicit_end(self):
        data = bytearray(64)
        struct.pack_into('<ii', data, 0, 1000, 2000)
        struct.pack_into('<H', data, 16, 24)
        data[21:23] = bytes([5, 1])
        data[24:29] = bytes.fromhex('01 02 00 03 00')
        # Implicit start node 0; one signed delta (+2,-3); explicit end (+8,+9).
        data[40:49] = bytes.fromhex('01 00 01 02 fd 08 00 09 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        self.assertEqual(decode_part(data, schema, 40, bytes(9)),
                         [[1010, 2015], [1020, 2000], [1040, 2045]])

    def test_single_record_does_not_follow_last_extension(self):
        data = bytearray(32)
        struct.pack_into('<H', data, 24, 26)
        data[26:31] = bytes.fromhex('00 01 03 80 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        self.assertEqual(subrecords(data, schema, 0), [28])
        data[20] = 2
        struct.pack_into('<H', data, 24, 0xffff)
        with self.assertRaises(ValueError):
            subrecords(data, schema, 0)

    def test_geometry_category_is_not_subedge_or_attribute_flags(self):
        data = bytearray(40)
        data[24:26] = bytes.fromhex('20 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        # Header high bits describe IDs/indirection; category is the low bits.
        data[32:34] = bytes.fromhex('dc 01')
        style = road_style(data, schema, 0)
        self.assertEqual(style, {'geometry_entry_offset': 32, 'psf_category': 4,
                                 'kdk_road_class': 4, 'kdk_road_class_name': 'UrbanRoad'})
        data[32] = 0xe6
        self.assertEqual(road_style(data, schema, 0)['kdk_road_class_name'], 'Footway')
        data[32] = 0xff
        self.assertEqual(road_style(data, schema, 0)['kdk_road_class'], 255)
        self.assertIsNone(road_style(data, schema, 0)['kdk_road_class_name'])

    def test_packed_geometry_category_uses_entry_base(self):
        data = bytearray(120)
        data[20] = 2
        data[24:26] = bytes.fromhex('60 00')
        data[88] = 6  # Second entry: packed base 96 + byte delta 6.
        data[96:98] = bytes.fromhex('a0 01')
        data[102:104] = bytes.fromhex('c3 01')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        self.assertEqual(road_style(data, schema, 0)['kdk_road_class_name'], 'Motorway')
        self.assertEqual(road_style(data, schema, 1)['kdk_road_class_name'], 'CountryRoad')

    def test_subrecord_truncation(self):
        data = bytearray(32)
        struct.pack_into('<H', data, 24, 26)
        data[26:31] = bytes.fromhex('00 01 00 00 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        with self.assertRaises(ValueError):
            subrecords(data, schema, 0)

    def test_wide_coordinates_are_not_truncated(self):
        data = bytearray(80)
        struct.pack_into('<ii', data, 0, 1000, 2000)
        struct.pack_into('<H', data, 16, 32)
        data[20:23] = bytes([1, 5, 1])
        data[32:41] = bytes.fromhex('01 70 11 01 00 80 38 01 00')
        data[64:77] = bytes.fromhex('01 00 01 02 fd 90 5f 01 00 a0 86 01 00')
        schema = bytes.fromhex('18 00 05 09 02 00 09 00 02 03 02')
        self.assertEqual(decode_part(data, schema, 64, bytes(9)),
                         [[351000, 402000], [351010, 401985], [451000, 502000]])

    def test_foreign_node_table_alignment(self):
        attributes = bytearray(24)
        struct.pack_into('<H', attributes, 0, 6)
        attributes[2] = 1
        # 6 + one nine-byte record is odd; native aligns the table to byte 16.
        attributes[16:24] = bytes.fromhex('07 34 12 00 09 78 56 00')
        record = bytes.fromhex('00 00 00 00 c0 00 01 00 00')
        self.assertEqual(endpoint_ids(attributes, 9, 0x1111, record), [0x123407, 0x567809])
        local = bytes.fromhex('00 00 00 00 00 07 09 00 00')
        self.assertEqual(endpoint_ids(attributes, 9, 0x1111, local), [0x111107, 0x111109])

    def test_inclusive_area_queries(self):
        index = [{'cluster_id': 1, 'bounds': [0, 0, 10, 10]},
                 {'cluster_id': 2, 'bounds': [10, -5, 20, 5]}]
        self.assertEqual(query_clusters(index, [10, 0, 10, 0]), index)
        self.assertEqual(query_clusters(index, [9, 6, 11, 8]), index[:1])
        self.assertEqual(query_clusters(index, [21, 0, 22, 1]), [])
        with self.assertRaises(ValueError):
            query_clusters(index, [1, 0, 0, 1])

    def test_invalid_query_coordinates(self):
        for bounds in ([0, 0, 0], [0, 0, float('nan'), 1], [0, 0, 1 << 31, 1]):
            with self.assertRaises(ValueError):
                query_clusters([], bounds)

    def test_stitch_requires_identical_target_position(self):
        reports = [
            {'cluster_id': 1, 'node_points': [[10, 20]], 'coordinate_width': 2,
             'edge_count': 1, 'point_count': 2, 'subedge_count': 1,
             'edges': [{'edge_id': 0x100, 'node_ids': [0x100, 0x200],
                        'points': [[10, 20], [30, 40]]}]},
            {'cluster_id': 2, 'node_points': [[30, 40]], 'coordinate_width': 2,
             'edge_count': 0, 'point_count': 0, 'subedge_count': 0, 'edges': []}]
        result = stitch_network(reports)
        self.assertEqual(len(result['resolved_foreign_endpoints']), 1)
        self.assertEqual(result['unresolved_endpoints'], [])
        reports[1]['node_points'][0][0] += 1
        with self.assertRaises(ValueError):
            stitch_network(reports)


if __name__ == '__main__':
    unittest.main()
