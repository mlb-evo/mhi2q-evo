#!/usr/bin/env python3
"""Build a local ExitView gallery from production C meshes and original PNGs.

No network, HU or original PVR shader execution. Browser lighting is diagnostic.
Straight and single exits use the complete constant-lane scene compiler.
Bifurcation and linked cards are compositions of verified primitives.
"""
import base64
import hashlib
from html.parser import HTMLParser
import json
import math
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build/exitview-preview'
RESOURCE = ROOT / 'local_logs/stock-rgi-20261108/files/navigation/resources/app/au/eu/exitview'
CHROME = Path('/Applications/Google Chrome.app/Contents/MacOS/Google Chrome')
TEXTURES = {
    'road': '3354707b5c6714e5d24cb35ec891f1d30fa22474584dd59e54d764c83a8cda98',
    'dash': 'fbf8fc4d308856210e5f1afa9dacffe6d504d15ad80eba1e9b1dec7cc45e0de4',
    'border': 'e635a0c0b141f24f0eadebb4515d8372ec4b2f33607582b10d2e7ba42ad0217a',
}


class Results(HTMLParser):
    def __init__(self):
        super().__init__()
        self.inside = False
        self.parts = []

    def handle_starttag(self, tag, attrs):
        if tag == 'script':
            self.inside = dict(attrs).get('id') == 'render-results'

    def handle_endtag(self, tag):
        if tag == 'script':
            self.inside = False

    def handle_data(self, data):
        if self.inside:
            self.parts.append(data)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / 'verification.json').unlink(missing_ok=True)
    assert hashlib.sha256((RESOURCE / 'exitviewconfig_210x153.evx').read_bytes()).hexdigest() == (
        'b518cf7b23dec89aa61e5bf14db25d6e78b5074eaa9c471cfde2492d8b62ebe0')
    sources = ['tools/maneuver/export_exitview_preview.c'] + [
        'src/maneuver_render/' + name + '.c' for name in (
            'stock_exit_scene', 'stock_exitview', 'stock_exit_axis', 'stock_exit_curve', 'stock_exit_strip',
            'stock_resources', 'stock_material', 'stock_kdk_camera', 'stock_kdk_arrow',
            'stock_kdk_geometry', 'stock_kdk_crossing', 'stock_kdk_offset')]
    sources.extend(['src/common/async_log.c', 'src/common/navigation/scene_decision.c',
                    'src/carplay_manager/navigation/view_selection.c'])
    subprocess.run(['cc', '-std=c99', '-D_DEFAULT_SOURCE', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-g', *sources, '-lm', '-pthread',
                    '-o', str(OUT / 'export')], cwd=ROOT, check=True)
    subprocess.run([str(OUT / 'export'), str(RESOURCE), str(OUT / 'scenes.json')], check=True)
    data = json.loads((OUT / 'scenes.json').read_text())
    assert len(data['scenes']) == 22
    assert all(map(math.isfinite, [data['ambient'], *data['fog'], *data['light']]))
    for scene in data['scenes']:
        assert len(scene['mvp']) == 16 and all(map(math.isfinite, scene['mvp']))
        assert scene['meshes']
        for mesh in scene['meshes']:
            n = len(mesh['positions']) // 3
            assert n and len(mesh['positions']) == 3 * n
            assert all(map(math.isfinite, mesh['positions']))
            assert mesh['indices'] and len(mesh['indices']) % 3 == 0
            assert min(mesh['indices']) >= 0 and max(mesh['indices']) < n
            if mesh['texture'] >= 0:
                assert len(mesh['uv']) == 2 * n and all(map(math.isfinite, mesh['uv']))
            else:
                assert len(mesh['normals']) == 3 * n and all(map(math.isfinite, mesh['normals']))
        if scene['status'] in ('production', 'single', 'transition'):
            assert scene['laneOrigins'] and all(map(math.isfinite, scene['laneOrigins']))
            layers = sum(mesh['texture'] >= 0 for mesh in scene['meshes'])
            assert layers == (10 if scene['productionLanes'] == 1 else 15)
        if scene['status'] == 'side':
            directions = scene['laneDirections']
            assert len(directions) == scene['productionLanes']
            assert 8 in directions and any(d != 8 for d in directions)
            groups = sorted(set(directions))
            assert len(groups) in (2, 3) and directions == sorted(directions)
            layers = sum(mesh['texture'] >= 0 for mesh in scene['meshes'])
            assert layers == 9 + sum(4 if directions.count(d) == 1 else 6 for d in groups)
        if scene['status'] == 'lane-layout':
            assert (scene['entranceLanes'], scene['outgoingLanes']) in ((2, 3), (3, 2))
            assert scene['arrowCount'] == 3 and scene['liveAdmission'] is False
            assert sum(mesh['texture'] >= 0 for mesh in scene['meshes']) == 15
        if scene['status'] == 'shared':
            assert scene['productionLanes'] == 2 and scene['arrowCount'] == 3
            assert scene['laneDirections'] == [8, 8]
            assert sum(d != 0 for d in scene['laneSecondary']) == 1
            assert set(scene['laneSecondary']) in ({0, 6}, {0, 10})
            assert sum(mesh['texture'] >= 0 for mesh in scene['meshes']) == 19
        if scene['status'] == 'transition':
            assert scene['laneOrigins'][0] != scene['laneOrigins'][1]
        if scene['status'] == 'production':
            assert abs(scene['productionShaftTip'][0] - 138.1883544921875) < .0001
            assert abs(scene['productionShaftTip'][1] - 163.59536743164062) < .0001
    textures = []
    for name, expected in TEXTURES.items():
        raw = (RESOURCE / (name + '_210x153.png')).read_bytes()
        assert hashlib.sha256(raw).hexdigest() == expected
        textures.append('data:image/png;base64,' + base64.b64encode(raw).decode('ascii'))
    template = (ROOT / 'tools/maneuver/exitview_preview.html').read_text()
    html = template.replace('__SCENES__', json.dumps(data, ensure_ascii=False)).replace(
        '__TEXTURES__', json.dumps(textures))
    (OUT / 'index.html').write_text(html)
    if not CHROME.is_file():
        raise RuntimeError('Gallery HTML prepared; local Chrome is required for PNG export')
    gallery_height = 240 + ((len(data['scenes']) + 1) // 2) * 480
    with tempfile.TemporaryDirectory(prefix='exitview-chrome-') as profile:
        with (OUT / 'render-dom.html').open('w') as dom, (OUT / 'chrome.log').open('w') as log:
            subprocess.run([str(CHROME), '--headless=new', '--no-first-run',
                            '--no-default-browser-check', '--disable-background-networking',
                            '--disable-component-update', '--disable-sync', '--disable-breakpad',
                            '--disable-default-apps', '--disable-extensions', '--disable-background-mode',
                            '--host-resolver-rules=MAP * ~NOTFOUND', '--use-gl=angle',
                            '--use-angle=swiftshader', '--enable-unsafe-swiftshader',
                            '--hide-scrollbars', '--force-device-scale-factor=1',
                            '--user-data-dir=' + profile, '--window-size=1440,%d' % gallery_height,
                            '--virtual-time-budget=5000', '--dump-dom',
                            '--screenshot=' + str(OUT / 'gallery.png'),
                            (OUT / 'index.html').as_uri()], stdout=dom, stderr=log,
                           check=True, timeout=90)
    parser = Results()
    parser.feed((OUT / 'render-dom.html').read_text())
    if not parser.parts:
        raise RuntimeError('No verified rendered frames; inspect build/exitview-preview/render-dom.html')
    results = json.loads(''.join(parser.parts))
    assert len(results) == 22
    for item in results:
        for key, suffix in (('png', '-2x.png'), ('native', '-328x153.png')):
            raw = base64.b64decode(item.pop(key).split(',', 1)[1], validate=True)
            assert raw.startswith(b'\x89PNG\r\n\x1a\n')
            (OUT / (item['id'] + suffix)).write_bytes(raw)
    report = dict(scenes=results, textures=TEXTURES,
                  geometry_sources={p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest()
                                    for p in sources},
                  viewer_sources={p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest()
                                  for p in ('tools/maneuver/preview_exitview.py',
                                            'tools/maneuver/exitview_preview.html')},
                  pixel_equivalence_to_mmi=False, lighting='diagnostic browser shader',
                  complex_scenes='bifurcation/linked compositions; single exits use complete constant-lane compiler')
    (OUT / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print('ExitView gallery: twenty-two rendered frames, C meshes and original PNGs verified')
    print(OUT / 'gallery.png')


if __name__ == '__main__':
    main()
