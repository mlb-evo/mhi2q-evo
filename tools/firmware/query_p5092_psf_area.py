#!/usr/bin/env python3
"""Extract a GPS-selected road area and nearest junction from the reviewed PSF.

Host-only research: no HU, route injection or deployment. Uses every present
road-index group without assigning a road-class meaning to the group number.
"""

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_p5092_psf_roads import (
    NODE_INDEX_BITS, NODE_INDEX_MASK, extract_leaf, load_package, query_clusters, road_indices,
)
from tools.firmware.p5092_psf_coordinates import (
    geographic_to_psf, psf_to_geographic, verify_coordinates,
)
from tools.firmware.verify_p5092_psf_roads import verify, verify_road_class_mapping


MAX_QUERY_RADIUS_PSF = 100000

def segment_intersects(first, second, bounds):
    xmin, ymin, xmax, ymax = bounds
    x, y = first
    dx, dy = second[0] - x, second[1] - y
    enter, leave = 0.0, 1.0
    for direction, distance in ((-dx, x - xmin), (dx, xmax - x),
                                (-dy, y - ymin), (dy, ymax - y)):
        if direction == 0:
            if distance < 0:
                return False
            continue
        fraction = distance / direction
        if direction < 0:
            enter = max(enter, fraction)
        else:
            leave = min(leave, fraction)
        if enter > leave:
            return False
    return True


def query_area(map2d, pathfinder, latitude, longitude, radius):
    if type(radius) is not int or not 0 < radius < MAX_QUERY_RADIUS_PSF:
        raise ValueError('Research query radius must be a positive integer below 100000 PSF units')
    cases = [(longitude, latitude), (0, 0), (24.1, 56.95), (25.28, 54.69), (24.75, 59.44),
             (-24.1, -56.95), (-24.1, 56.95), (24.1, -56.95),
             (179.9, 85), (-179.9, -85)]
    values, coordinate_check = verify_coordinates(pathfinder, cases)
    x, y = geographic_to_psf(longitude, latitude, values)
    bounds = [x - radius, y - radius, x + radius, y + radius]
    source, basic, properties, schema = load_package(map2d)
    groups = road_indices(basic)
    index = [entry for group in groups for entry in group['entries']]
    by_id = {entry['cluster_id']: entry for entry in index}
    candidates = query_clusters(index, bounds)
    loaded, native_checks = {}, {}

    def load(cluster_id):
        if cluster_id not in loaded:
            if cluster_id not in by_id:
                raise ValueError('Required target cluster absent from the reviewed road indices')
            report, attributes, geometry = extract_leaf(basic, source, properties, schema, by_id[cluster_id])
            native_checks[cluster_id] = verify(pathfinder, report, properties, schema, attributes, geometry, basic)
            loaded[cluster_id] = report
        return loaded[cluster_id]

    edges = []
    for candidate in candidates:
        for edge in load(candidate['cluster_id'])['edges']:
            if any(segment_intersects(a, b, bounds) for a, b in zip(edge['points'], edge['points'][1:])):
                edges.append(edge)
    incident = defaultdict(list)
    node_points = {}
    endpoint_count = 0
    for edge in edges:
        for endpoint, node_id in enumerate(edge['node_ids']):
            target = load(node_id >> NODE_INDEX_BITS)
            node_index = node_id & NODE_INDEX_MASK
            if node_index >= len(target['node_points']):
                raise ValueError('Node index outside target cluster')
            canonical = target['node_points'][node_index]
            if canonical != edge['points'][0 if endpoint == 0 else -1]:
                raise ValueError('GPS area endpoint/canonical node mismatch')
            node_points[node_id] = canonical
            incident[node_id].append(edge)
            endpoint_count += 1
    junctions = []
    for node_id, connected in incident.items():
        point = node_points[node_id]
        if len(connected) >= 3 and bounds[0] <= point[0] <= bounds[2] and bounds[1] <= point[1] <= bounds[3]:
            junctions.append((math.hypot(point[0] - x, point[1] - y), node_id, connected))
    if not junctions:
        raise ValueError('No connected junction in the requested area')
    distance, node_id, connected = min(junctions, key=lambda item: (item[0], item[1]))
    point = node_points[node_id]
    approaches = []
    for edge in connected:
        axis = edge['points'] if edge['node_ids'][0] == node_id else list(reversed(edge['points']))
        approaches.append({'edge_id': edge['edge_id'], 'axis_psf': axis,
                           'road_style': edge['road_style']})
    junction = {'node_id': node_id, 'point_psf': point,
                'longitude_latitude': psf_to_geographic(*point, values),
                'distance_psf_units': distance, 'approaches': approaches,
                'scope': 'Nearest graph junction; no CarPlay maneuver or selected route.'}
    area = {'geographic_input': {'latitude': latitude, 'longitude': longitude},
            'point_psf': [x, y], 'bounds_psf': bounds,
            'candidate_cluster_ids': [entry['cluster_id'] for entry in candidates],
            'support_cluster_ids': [cluster_id for cluster_id in loaded
                                    if cluster_id not in {entry['cluster_id'] for entry in candidates}],
            'road_count': len(edges), 'junction_count': len(junctions), 'edges': edges}
    verification = {'projection': coordinate_check,
                    'road_class_mapping': verify_road_class_mapping(pathfinder),
                    'index_groups': [{key: group[key] for key in ('group', 'root', 'end', 'pages')}
                                     | {'cluster_count': len(group['entries'])} for group in groups],
                    'total_index_entries': len(index), 'canonical_endpoints_equal': endpoint_count,
                    'native_clusters': [{'cluster_id': cluster_id, **check}
                                        for cluster_id, check in native_checks.items()]}
    return index, area, junction, verification


