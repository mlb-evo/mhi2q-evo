#!/usr/bin/env python3
"""Controlled phone/fix cases on the reviewed real Baltic PSF query area.

The fixture values below are synthetic, not a captured drive or phone payload.
Map mutations are negative tests; they are never used as a rendering repair.
"""
import argparse
import copy
import json
import math
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.maneuver.match_psf_maneuver import build_adapter, match, write_result

FIX_PSF = [2679827, 7741232]
INCOMING_EDGE = 0x909524
OUTGOING_EDGE = 0x909527
JUNCTION_NODE = 0x90957d
CASES = ('compatible', 'opposite_turn', 'wrong_side', 'wrong_distance', 'stale_fix',
         'stale_distance', 'inactive', 'missing_angle', 'roundabout', 'footway_exit',
         'ambiguous_road', 'unknown_map_class')


def verify(area_path, output):
    area = json.loads(area_path.read_text())
    if area['geographic_input']['latitude'] != 56.95:
        raise ValueError('This controlled fixture requires the documented Riga area')
    output.mkdir(parents=True, exist_ok=True)
    adapter = (output/'match').resolve()
    build_adapter(adapter)
    snapshot = {
        'provenance': 'Synthetic phone/fix evidence on real PSF; not a captured drive', 'now_ms': 10000,
        'fix': {'valid': True, 'observed_ms': 9900, 'point_psf': FIX_PSF,
                'course_deg': 330.642246, 'speed_m_s': 10},
        'carplay': {'route_generation': 1, 'maneuver_generation': 1, 'active': True,
                    'distance_observed_ms': 9900,
                    'distance_m': math.hypot(27, 48)*math.cos(math.radians(56.95)),
                    'maneuver': {'icon': 2, 'has_exit_angle': True, 'has_junction_angles': True,
                                 'exit_angle': 3, 'junction_angles': [88]}}}
    report = []
    for name in CASES:
        sample, roads = copy.deepcopy(snapshot), copy.deepcopy(area)
        cp = sample['carplay']
        maneuver = cp['maneuver']
        if name == 'opposite_turn': maneuver['exit_angle'] = -90
        if name == 'wrong_side': maneuver['junction_angles'] = [-88]
        if name == 'wrong_distance': cp['distance_m'] += 100
        if name == 'stale_fix': sample['fix']['observed_ms'] = 7000
        if name == 'stale_distance': cp['distance_observed_ms'] = 7000
        if name == 'inactive': cp['active'] = False
        if name == 'missing_angle': maneuver['has_exit_angle'] = False
        if name == 'roundabout': maneuver['icon'] = 6
        if name == 'footway_exit': maneuver.update(exit_angle=88, junction_angles=[3])
        if name == 'unknown_map_class': roads['edges'][0]['road_style']['kdk_road_class'] = 255
        if name == 'ambiguous_road':
            edge = copy.deepcopy(next(edge for edge in roads['edges'] if edge['edge_id'] == INCOMING_EDGE))
            edge.update(edge_id=0x111111, node_ids=[0x111112, 0x111113])
            roads['edges'].append(edge)
        original = copy.deepcopy(cp)
        result = match(roads, sample, adapter)
        if result['carplay'] != original or result['map_match']['use_map'] != (name == 'compatible'):
            raise ValueError('CarPlay-first behavior failed: '+name)
        if name == 'compatible':
            accepted = result['map_match']
            if (accepted['node_id'], accepted['incoming_edge_id'], accepted['outgoing_edge_id']) != (JUNCTION_NODE, INCOMING_EDGE, OUTGOING_EDGE):
                raise ValueError('Controlled fixture matched an unexpected intersection')
        directory = output/name
        directory.mkdir(exist_ok=True)
        write_result(directory, result)
        (directory/'snapshot.json').write_text(json.dumps(sample, indent=2)+'\n')
        # Retain exact negative-test mutations for repeatable individual replay.
        (directory/'area.json').write_text(json.dumps(roads, indent=2)+'\n')
        report.append({'case': name, **result['map_match']})
    verification = {'provenance': snapshot['provenance'], 'cases': report}
    (output/'verification.json').write_text(json.dumps(verification, indent=2)+'\n')
    print(json.dumps({'cases_passed': len(report), 'accepted': 1, 'discarded': len(report)-1}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('area', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    verify(args.area, args.output)


if __name__ == '__main__':
    main()
