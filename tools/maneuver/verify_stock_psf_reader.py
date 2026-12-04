#!/usr/bin/env python3
"""Compare the C reader with the Python extractor and saved ARM decoding.

Local fixture only. The query binary must be the sanitizer build produced by
scripts/test_stock_psf.sh. No unit connection or package build is performed.
"""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.query_p5092_psf_area import query_area

LAT_E7, LON_E7 = 569499905, 241002608


def verify(map2d, pathfinder, query):
    results = []
    for distance in (30, 110):
        basic = (map2d.parent / '../../../../../Mib1/NavDB/BalticStates_eu/0/default/BalticStates_Basic.psf').resolve()
        actual = json.loads(subprocess.check_output([str(query), str(basic), str(LAT_E7), str(LON_E7), str(distance)]))
        radius = round((actual['bounds_m'][2] - actual['bounds_m'][0]) / (2 * actual['ground_scale']))
        _, expected, _, native = query_area(map2d, pathfinder, LAT_E7 / 1e7, LON_E7 / 1e7, radius)
        assert actual['origin_psf'] == expected['point_psf']
        c_edges = {edge['edge_id']: edge for edge in actual['edges']}
        python_edges = {edge['edge_id']: edge for edge in expected['edges']}
        assert c_edges.keys() == python_edges.keys()
        points = 0
        for identity, original in python_edges.items():
            edge = c_edges[identity]
            assert edge['node_ids'] == original['node_ids']
            assert edge['road_class'] == original['road_style']['kdk_road_class']
            dedup = []
            for point in original['points']:
                if not dedup or point != dedup[-1]:
                    dedup.append(point)
            assert len(edge['points_m']) == len(dedup)
            for got, raw in zip(edge['points_m'], dedup):
                for axis in range(2):
                    want = (raw[axis] - actual['origin_psf'][axis]) * actual['ground_scale']
                    assert math.isclose(got[axis], want, rel_tol=0, abs_tol=1e-9)
                points += 1
        results.append({'distance_m': distance, 'radius_psf': radius, 'edges_equal': len(c_edges),
                        'points_equal': points, 'native_clusters': len(native['native_clusters'])})
    with tempfile.TemporaryDirectory() as directory:
        bad = Path(directory) / 'unsupported.psf'
        bad.write_bytes(b'not a map')
        assert subprocess.run([str(query), str(bad), str(LAT_E7), str(LON_E7), '30']).returncode == 3
        # Correct size with unsupported contents must still fail structural validation.
        with bad.open('wb') as stream:
            stream.truncate(basic.stat().st_size)
        assert subprocess.run([str(query), str(bad), str(LAT_E7), str(LON_E7), '30']).returncode == 3
    for lat, distance in ((850000000, 30), (LAT_E7, -1), (LAT_E7, 501)):
        assert subprocess.run([str(query), str(basic), str(lat), str(LON_E7), str(distance)]).returncode == 4
    return {'queries': results, 'unsupported_file_and_query_rejections': 5,
            'scope': 'Real map, Python and saved ARM agreement; synthetic query positions, no captured drive'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('map2d', type=Path)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('query', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.map2d.resolve(), args.pathfinder.resolve(), args.query.resolve()), indent=2))


if __name__ == '__main__':
    main()