def overview(area, junction):
    x, y = area['point_psf']
    radius = (area['bounds_psf'][2] - area['bounds_psf'][0]) / 2
    scale = 250 / radius
    def xy(point):
        return 320 + (point[0] - x) * scale, 310 - (point[1] - y) * scale
    selected = {road['edge_id'] for road in junction['approaches']}
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="640" height="640" viewBox="0 0 640 640">',
             '<rect width="640" height="640" fill="#f4f5f7"/>',
             '<defs><clipPath id="area"><rect x="30" y="60" width="580" height="520"/></clipPath></defs>',
             '<text x="30" y="30" font-family="sans-serif" font-size="19">GPS-selected PSF road area</text>',
             '<g clip-path="url(#area)">']
    for highlight in (False, True):
        for edge in area['edges']:
            if (edge['edge_id'] in selected) != highlight:
                continue
            points = ' '.join('%.2f,%.2f' % xy(point) for point in edge['points'])
            lines.append('<polyline points="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linejoin="round"/>' %
                         (points, '#2274b5' if highlight else '#b5bdc6', 5 if highlight else 2))
    px, py = xy(junction['point_psf'])
    lines += ['<circle cx="%.2f" cy="%.2f" r="6" fill="#e67c39"/>' % (px, py),
              '<circle cx="320" cy="310" r="5" fill="#21855c"/>', '</g>',
              '<text x="30" y="605" font-family="sans-serif" font-size="15">GPS %.5f, %.5f | node 0x%x</text>' %
              (area['geographic_input']['latitude'], area['geographic_input']['longitude'], junction['node_id']),
              '<text x="30" y="627" font-family="sans-serif" font-size="12">Green: input GPS. Orange: nearest junction. Blue: its actual road axes.</text>', '</svg>']
    return '\n'.join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('map2d', type=Path)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('latitude', type=float)
    parser.add_argument('longitude', type=float)
    parser.add_argument('radius', type=int)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    index, area, junction, verification = query_area(args.map2d, args.pathfinder,
                                                   args.latitude, args.longitude, args.radius)
    args.output.mkdir(parents=True, exist_ok=True)
    for name, value in (('index.json', index), ('area.json', area), ('junction.json', junction),
                        ('verification.json', verification)):
        (args.output / name).write_text(json.dumps(value, indent=2) + '\n')
    (args.output / 'area.svg').write_text(overview(area, junction) + '\n')
    print(json.dumps({'index_entries': len(index), 'candidate_clusters': len(area['candidate_cluster_ids']),
                      'support_clusters': len(area['support_cluster_ids']), 'roads': area['road_count'],
                      'junctions': area['junction_count'], 'nearest_node': hex(junction['node_id'])}))


if __name__ == '__main__':
    main()
