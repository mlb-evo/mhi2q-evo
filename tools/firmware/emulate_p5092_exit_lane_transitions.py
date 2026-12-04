#!/usr/bin/env python3
"""Execute saved OEM one-to-one lane-group lateral transitions.

Complete single-scene producers run with explicit synthetic prepared-row
entrance/outgoing positions. Count stays constant and width-policy flags are
zero. This does not infer a lane merge, split, newly opening/closing lane,
CarPlay affiliation or camera scheduling. No HU or GPU execution.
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
    for direction in (6, 8, 10):
        for lanes, entrance, outgoing in ((1, 0, 1), (2, 1, 0), (2, -.5, .75), (1, 1.5, -.5)):
            row = scene(elf, offsets, values, direction, lanes, entrance, outgoing)
            row.update(entrance=entrance, outgoing=outgoing)
            cases.append(row)
    # The scene fixture emitter contains no copied whole binary or raw capture.
    data = fixture(cases, 'native_lane_transitions', Path(__file__).name)
    args.fixture.write_text(data)
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256,
                                           xml_sha256=XML_SHA256, cases=cases), indent=2) + '\n')
    print('OEM lane transitions:', len(cases), 'complete road/marking and route-binder vectors')


if __name__ == '__main__':
    main()
