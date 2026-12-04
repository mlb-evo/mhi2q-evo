#!/usr/bin/env python3
"""C replay: phone evidence stays unchanged on acceptance and every rejection."""
import copy
from pathlib import Path
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.maneuver.match_psf_maneuver import build_adapter, match, write_result


def fixture():
    area = {'point_psf': [0, 0], 'geographic_input': {'latitude': 0},
            'bounds_psf': [-200, -200, 200, 200], 'edges': []}
    for edge_id, nodes, points in ((10, [0, 1], [[0, -100], [0, 0]]),
                                    (11, [1, 2], [[0, 0], [100, 0]]),
                                    (12, [1, 3], [[0, 0], [0, 100]])):
        area['edges'].append({'edge_id': edge_id, 'node_ids': nodes, 'points': points,
                              'road_style': {'kdk_road_class': 4}})
    snapshot = {'now_ms': 10000,
                'fix': {'valid': True, 'observed_ms': 9900, 'point_psf': [0, -40], 'course_deg': 0, 'speed_m_s': 5},
                'carplay': {'active': True, 'route_generation': 3, 'maneuver_generation': 4,
                            'distance_observed_ms': 9900, 'distance_m': 40,
                            'maneuver': {'icon': 2, 'has_exit_angle': True, 'has_junction_angles': True,
                                         'exit_angle': 90, 'junction_angles': [0]},
                            'opaque_phone_payload': 'preserve original evidence'}}
    return area, snapshot


class MapMatchReplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.adapter = Path(cls.tmp.name) / 'match'
        build_adapter(cls.adapter)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def replay(self, area, snapshot, source):
        before = copy.deepcopy(snapshot)
        result = match(area, snapshot, self.adapter)
        self.assertEqual(result['geometry_source'], source)
        self.assertEqual(result['carplay'], before['carplay'])
        self.assertEqual(snapshot, before)
        if source == 'carplay':
            self.assertFalse(result['map_match']['use_map'])
            for key in ('node_id', 'incoming_edge_id', 'outgoing_edge_id',
                        'route_generation', 'maneuver_generation'):
                self.assertEqual(result['map_match'].get(key, 0), 0)
        return result

    def test_match(self):
        area, snapshot = fixture()
        result = self.replay(area, snapshot, 'psf')
        self.assertEqual(result['map_match']['outgoing_edge_id'], 11)

    def test_conflicting_phone_angle_wins(self):
        area, snapshot = fixture()
        self.replay(area, snapshot, 'psf')
        snapshot['carplay']['maneuver']['exit_angle'] = -90
        self.replay(area, snapshot, 'carplay')

    def test_map_missing_and_malformed(self):
        area, snapshot = fixture()
        for broken in ({}, {'point_psf': [0, 0]}, area | {'edges': []}):
            self.replay(broken, snapshot, 'carplay')

    def test_stale_and_incomplete_phone_evidence(self):
        for field, value in (('has_exit_angle', False), ('has_junction_angles', False), ('exit_angle', 1000)):
            area, snapshot = fixture()
            snapshot['carplay']['maneuver'][field] = value
            self.replay(area, snapshot, 'carplay')
        area, snapshot = fixture()
        snapshot['fix']['observed_ms'] = 7000
        self.replay(area, snapshot, 'carplay')
        snapshot['fix']['observed_ms'] = 9900
        snapshot['fix']['valid'] = False
        self.replay(area, snapshot, 'carplay')
        del snapshot['fix']
        self.replay(area, snapshot, 'carplay')

    def test_non_carplay_maneuvers_do_not_use_map(self):
        for icon in (0, 3, 4, 5, 6, 7, 8, 9):
            area, snapshot = fixture()
            snapshot['carplay']['maneuver']['icon'] = icon
            self.replay(area, snapshot, 'carplay')

    def test_rejection_removes_exported_map(self):
        area, snapshot = fixture()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            result = self.replay(area, snapshot, 'psf')
            self.assertEqual(result['junction']['route_edge_ids'], [10, 11])
            write_result(directory, result)
            self.assertTrue((directory/'junction.json').exists())
            snapshot['carplay']['maneuver']['exit_angle'] = -90
            result = self.replay(area, snapshot, 'carplay')
            self.assertNotIn('junction', result)
            write_result(directory, result)
            self.assertFalse((directory/'junction.json').exists())

    def test_route_reset_and_unknown_map_class(self):
        area, snapshot = fixture()
        self.replay(area, snapshot, 'psf')
        snapshot['carplay']['active'] = False
        self.replay(area, snapshot, 'carplay')
        snapshot['carplay']['active'] = True
        area['edges'][1]['road_style']['kdk_road_class'] = 255
        self.replay(area, snapshot, 'carplay')


if __name__ == '__main__':
    unittest.main()
