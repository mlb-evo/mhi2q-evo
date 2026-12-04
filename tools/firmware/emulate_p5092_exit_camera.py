#!/usr/bin/env python3
"""Execute saved OEM camera construction and viewport aspect notification.

Synthetic viewport data and a null renderer callback isolate the actual camera
constructor, perspective builder and notification handler. Standard tangent is
an explicit host libm receiver. This is not a GPU or full controller execution.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, OBJECT, INPUT
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_camera import STATIC_MATRICES, PERSPECTIVE, TANF, float_word
from tools.firmware.emulate_p5092_exit_center import XML_SHA256
from tools.firmware.embed_stock_renderer_resources import EXIT_LAYOUT_SHA256

CONSTRUCTOR, NOTIFY = 0x146EB2C, 0x146EA80
ASPECT, PROJECTION = 0x1A8, 0x114
VIEWPORT_WIDTH, VIEWPORT_HEIGHT, VIEWPORT_CHANGED = 0x24, 0x28, 0x38


def inspect(elf, profile):
    xml = profile.read_bytes()
    if hashlib.sha256(xml).hexdigest() != XML_SHA256:
        raise ValueError('Changed original ExitView profile')
    layout = profile.parent.parent / 'guidanceview/guidanceview_exitview_328x181.xml'
    data = layout.read_bytes()
    if hashlib.sha256(data).hexdigest() != EXIT_LAYOUT_SHA256:
        raise ValueError('Changed original ExitView layout')
    component = ET.fromstring(data).find("./component[@name='exitview']")
    rect = {key: int(component.find('position').get(key)) for key in ('x', 'y', 'width', 'height')}
    assert component.find('config').get('filename') == profile.name
    values = {e.get('name'): e.get('value') for e in ET.fromstring(xml)}
    angle = float(values['CameraAngle'])
    assert elf.word(CONSTRUCTOR) == 0xE92D4070 and elf.word(NOTIFY) == 0xE92D4030
    cases = []
    for width, height, changed in ((210, 153, 1), (rect['width'], rect['height'], 1),
                                    (2 * rect['width'], 2 * rect['height'], 1),
                                    (rect['width'], rect['height'], 0)):
        machine = RoadMachine(elf)
        machine.mocks[TANF] = lambda: machine.unary(math.tan)
        machine.execute(STATIC_MATRICES)
        machine.execute(CONSTRUCTOR, OBJECT, 0)  # Null renderer callback only.
        machine.execute(PERSPECTIVE, OBJECT, *map(float_word, (angle, 40, 1000)))
        initial = struct.unpack('<f', machine.u.mem_read(OBJECT + ASPECT, 4))[0]
        assert initial == 1
        machine.words(INPUT + VIEWPORT_WIDTH, width)
        machine.words(INPUT + VIEWPORT_HEIGHT, height)
        machine.u.mem_write(INPUT + VIEWPORT_CHANGED, bytes([changed]))
        machine.execute(NOTIFY, OBJECT, INPUT)
        aspect = struct.unpack('<f', machine.u.mem_read(OBJECT + ASPECT, 4))[0]
        projection = struct.unpack('<16f', machine.u.mem_read(OBJECT + PROJECTION, 64))
        expected = width / height if changed else initial
        assert abs(aspect - expected) < 1e-6
        assert abs(projection[5] / projection[0] - expected) < 1e-6
        cases.append(dict(width=width, height=height, changed=changed,
                          native_aspect=aspect, projection_x=projection[0], projection_y=projection[5]))
    assert cases[1]['projection_x'] == cases[2]['projection_x']
    return dict(library_sha256=elf.sha256, profile_sha256=XML_SHA256,
                layout_sha256=EXIT_LAYOUT_SHA256, component=rect,
                constructor=hex(CONSTRUCTOR), viewport_notification=hex(NOTIFY), cases=cases,
                scope=__doc__, limitations=[
                    'Viewport payload and unused null callback are synthetic',
                    'Full controller/RenderTargetManager traversal and GPU output not executed',
                    '40/1000 near/far are independently recovered common config defaults',
                ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('profile', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = inspect(SavedELF(args.library, PATHFINDER_SHA256), args.profile)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print('OEM ExitView: actual viewport camera aspect, 2x invariance and unchanged-event case passed')


if __name__ == '__main__':
    main()
