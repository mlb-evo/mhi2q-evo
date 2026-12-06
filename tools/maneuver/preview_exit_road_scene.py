#!/usr/bin/env python3
"""Offline images of the production ExitView scene, local review only.

Compiles tools/maneuver/export_exit_road_scene.c with the production scene
sources, builds the scene of each general identifier given on the command line
(or the defaults below) and rasterizes it in software into
build/exit-road-preview/: one PNG per identifier and index.html.

The original material programs do not run on the host, so shading is a
diagnostic stand-in: textures with alpha blending and linear fog to
transparency for the road, Lambert shading for the arrows. Geometry, camera,
draw order and textures are the production ones.
"""
import html
import json
from pathlib import Path
import struct
import subprocess
import sys
import zlib

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build/exit-road-preview'
TEXTURES = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview'
# In the order of the CR_EXIT_TEXTURE_* enum (stock_original.h).
TEXTURE_NAMES = ('ramp', 'dash', 'border', 'solid', 'dashramp', 'triangle', 'hovlane')
BACKGROUND = (0x17, 0x19, 0x1d)
# Output pixels per ExitView viewport pixel; the projection is unchanged.
SCALE = 2
SOURCES = ['tools/maneuver/export_exit_road_scene.c'] + [
    'src/maneuver_render/%s.c' % name for name in (
        'stock_exit_road_scene', 'stock_exit_road', 'stock_exit_strip', 'stock_exit_curve',
        'stock_exit_axis', 'stock_exitview', 'stock_resources', 'stock_material',
        'stock_kdk_camera', 'stock_kdk_arrow', 'stock_kdk_geometry', 'stock_kdk_crossing',
        'stock_kdk_offset', 'stock_original')] + ['src/common/navigation/exit_model.c']
DEFAULT_IDENTIFIERS = (
    '80-0903-1800-2810',            # two through lanes and a recommended right exit lane
    '80-0903-0800-1810-2820',       # the exit lane may also continue straight
    '80-0803-1813-2823-3700',       # three through lanes recommended, left exit
    '80-0900-1703',                 # bifurcation, left branch recommended
    '80-0900-1910-2920-3930-3803',  # wide road, recommended lane leaves to the left
    '80-0203-1213-2223',            # sharp left exit
)


def read_png(path):
    data = path.read_bytes()
    pos, chunks = 8, []
    while pos < len(data):
        size, kind = struct.unpack('>I4s', data[pos:pos + 8])
        chunks.append((kind, data[pos + 8:pos + 8 + size]))
        pos += 12 + size
    width, height, depth, color = struct.unpack('>IIBB', dict(chunks)[b'IHDR'][:10])
    if depth != 8 or color not in (2, 3, 6):
        raise ValueError('unsupported PNG ' + path.name)
    channels = {2: 3, 3: 1, 6: 4}[color]
    palette = dict(chunks).get(b'PLTE', b'')
    alpha = dict(chunks).get(b'tRNS', b'')
    raw = zlib.decompress(b''.join(c for k, c in chunks if k == b'IDAT'))
    stride, rows, previous = width * channels, [], bytearray(width * channels)
    for y in range(height):
        kind, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = previous[x]
            c = previous[x - channels] if x >= channels else 0
            if kind == 1:
                line[x] = (line[x] + a) & 255
            elif kind == 2:
                line[x] = (line[x] + b) & 255
            elif kind == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        previous = line
    pixels = []
    for row in rows:
        for x in range(width):
            px = row[x * channels:(x + 1) * channels]
            if color == 3:
                i = px[0]
                px = palette[3 * i:3 * i + 3] + bytes([alpha[i] if i < len(alpha) else 255])
            pixels.append(tuple(px) if len(px) == 4 else tuple(px) + (255,))
    return width, height, pixels


