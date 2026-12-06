#!/usr/bin/env python3
"""Embed complete reviewed P5092 resources for the sole renderer deployment.

Local saved firmware only. Generated proprietary bytes stay under build/.
No head-unit access, runtime configuration edits or selectable profiles.
"""
import hashlib
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.extract_p5092_guidance_resources import read_cff, png_dimensions
from tools.firmware.inspect_p5092_kdk_material import decode_material, ARCHIVE_SHA256, MATERIAL_SHA256
from tools.firmware.prepare_stock_kdk_resources import KDX
ROOT = Path(__file__).resolve().parents[2]
EXIT_XML = 'resources/app/au/eu/exitview/exitviewconfig_210x153.evx'
EXIT_SHA256 = 'b518cf7b23dec89aa61e5bf14db25d6e78b5074eaa9c471cfde2492d8b62ebe0'
EXIT_LAYOUT = 'resources/app/au/eu/guidanceview/guidanceview_exitview_328x181.xml'
EXIT_LAYOUT_SHA256 = '37ee165254c452b661700a31980691ed81d5eda1776111694c35720433d8fffd'
# In the order of the CR_EXIT_TEXTURE_* enum (stock_original.h): name, SHA-256,
# PNG dimensions. RoadTexture is empty in the profile, so native draws the road
# in RoadColor 0x222222; RampTexture is that colour throughout.
EXIT_TEXTURES = (
    ('ramp_210x153.png','3354707b5c6714e5d24cb35ec891f1d30fa22474584dd59e54d764c83a8cda98',(64,64)),
    ('dash_210x153.png','fbf8fc4d308856210e5f1afa9dacffe6d504d15ad80eba1e9b1dec7cc45e0de4',(64,64)),
    ('border_210x153.png','e635a0c0b141f24f0eadebb4515d8372ec4b2f33607582b10d2e7ba42ad0217a',(64,64)),
    ('solid_210x153.png','5245ac57ab4122744c12ee2408e2aaf483a4eca092ffbf9435b304fe1e4a5e95',(64,64)),
    ('dashramp_210x153.png','5b1bee0158904f3fe3d4378be6779f4b98e11eace5a68b1549644cca7a524734',(16,64)),
    ('triangle_210x153.png','06b8d4976e523cf8b9cc387c4256093772a3a2605707e6ccaa2d14cfda29897d',(32,128)),
    ('hovlane_210x153.png','2ce080ba405ec2c820b126dd9d4e61622879ecf0c947c46ab977744aa1a753bb',(64,256)),
)
KDK_SHA256 = '673cb605f469931532f2a4e19c17da9d45b5e6ed49d8cdc067b2b44c46f9d073'
GUIDANCE_ARCHIVE = 'resources/app/au/eu/guidanceview/guidanceviewcommon_328x181.cff'
GUIDANCE_SHA256 = '04fd4692ac7ef67c9229152f71a46dc163252a38e2d061348c5223a47a6dab8c'
GUIDANCE_XML = 'resources/app/au/eu/guidanceview/guidanceview_kdk_328x181.xml'
GUIDANCE_XML_SHA256 = '84c6fdd0c37b7b5b3f15c273104b9efda8b41a6024c30dc3850a9d4ea1b3b10f'
ARRIVAL_XML = 'resources/app/au/eu/guidanceview/guidanceview_default_328x181.xml'
ARRIVAL_XML_SHA256 = '98b4b3eb74c223ed5bc665aca81b801cf582b1dde94d60b1171bda1fb9235dcf'
ARRIVALS = (
    ('IT_DESTINATION_REACHED', 'mib_destination.png', 'e405d5ecc4e3d968ef7350fe0e76afca0a2edfdbab7bae82a306215e8a44735a'),
    ('TT_DESTINATION_REACHED_LEFT', 'mib_destination_left.png', '007f528fe10da66f9ef1a26d5ae327d453a4c170143918ffb385ce976cb9e9b0'),
    ('TT_DESTINATION_REACHED_RIGHT', 'mib_destination_right.png', '3045718d465b5c4b98ca5f21dcc9039d909f6d433a8059df3f0831beca59f7fe'),
)
TEXTURE_SHA256 = 'b44af7f06c8b8a88ab887c3637e02933517dca7f5cb2096686f9f20d2c1f9354'
RESOURCES = (('ColorSpecular.mtlbin', 'cr_embedded_specular', MATERIAL_SHA256),
             ('TextureFadeoutLightingBlendingAlphawrite.mtlbin', 'cr_embedded_texture', TEXTURE_SHA256))


