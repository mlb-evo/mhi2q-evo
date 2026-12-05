#!/usr/bin/env python3
"""Replay a normalized CarPlay+fix snapshot against an extracted PSF area.

No live source or replacement route is invented. The C kernel either returns
one compatible entry/exit pair or discards the entire map. All timestamps must
share the acquisition monotonic clock; caller must propagate invalidation.
"""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))


def build_adapter(output):
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-g',
                    '-fsanitize=address,undefined', str(ROOT / 'tools/maneuver/match_psf_maneuver.c'),
                    str(ROOT / 'src/carplay_manager/navigation/map_match.c'), '-lm', '-o', str(output)], check=True)


def match_candidate(area, snapshot, adapter):
    """Area is the reviewed query output; snapshot is explicit normalized evidence.

    Local spherical Mercator scale cos(latitude) converts PSF distances to local
    ground metres; this is a bounded <=500m research adaptation, not KDK's world
    transform or a road-distance protocol unit conversion.
    """
    fix = snapshot['fix']
    cp = snapshot['carplay']
    maneuver = cp['maneuver']
    origin = area['point_psf']
    latitude = area['geographic_input']['latitude']
    scale = math.cos(math.radians(latitude))
    if not math.isfinite(scale) or scale <= 0:
        raise ValueError('Invalid local map scale')
    def point(xy):
        return [(xy[0] - origin[0]) * scale, (xy[1] - origin[1]) * scale]
    # Explicit PSF coordinates must be from the recovered projection for this
    # fix, not the query centre or a previously successful map match.
    words = [snapshot['now_ms'], fix['observed_ms'], cp['distance_observed_ms'],
             cp['route_generation'], cp['maneuver_generation'], int(cp['active']),
             maneuver['icon'], int(maneuver['has_exit_angle']), int(maneuver['has_junction_angles']), int(fix['valid']),
             *point(fix['point_psf']), fix['course_deg'], fix['speed_m_s'], cp['distance_m'],
             maneuver['exit_angle'], len(maneuver['junction_angles']), *maneuver['junction_angles']]
    xmin, ymin, xmax, ymax = area['bounds_psf']
    words.extend([*point([xmin, ymin]), *point([xmax, ymax]), len(area['edges'])])
    for edge in area['edges']:
        words.extend([edge['edge_id'], *edge['node_ids'], edge['road_style']['kdk_road_class'], len(edge['points'])])
        words.extend(value for xy in edge['points'] for value in point(xy))
    result = json.loads(subprocess.check_output([str(adapter)], input=(' '.join(map(str, words))+'\n').encode()))
    # Always return the original phone snapshot unchanged. On refusal no map
    # axes or old match are emitted; the consumer continues its CarPlay scene.
    replay = {'carplay': cp, 'map_match': result, 'geometry_source': 'psf' if result['use_map'] else 'carplay',
              'scope': 'Host replay; normalized evidence supplied by caller, no live IPC or route inference.'}
    if result['use_map']:
        node = result['node_id']
        approaches = []
        for edge in area['edges']:
            if node in edge['node_ids']:
                axis = edge['points'] if edge['node_ids'][0] == node else list(reversed(edge['points']))
                approaches.append({'edge_id': edge['edge_id'], 'axis_psf': axis, 'road_style': edge['road_style']})
        replay['junction'] = {'node_id': node, 'point_psf': approaches[0]['axis_psf'][0],
                              'approaches': approaches, 'incoming_course_deg': result['incoming_course_deg'],
                              'route_edge_ids': [result['incoming_edge_id'], result['outgoing_edge_id']],
                              'route_generation': result['route_generation'],
                              'maneuver_generation': result['maneuver_generation'],
                              'scope': 'PSF geometry accepted against caller-supplied CarPlay evidence.'}
    return replay


def match(area, snapshot, adapter):
    """A failed map read/adapter never replaces or mutates CarPlay evidence."""
    cp = snapshot['carplay']
    try:
        return match_candidate(area, snapshot, adapter)
    except (KeyError, TypeError, ValueError, OverflowError, OSError, subprocess.CalledProcessError):
        return {'carplay': cp, 'map_match': {'use_map': False, 'reason': 'unavailable_matching_input'},
                'geometry_source': 'carplay',
                'scope': 'Host replay; map discarded, original CarPlay input retained.'}


def write_result(output, result):
    (output/'match.json').write_text(json.dumps(result, indent=2)+'\n')
    junction = output/'junction.json'
    if result['map_match']['use_map']:
        junction.write_text(json.dumps(result['junction'], indent=2)+'\n')
    else:
        junction.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('area', type=Path)
    parser.add_argument('snapshot', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output/'junction.json').unlink(missing_ok=True)
    adapter = (args.output/'match').resolve()
    build_adapter(adapter)
    snapshot = json.loads(args.snapshot.read_text())
    try:
        area = json.loads(args.area.read_text())
    except (OSError, ValueError):
        area = None
    result = match(area, snapshot, adapter)
    write_result(args.output, result)
    print(json.dumps(result['map_match']))


if __name__ == '__main__':
    main()