def write_png(path, width, height, rgb):
    raw = b''.join(b'\0' + bytes(rgb[y * width * 3:(y + 1) * width * 3]) for y in range(height))
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def raster(triangles, width, height, shade):
    """Calls shade(x, y, depth, attrs) for covered pixels, attrs interpolated
    perspective-correctly; vertices are clip-space [x, y, z, w, *attrs]."""
    for tri in triangles:
        if any(v[3] <= 1e-6 for v in tri):
            continue
        screen = []
        for v in tri:
            iw = 1 / v[3]
            screen.append(((v[0] * iw + 1) * .5 * width, (1 - v[1] * iw) * .5 * height, v[2] * iw, iw,
                           [a * iw for a in v[4:]]))
        (x0, y0, z0, w0, a0), (x1, y1, z1, w1, a1), (x2, y2, z2, w2, a2) = screen
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if abs(area) < 1e-9:
            continue
        left, right = max(0, int(min(x0, x1, x2))), min(width - 1, int(max(x0, x1, x2)) + 1)
        top, bottom = max(0, int(min(y0, y1, y2))), min(height - 1, int(max(y0, y1, y2)) + 1)
        for y in range(top, bottom + 1):
            py = y + .5
            for x in range(left, right + 1):
                px = x + .5
                b0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area
                b1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area
                b2 = 1 - b0 - b1
                if b0 < 0 or b1 < 0 or b2 < 0:
                    continue
                iw = b0 * w0 + b1 * w1 + b2 * w2
                attrs = [(b0 * p + b1 * q + b2 * r) / iw for p, q, r in zip(a0, a1, a2)]
                shade(x, y, b0 * z0 + b1 * z1 + b2 * z2, 1 / iw, attrs)


def render(scene, textures):
    width, height = scene['width'] * SCALE, scene['height'] * SCALE
    color = [list(BACKGROUND) for _ in range(width * height)]
    depth = [1e9] * (width * height)
    fog_start, fog_end = scene['fog']
    for layer in scene['layers']:
        tw, th, texels = textures[layer['texture']]
        def shade(x, y, z, w, attrs):
            at = y * width + x
            if z > depth[at] + 1e-6:
                return
            u, v = attrs[0] % 1, attrs[1] % 1
            r, g, b, a = texels[min(th - 1, int(v * th)) * tw + min(tw - 1, int(u * tw))]
            alpha = a / 255 * min(1, max(0, (fog_end - w) / (fog_end - fog_start)))
            if alpha <= 0:
                return
            depth[at] = z
            dst = color[at]
            for i, s in enumerate((r, g, b)):
                dst[i] = dst[i] + (s - dst[i]) * alpha
        v = layer['v']
        raster([v[i:i + 3] for i in range(0, len(v), 3)], width, height, shade)
    for arrow in scene['arrows']:
        rgb = ((arrow['color'] >> 16) & 255, (arrow['color'] >> 8) & 255, arrow['color'] & 255)
        def shade(x, y, z, w, attrs):
            at = y * width + x
            if z > depth[at]:
                return
            depth[at] = z
            light = .55 + .45 * attrs[2]
            color[at] = [min(255, c * light) for c in rgb]
        v = arrow['v']
        raster([v[i:i + 3] for i in range(0, len(v), 3)], width, height, shade)
    return width, height, [int(round(c)) for px in color for c in px]


def main(identifiers):
    subprocess.check_call([sys.executable, str(ROOT / 'tools/firmware/embed_stock_renderer_resources.py')])
    OUT.mkdir(parents=True, exist_ok=True)
    binary = OUT / 'export_exit_road_scene'
    subprocess.check_call(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-O1', *SOURCES, '-lm',
                           '-o', str(binary)], cwd=ROOT)
    result = subprocess.run([str(binary)], input='\n'.join(identifiers) + '\n', capture_output=True,
                            text=True, check=True, cwd=ROOT)
    textures = [read_png(TEXTURES / (name + '_210x153.png')) for name in TEXTURE_NAMES]
    cards = []
    for line in result.stdout.splitlines():
        scene = json.loads(line)
        name = scene['id'] + '.png'
        if scene['ok']:
            write_png(OUT / name, *render(scene, textures))
            body = '<img src="%s" alt="ExitView %s">' % (html.escape(name), html.escape(scene['id']))
            print('rendered', scene['id'])
        else:
            body = '<p>scene refused</p>'
            print('refused', scene['id'])
        cards.append('<figure>%s<figcaption>%s</figcaption></figure>' % (body, html.escape(scene['id'])))
    (OUT / 'index.html').write_text(
        '<!doctype html><meta charset="utf-8"><title>ExitView scenes</title><style>'
        'body{background:#0d1015;color:#e8edf3;font:14px sans-serif;margin:24px}'
        'figure{display:inline-block;margin:0 16px 16px 0}'
        '</style><h1>ExitView scenes from general identifiers</h1>' + ''.join(cards) + '\n')
    print('wrote', OUT / 'index.html')


if __name__ == '__main__':
    main(sys.argv[1:] or DEFAULT_IDENTIFIERS)
