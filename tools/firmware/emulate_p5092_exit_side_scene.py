#!/usr/bin/env python3
"""Execute ordinary straight lanes alongside dedicated side exits.

Explicit synthetic native descriptors define each lane's branch membership.
Incoming boundaries shared by different exits stop at stage 3; internal branch
boundaries continue to stage 4. Actual model queries, axis/road/marking producers,
route caller and camera-position caller execute. This is geometry evidence for
those supplied relations, not recovery of every relation-preprocessing gate,
CarPlay admission, gore hatching or GPU rendering. No HU connection.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_exit_single_scene import scene, fixture
from tools.firmware.emulate_p5092_exit_axis_layout import bindings, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_exit_center import XML_SHA256


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ('library', 'xml', 'report', 'fixture'):
        p.add_argument(key, type=Path)
    args = p.parse_args()
    elf = SavedELF(args.library, PATHFINDER_SHA256)
    assert hashlib.sha256(args.xml.read_bytes()).hexdigest() == XML_SHA256
    values = {e.attrib['name']: e for e in ET.parse(args.xml).getroot() if 'name' in e.attrib}
    offsets = bindings(elf)
    cases = []
    patterns = [(8, 9), (7, 8), (8, 8, 9), (7, 8, 8), (8, 9, 9), (7, 7, 8),
                (7, 8, 9), (7, 8, 8, 9), (6, 8, 8, 10), (7, 7, 8, 8, 9, 9), (7, 8, 8, 8, 8, 8, 8, 9)]
    for directions in patterns:
        side = directions[0] if directions[0] != 8 else directions[-1]
        for selected in (8, side):
            recommended = sum(1 << i for i, d in enumerate(directions) if d == selected)
            row = scene(elf, offsets, values, 8, len(directions),
                        lane_directions=directions, recommended=recommended)
            cases.append(row)
    args.fixture.write_text(fixture(cases, 'native_side_scenes', Path(__file__).name))
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256,
                                           xml_sha256=XML_SHA256, cases=cases), indent=2) + '\n')
    print('OEM straight/side-exit scenes:', len(cases), 'complete producer and route vectors')


if __name__ == '__main__':
    main()