def sha(data):
    return hashlib.sha256(data).hexdigest()


def payloads(navigation):
    archive = (navigation / 'Materials/materials.cff').read_bytes()
    xml = (navigation / KDX).read_bytes()
    if sha(archive) != ARCHIVE_SHA256 or sha(xml) != KDK_SHA256:
        raise ValueError('Unsupported original renderer resources')
    members = {e['name']: archive[e['offset']:e['offset'] + e['size']] for e in read_cff(archive)}
    exit_xml = (navigation / EXIT_XML).read_bytes()
    if sha(exit_xml) != EXIT_SHA256:
        raise ValueError('Changed original ExitView profile')
    payloads = [('kdk.xml', 'cr_embedded_kdk', xml),
                ('exitview.evx', 'cr_embedded_exitview', exit_xml)]
    layout = (navigation / EXIT_LAYOUT).read_bytes()
    if sha(layout) != EXIT_LAYOUT_SHA256:
        raise ValueError('Changed original ExitView layout')
    payloads.append(('exitview-layout.xml','cr_embedded_exit_layout',layout))
    for index,(name,expected,dimensions) in enumerate(EXIT_TEXTURES):
        data = (navigation / 'resources/app/au/eu/exitview' / name).read_bytes()
        if sha(data) != expected or png_dimensions(data) != dimensions:
            raise ValueError('Changed original ExitView texture: '+name)
        payloads.append((name,'cr_embedded_exit_texture_%d'%index,data))
    for name, symbol, expected in RESOURCES:
        data = members[name]
        if sha(data) != expected:
            raise ValueError('Changed original material: ' + name)
        decode_material(data)
        payloads.append((name, symbol, data))
    guidance = (navigation / GUIDANCE_ARCHIVE).read_bytes()
    if sha(guidance) != GUIDANCE_SHA256:
        raise ValueError('Unsupported original GuidanceView resources')
    records = {e['name'].lower(): e for e in read_cff(guidance)}
    arrival_xml = (navigation / ARRIVAL_XML).read_bytes()
    if sha(arrival_xml) != ARRIVAL_XML_SHA256:
        raise ValueError('Changed original arrival XML')
    payloads.append(('arrival.xml', 'cr_embedded_arrival_xml', arrival_xml))
    arrival_layout(arrival_xml)
    for index, (kind, name, expected) in enumerate(ARRIVALS):
        entry = records[('bitmapstacker\\' + name).lower()]
        data = guidance[entry['offset']:entry['offset'] + entry['size']]
        if sha(data) != expected:
            raise ValueError('Changed original arrival PNG: ' + name)
        if png_dimensions(data) != arrival_layout(arrival_xml)[2:4]:
            raise ValueError('Arrival artwork must fill its original XML component')
        payloads.append((name, 'cr_embedded_arrival_%d' % index, data))
    config = (navigation / GUIDANCE_XML).read_bytes()
    if sha(config) != GUIDANCE_XML_SHA256:
        raise ValueError('Changed original GuidanceView configuration')
    visibility_parameters(config)
    payloads.append(('guidanceview.xml', 'cr_embedded_guidance', config))
    return payloads


def arrival_layout(data):
    root = ET.fromstring(data)
    component = root.find("./component[@name='bitmapstacker']")
    config = component.find("./drawingconfiguration[@name='bitmap_maincomponent']")
    clip = tuple(int(component.find('position').attrib[k]) for k in ('x', 'y', 'width', 'height'))
    position = config.find('position')
    if position.get('centered') != 'true':
        raise ValueError('Unsupported original arrival anchor')
    for kind, name, _ in ARRIVALS:
        entry = config.find("./maneuver[@type='%s']" % kind)
        if entry is None or entry.get('fg_bitmap') != 'bitmapstacker\\' + name or entry.get('bg_bitmap'):
            raise ValueError('Unsupported original arrival mapping')
    # Original 210x153 artwork at integer-centered XML anchor. No resizing.
    width, height = clip[2:]
    x = clip[0] + int(position.get('x')) - width // 2
    y = clip[1] + int(position.get('y')) - height // 2
    return (x, y, width, height) + clip


