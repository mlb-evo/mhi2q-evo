#!/usr/bin/env python3
"""Verify full embedded originals and the saved ARM texture material interface.

Local saved firmware and Unicorn only; no head-unit or GPU connections.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.embed_stock_renderer_resources import ROOT, payloads, verify_binary
from tools.firmware.inspect_p5092_kdk_material import decode_material, TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY
from tools.firmware.emulate_p5092_kdk_material import native_decode, RENDER_SYSTEM_SHA256
from tools.firmware.emulate_p5092_kdk_road_material import native_names
from tools.firmware.emulate_p5092_kdk_render_inputs import attributes, check
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    nav = ROOT / 'local_logs/stock-rgi-20261108/files/navigation'
    elf = SavedELF(nav / 'libPathfinderApp.so', PATHFINDER_SHA256)
    renderer = SavedELF(nav / 'libRenderSystem.so', RENDER_SYSTEM_SHA256)
    header = (ROOT / 'build/stock-rgi-resources/stock_embedded_resources.h').read_text()
    report = {'scope': 'Original bytes, native ARM codec/name count and RenderSystem attribute parser; no driver acceptance or GPU pixels.',
              'resources': {}, 'attributes': attributes(renderer)}
    assert renderer.string(0x1BA688) == 's_texture'
    check(renderer, {0x100730: 0xE3A02009, 0x100740: 0xE1DD35D5,
                     0x100744: 0xE2433030, 0x10074C: 0xE3530007})
    report['sampler_prefix_evidence'] = {'prefix': 's_texture', 'prefix_bytes': 9,
        'unit_digit': 9, 'unit_range': [0, 7], 'scope': 'Reviewed native prefix/digit dispatch, not whole program reflection.'}
    for name, symbol, original in payloads(nav):
        literal, = re.findall(r'static const unsigned char ' + symbol + r'\[\] = \{(.*?)\};', header, re.S)
        actual = bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', literal))
        assert actual == original
        item = {'sha256': hashlib.sha256(original).hexdigest(), 'bytes': len(original), 'complete_header_bytes_equal': True}
        if name.endswith('.mtlbin'):
            decoded = decode_material(original)
            for section in decoded['sections']:
                start = section['offset']
                data = original[start + 8:start + section['size']]
                if section['tag'] == TAG_UNIFORM_NAMES:
                    names, count = native_names(elf, data)
                    assert names == decoded['uniform_payload'] + b'\0'
                    assert count == len(decoded['uniforms'])
                elif section['tag'] == TAG_PROGRAM_BINARY:
                    assert native_decode(elf, data) == decoded['program_binary']
            item.update({'uniforms': decoded['uniforms'], 'native_program_bytes_equal': True,
                         'program_bytes': len(decoded['program_binary']),
                         'program_sha256': hashlib.sha256(decoded['program_binary']).hexdigest()})
        report['resources'][name] = item
    report['linked_renderer_resources'] = verify_binary(ROOT / 'build/maneuver_render')
    (args.output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
