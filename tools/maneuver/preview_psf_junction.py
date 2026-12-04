#!/usr/bin/env python3
"""Feed a GPS-selected real PSF junction into our C road/camera kernels.

Host unlit preview with PSF-derived KDK classes, not a live renderer/map provider.
Lane count remains a preview input; it is not decoded from the map.
"""

import argparse
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.maneuver.verify_stock_kdk_geometry import build_adapter, oriented_triangles_close
from tools.firmware.emulate_p5092_kdk_intersection import build_paths
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile
from tools.firmware.inspect_p5092_psf_roads import KDK_ROAD_CLASS_NAMES
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.maneuver.verify_stock_kdk_camera import transform

PREVIEW_LANE_COUNT = 1
PREVIEW_REACH_PSF = 140.0
WIDTH, HEIGHT = 328, 181
C_PATH_CAPACITY = 128


def approach_axis(points, origin):
    """Crop for this host preview; keep source bends and interpolate only the end."""
    result = [[0.0, 0.0, 0.0]]
    remaining = PREVIEW_REACH_PSF
    for first, second in zip(points, points[1:]):
        dx, dy = second[0] - first[0], second[1] - first[1]
        distance = math.hypot(dx, dy)
        if distance == 0:
            continue
        if distance >= remaining:
            fraction = remaining / distance
            result.append([first[0] + fraction * dx - origin[0],
                           first[1] + fraction * dy - origin[1], 0.0])
            break
        result.append([second[0] - origin[0], second[1] - origin[1], 0.0])
        remaining -= distance
    if len(result) < 2 or len(result) > C_PATH_CAPACITY:
        raise ValueError('Preview axis outside C path capacity')
    return result


def preview(junction_path, resources, pathfinder, output):
    junction = json.loads(junction_path.read_text())
    axes = [approach_axis(road['axis_psf'], junction['point_psf']) for road in junction['approaches']]
    heading = math.radians(junction.get('incoming_course_deg', 0))
    if not math.isfinite(heading):
        raise ValueError('Nonfinite incoming course')
    cosine, sine = math.cos(heading), math.sin(heading)
    axes = [[[cosine*x - sine*y, sine*x + cosine*y, z] for x, y, z in axis] for axis in axes]
    classes = [road['road_style']['kdk_road_class'] for road in junction['approaches']]
    if any(type(value) is not int or not 0 <= value < len(KDK_ROAD_CLASS_NAMES) for value in classes):
        raise ValueError('Unknown PSF road class; preview requires a confirmed XML style')
    output.mkdir(parents=True, exist_ok=True)
    road_builder = (output / 'roads').resolve()
    camera_builder = (output / 'camera').resolve()
    build_adapter(road_builder)
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(camera_builder)], check=True)
    words = [len(axes)]
    for axis, road_class in zip(axes, classes):
        words.extend([road_class, PREVIEW_LANE_COUNT, len(axis)])
        words.extend(value for point in axis for value in point)
    mesh = json.loads(subprocess.check_output([str(road_builder), str(resources)],
                                              input=(' '.join(map(str, words)) + '\n').encode()))
    camera = json.loads(subprocess.check_output([str(camera_builder), str(resources)],
                                                input=('%d %d 0 0 1\n' % (WIDTH, HEIGHT)).encode()))
    elf = SavedELF(pathfinder, PATHFINDER_SHA256)
    profile = geometry_profile((resources / 'kdk.xml').read_bytes(), 'KDKConfig_328x181.kdx')
    native = build_paths(elf, profile, list(zip(axes, classes)))
    expected = []
    for part in native['meshes']:
        blue, green, red = part['color_bgr']
        color = (red << 16) | (green << 8) | blue
        for at in range(0, len(part['indices']), 3):
            expected.append((color, [part['vertices'][index] for index in part['indices'][at:at + 3]]))
    matches, error = oriented_triangles_close([(triangle['color'], triangle['p'])
                                               for triangle in mesh['triangles']], expected)
    if not matches:
        raise ValueError('Real PSF junction mesh differs from native KDK')
    (output / 'native-verification.json').write_text(json.dumps({
        'pathfinder_sha256': elf.sha256, 'triangles_equal': len(expected),
        'max_coordinate_error': error, 'scope': 'Real local axes and PSF road classes; native provider/CRT mocks.'}, indent=2) + '\n')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="700" viewBox="0 0 1040 700">',
             '<rect width="1040" height="700" fill="#20242a"/>',
             '<text x="28" y="34" fill="white" font-family="sans-serif" font-size="24">Real PSF junction / our C geometry</text>',
             '<text x="28" y="60" fill="#c6ccd4" font-family="sans-serif" font-size="15">Original KDX widths, colors and camera; unlit host preview.</text>',
             '<defs><clipPath id="frame"><rect x="28" y="92" width="984" height="543"/></clipPath></defs>',
             '<rect x="28" y="92" width="984" height="543" fill="#101419"/>', '<g clip-path="url(#frame)">']
    triangles = sorted(mesh['triangles'], key=lambda triangle:
                       sum(transform(camera['view'], point)[2] for point in triangle['p']))
    for triangle in triangles:
        clip = [transform(camera['view_projection'], point) for point in triangle['p']]
        if any(point[3] <= 0 or abs(point[2]) > point[3] for point in clip):
            raise ValueError('Preview triangle requires homogeneous clipping')
        pixels = [(28 + (point[0] / point[3] + 1) * 492,
                   92 + (1 - point[1] / point[3]) * 271.5) for point in clip]
        lines.append('<polygon points="%s" fill="#%06x"/>' %
                     (' '.join('%.5f,%.5f' % point for point in pixels), triangle['color']))
    lines += ['</g>', '<text x="28" y="665" fill="white" font-family="sans-serif" font-size="17">Node 0x%x | %d approaches | %d triangles</text>' %
              (junction['node_id'], len(axes), len(triangles)),
              '<text x="28" y="688" fill="#c6ccd4" font-family="sans-serif" font-size="13">PSF road classes; lane count and Z remain preview inputs. No route arrow or live map input.</text>', '</svg>']
    (output / 'junction.svg').write_text('\n'.join(lines) + '\n')
    (output / 'mesh.json').write_text(json.dumps(mesh, indent=2) + '\n')
    (output / 'camera.json').write_text(json.dumps(camera, indent=2) + '\n')
    (output / 'input.json').write_text(json.dumps({'node_id': junction['node_id'], 'axes': axes,
                                                 'road_classes': classes,
                                                 'road_class_names': [KDK_ROAD_CLASS_NAMES[value] for value in classes],
                                                 'preview_lane_count': PREVIEW_LANE_COUNT,
                                                 'incoming_course_deg': junction.get('incoming_course_deg'),
                                                 'preview_reach_psf_units': PREVIEW_REACH_PSF,
                                                 'scope': 'Relative raw PSF axes; preview crop, no stock maneuver-area transform.'}, indent=2) + '\n')
    print(json.dumps({'approaches': len(axes), 'triangles': len(triangles), 'xml_camera': True, 'psf_road_classes': classes, 'native_triangles_equal': len(expected)}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('junction', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    preview(args.junction, args.resources, args.pathfinder, args.output)


if __name__ == '__main__':
    main()