def visibility_parameters(data):
    """Read the complete original config at build time, without changing it."""
    root = ET.fromstring(data)
    parameters = root.findall('./blending/parameter')
    if root.tag != 'guidanceviewconfig' or root.get('name') != 'kdk' or len(parameters) != 1:
        raise ValueError('Unsupported GuidanceView blending profile')
    parameter = parameters[0]
    if int(parameter.attrib['dccolor'], 16) != 0:
        raise ValueError('GuidanceView must blend against transparent black')
    values = tuple(int(parameter.attrib[name], 10) for name in ('blendin_time', 'blendout_time'))
    if any(value < 0 or value > 0xffffffff for value in values):
        raise ValueError('GuidanceView duration exceeds its native uint32 clock')
    return values


def verify_binary(binary):
    data = binary.read_bytes()
    report = {}
    for name, _, original in payloads(ROOT / 'local_logs/stock-rgi-20261108/files/navigation'):
        if original not in data:
            raise ValueError('Renderer lacks complete original resource: ' + name)
        report[name] = {'bytes': len(original), 'sha256': sha(original)}
    return report


def prepare(navigation, output):
    originals = payloads(navigation)
    lines = ['/* Generated from complete saved original files; do not edit. */',
             '#ifndef CR_STOCK_EMBEDDED_RESOURCES_H', '#define CR_STOCK_EMBEDDED_RESOURCES_H']
    manifest = {}
    for name, symbol, data in originals:
        lines.append('static const unsigned char ' + symbol + '[] = {')
        lines.extend('    ' + ','.join('0x%02x' % x for x in data[i:i+16]) + ',' for i in range(0, len(data), 16))
        lines.append('};')
        manifest[name] = {'bytes': len(data), 'sha256': sha(data)}
    config = next(data for name, _, data in originals if name == 'guidanceview.xml')
    blend_in, blend_out = visibility_parameters(config)
    lines.extend(['static const cr_stock_visibility_resource_t cr_embedded_visibility = {',
                  '    cr_embedded_guidance, sizeof(cr_embedded_guidance), %du, %du' % (blend_in, blend_out),
                  '};'])
    arrival_xml = next(data for name, _, data in originals if name == 'arrival.xml')
    layout = ', '.join(str(n) for n in arrival_layout(arrival_xml))
    lines.append('static const cr_stock_arrival_resource_t cr_embedded_arrivals[] = {')
    for index in range(len(ARRIVALS)):
        lines.append('    { cr_embedded_arrival_xml, sizeof(cr_embedded_arrival_xml), cr_embedded_arrival_%d, sizeof(cr_embedded_arrival_%d), %s },' %
                     (index, index, layout))
    lines.append('};')
    exit_layout = next(data for name, _, data in originals if name == 'exitview-layout.xml')
    component = ET.fromstring(exit_layout).find("./component[@name='exitview']")
    if component.find('config').get('filename') != 'exitviewconfig_210x153.evx':
        raise ValueError('ExitView layout/profile binding changed')
    rect = ', '.join(component.find('position').get(k) for k in ('x','y','width','height'))
    lines.append('static const cr_stock_exitview_resource_t cr_embedded_exit_resources = {')
    lines.append('    cr_embedded_exit_layout, sizeof(cr_embedded_exit_layout), '+rect+',')
    lines.append('    {')
    for i in range(len(EXIT_TEXTURES)):
        lines.append('        { cr_embedded_exit_texture_%d, sizeof(cr_embedded_exit_texture_%d) },'%(i,i))
    lines.extend(['    }','};'])
    lines.append('#endif')
    output.mkdir(parents=True, exist_ok=True)
    (output / 'stock_embedded_resources.h').write_text('\n'.join(lines) + '\n')
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    return manifest


if __name__ == '__main__':
    report = prepare(ROOT / 'local_logs/stock-rgi-20261108/files/navigation', ROOT / 'build/stock-rgi-resources')
    print('Embedded complete original renderer resources:', ', '.join(report))
