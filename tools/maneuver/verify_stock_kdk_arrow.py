"""Compare our complete selected-route 3D arrow with independent saved ARM stages."""
import argparse
import gc
import json
from pathlib import Path
import subprocess
import sys
TOP_AREA_EPSILON = 1e-3

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_arrow_route import build
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile
from tools.maneuver.verify_stock_kdk_curves import close_point, compare_triangles, COORDINATE_EPSILON

def fixtures():
    o = (0, 0, 0)
    n = [o, (0, 100, 0)]
    s = [o, (0, -100, 0)]
    e = [o, (100, 0, 0)]
    w = [o, (-100, 0, 0)]
    yield ('straight', [(e, 4), (n, 4), (w, 4), (s, 4)], 3, 1)
    yield ('straight_rotated', [(w, 4), (e, 4)], 0, 1)
    yield ('right90', [(s, 4), (e, 4), (w, 4)], 0, 1)
    yield ('left90', [(s, 4), (e, 4), (w, 4)], 0, 2)
    yield ('fork_right', [(s, 4), ([o, (86.60254037844386, 50, 0)], 4), ([o, (-86.60254037844386, 50, 0)], 4)], 0, 1)
    yield ('fork_left', [(s, 4), ([o, (86.60254037844386, 50, 0)], 4), ([o, (-86.60254037844386, 50, 0)], 4)], 0, 2)
    yield ('cross_selected', [(e, 4), (n, 4), (w, 4), (s, 4)], 1, 2)
    yield ('curved_entrance', [([o, (30, 0, 0), (60, 10, 0), (100, 40, 0)], 4), (n, 4), (w, 4)], 0, 1)
    yield ('curved_exit', [(w, 4), ([o, (30, 0, 0), (60, 10, 0), (140, 50, 0)], 4), (n, 4)], 0, 1)

def input_text(roads, entrance, exit):
    words = [len(roads), entrance, exit]
    for axis, road_class in roads:
        words.extend([road_class, 3, len(axis)])
        words.extend((v for p in axis for v in p))
    return ' '.join(map(str, words)) + '\n'

def compile_adapter(binary):
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g', str(ROOT / 'tools/maneuver/build_stock_kdk_arrow.c'), str(ROOT / 'src/maneuver_render/stock_kdk_arrow.c'), str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)

