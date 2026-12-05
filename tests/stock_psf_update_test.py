"""Check a saved Basic PSF update against independent Python geometry decoding.

Usage: python3 tests/stock_psf_update_test.py /local/BalticStates_Basic.psf
Map release, fingerprints and road IDs are deliberately not pinned here.
"""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_p5092_psf_roads import (
    NODE_INDEX_BITS, NODE_INDEX_MASK, extract_leaf, geometry_schema, header,
    query_clusters, road_indices, scalar_prefix,
)


def intersects(a, b, bounds):
    low, high = 0.0, 1.0
    for direction, distance in ((a[0] - b[0], a[0] - bounds[0]),
                                (b[0] - a[0], bounds[2] - a[0]),
                                (a[1] - b[1], a[1] - bounds[1]),
                                (b[1] - a[1], bounds[3] - a[1])):
        if direction == 0:
            if distance < 0:
                return False
        elif direction < 0:
            low = max(low, distance / direction)
        else:
            high = min(high, distance / direction)
    return low <= high


def verify(path):
    data = path.read_bytes()
    properties = scalar_prefix(header(data))
    schema = geometry_schema(properties)
    rows = [row for group in road_indices(data) for row in group['entries']]
    by_id = {row['cluster_id']: row for row in rows}
    results = []
    with tempfile.TemporaryDirectory() as directory:
        query = Path(directory) / 'query'
        subprocess.run(['cc', '-D_POSIX_C_SOURCE=200809L', '-std=c99',
                        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-g', str(ROOT / 'tools/maneuver/query_stock_psf.c'),
                        str(ROOT / 'src/carplay_manager/navigation/stock_psf.c'),
                        str(ROOT / 'third_party/lzma/LzmaDec.c'), '-lm',
                        '-o', str(query)], check=True)
        for distance in (30, 110):
            args = ['569499905', '241002608', str(distance)]
            actual = json.loads(subprocess.check_output([str(query), str(path), *args]))
            x, y = actual['origin_psf']
            radius = round(actual['bounds_m'][2] / actual['ground_scale'])
            bounds = [x - radius, y - radius, x + radius, y + radius]
            candidates = query_clusters(rows, bounds)
            loaded = {}

            def load(identity):
                if identity not in loaded:
                    # Only decoded geometry is consumed: the old research
                    # extractor's P450 fingerprint labels are not evidence.
                    loaded[identity] = extract_leaf(data, path, properties, schema,
                                                    by_id[identity])[0]
                return loaded[identity]

            expected = {}
            for row in candidates:
                for edge in load(row['cluster_id'])['edges']:
                    if any(intersects(a, b, bounds)
                           for a, b in zip(edge['points'], edge['points'][1:])):
                        expected[edge['edge_id']] = edge
            got = {edge['edge_id']: edge for edge in actual['edges']}
            assert got.keys() == expected.keys()
            points = 0
            for identity, edge in got.items():
                original = expected[identity]
                assert edge['node_ids'] == original['node_ids']
                assert edge['road_class'] == original['road_style']['kdk_road_class']
                dedup = []
                for point in original['points']:
                    if not dedup or point != dedup[-1]:
                        dedup.append(point)
                assert len(edge['points_m']) == len(dedup)
                for point, raw in zip(edge['points_m'], dedup):
                    assert all(math.isclose(point[i], (raw[i] - (x, y)[i]) *
                                            actual['ground_scale'], abs_tol=1e-9)
                               for i in (0, 1))
                    points += 1
                for node, point in zip(original['node_ids'], (dedup[0], dedup[-1])):
                    assert load(node >> NODE_INDEX_BITS)['node_points'][node & NODE_INDEX_MASK] == point
            results.append({'distance_m': distance, 'edges': len(got), 'points': points,
                            'canonical_endpoints': len(got) * 2})
            # Invalid LZMA properties and oversized expansion in an actual
            # queried block must decline the complete query, with no graph.
            damaged = Path(directory) / 'damaged.psf'
            block_at = candidates[0]['geometry'][0]
            for relative, replacement in ((0, b'\xff'), (5, struct.pack('<I', 0xffffffff))):
                changed = bytearray(data)
                changed[block_at + relative:block_at + relative + len(replacement)] = replacement
                damaged.write_bytes(changed)
                assert subprocess.run([str(query), str(damaged), *args],
                                      stdout=subprocess.DEVNULL).returncode == 4
        return {'index_rows': len(rows), 'queries': results,
                'scope': 'ASan/UBSan C versus Python; synthetic fixed position, no HU execution'}


if __name__ == '__main__':
    print(json.dumps(verify(Path(sys.argv[1]).resolve()), indent=2))