def compare(native, actual, color):
    """Strict volume comparison; flat +Z upper faces also allow diagonal flips
    after float rounding, but retain identical boundary, coverage and count.
    """
    if len(actual['body']) != len(native['body']) or not all((close_point(a, b) for a, b in zip(actual['body'], native['body']))) or (not close_point(actual['tip'], native['tip'])):
        raise ValueError('Route axis/tip differs')
    for key in ('vertices', 'normals'):
        if len(actual[key]) != len(native[key]):
            raise ValueError(key + ' count differs')
        for index, (a, b) in enumerate(zip(actual[key], native[key])):
            if not close_point(a, b):
                raise ValueError(key + ' differs at ' + str(index) + ': ' + str(a) + ' != ' + str(b))
    reference = dict(native, color_bgr=[color & 255, color >> 8 & 255, color >> 16 & 255])
    from collections import Counter

    def split(mesh):
        upper, other = ([], [])
        for at in range(0, len(mesh['indices']), 3):
            indices = mesh['indices'][at:at + 3]
            t = {'color': color, 'p': [mesh['vertices'][i] for i in indices]}
            if all((close_point(mesh['normals'][i], (0, 0, 1)) for i in indices)):
                upper.append((indices, t))
            else:
                other.append(t)
        return (upper, other)
    nu, no = split(native)
    cu, co = split(actual)
    non_top = dict(reference, indices=[])
    for at in range(0, len(native['indices']), 3):
        ix = native['indices'][at:at + 3]
        if not all((close_point(native['normals'][i], (0, 0, 1)) for i in ix)):
            non_top['indices'].extend(ix)
    compare_triangles(co, [non_top])

    def boundary(triangles, mesh):
        edges = Counter()
        total = 0
        points = mesh['vertices']

        def key(i):
            return next((k for k, p in enumerate(native['vertices']) if close_point(points[i], p)))
        for ix, t in triangles:
            a, b, c = t['p']
            area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if area < -COORDINATE_EPSILON:
                raise ValueError('Reversed upper face')
            total += area * 0.5
            k = [key(i) for i in ix]
            if len(set(k)) < 3:
                continue
            for a, b in zip(k, k[1:] + k[:1]):
                edges[tuple(sorted((a, b)))] += 1
        return (Counter({e: n % 2 for e, n in edges.items() if n % 2}), total)
    nb, na = boundary(nu, native)
    cb, ca = boundary(cu, actual)
    if len(nu) != len(cu) or nb != cb or abs(na - ca) > TOP_AREA_EPSILON:
        raise ValueError('Upper face coverage differs')
    all_triangles_match = True
    try:
        compare_triangles(actual['triangles'], [reference])
    except ValueError:
        all_triangles_match = False
    return {'all_oriented_triangles_match': all_triangles_match, 'vertices': len(actual['vertices']), 'triangles': len(actual['indices']) // 3, 'route_axis_tip_positions_normals_and_non_top_triangles_match': True, 'upper_face_boundary_area_winding_and_count_match': True}

def overview(output, scenes, resources):
    from tools.maneuver.verify_stock_kdk_geometry import build_adapter
    binary = output.resolve() / 'build-roads'
    build_adapter(binary)
    names = ('straight', 'right90', 'left90', 'fork_right', 'fork_left', 'curved_exit')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="800" viewBox="0 0 1200 800">',
             '<rect width="1200" height="800" fill="#20242a"/>',
             '<g fill="white" font-family="sans-serif"><text x="25" y="30" font-size="19">Our C geometry: complete junctions and 3D route arrows</text>',
             '<text x="25" y="52" font-size="12">Original XML dimensions/colors; top inspection view, no stock camera or GPU material.</text></g>']
    preview = []
    for index, name in enumerate(names):
        scene = scenes[name]
        words = [len(scene['roads'])]
        for road in scene['roads']:
            words.extend([road['class'], 3, len(road['axis'])])
            words.extend(v for p in road['axis'] for v in p)
        road_mesh = json.loads(subprocess.check_output([str(binary), str(resources.resolve())],
                               input=(' '.join(map(str, words)) + '\n').encode()))
        (output / (name + '.roads.json')).write_text(json.dumps(road_mesh, indent=2) + '\n')
        triangles = road_mesh['triangles'] + scene['triangles']
        points = [p for t in triangles for p in t['p']]
        lo, hi = [[f(p[i] for p in points) for i in (0, 1)] for f in (min, max)]
        scale = 250 / max(b - a for a, b in zip(lo, hi))
        cx, cy = 200 + 400 * (index % 3), 220 + 350 * (index // 3)
        for layer in (road_mesh['triangles'], scene['triangles']):
            paths = {}
            for t in layer:
                coords = [(cx + (p[0] - (lo[0] + hi[0]) / 2) * scale,
                           cy - (p[1] - (lo[1] + hi[1]) / 2) * scale) for p in t['p']]
                paths.setdefault(t['color'], []).append('M' + ' L'.join('%.6f %.6f' % p for p in coords) + ' Z')
            for color, paths_for_color in paths.items():
                lines.append('<path d="%s" fill="#%06x"/>' % (' '.join(paths_for_color), color))
        lines.append('<text x="%d" y="%d" fill="white" font-family="sans-serif">%s</text>' % (cx - 175, cy + 155, name))
        preview.append({'name': name, 'road': road_mesh['triangles'], 'arrow': scene['triangles']})
    (output / 'overview.svg').write_text('\n'.join(lines) + '\n</svg>\n')
    (output / 'preview.json').write_text(json.dumps(preview) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'build-arrow'
    compile_adapter(binary)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    profile = geometry_profile((args.resources / 'kdk.xml').read_bytes(), 'kdk.xml')
    color = int(profile['settings']['RecommendedArrowColor']['value'], 16)
    references = {}
    checks = {}
    scenes = {}
    for name, roads, entrance, exit in fixtures():
        native = build(elf, profile, roads, entrance, exit)
        references[name] = native
        actual = json.loads(subprocess.check_output([str(binary), str(args.resources.resolve())], input=input_text(roads, entrance, exit).encode()))
        actual.update({'roads': [{'axis': axis, 'class': c} for axis, c in roads], 'entrance': entrance, 'exit': exit})
        scenes[name] = actual
        (args.output / (name + '.json')).write_text(json.dumps(actual, indent=2) + '\n')
        try:
            checks[name] = compare(native, actual, color)
        except ValueError:
            (args.output / 'native.json').write_text(json.dumps({'fixtures': references}, indent=2) + '\n')
            raise
        print(name, checks[name]['vertices'], checks[name]['triangles'], 'positions/normals/surfaces match')
        gc.collect()
    (args.output / 'native.json').write_text(json.dumps({'sha256': elf.sha256, 'fixtures': references}, indent=2) + '\n')
    (args.output / 'verification.json').write_text(json.dumps({'fixtures': checks, 'absolute_epsilon': COORDINATE_EPSILON, 'top_area_epsilon': TOP_AREA_EPSILON, 'scope': 'Flat zero-level routes with a sufficiently long final straight; no PSF, progress, camera or GPU material.'}, indent=2) + '\n')
    overview(args.output, scenes, args.resources)

if __name__ == '__main__':
    main()
