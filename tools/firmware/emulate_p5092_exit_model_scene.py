#!/usr/bin/env python3
"""Execute stock ExitView scene producers on a natively decoded identifier.

The identifier is decoded and prepared by the actual model code
(emulate_p5092_exit_identifier), so the producers read native rows, events and
direction vectors instead of synthetic descriptors. The stock EVX configuration
is then applied to the same machine and the producers of
emulate_p5092_exit_single_scene run unchanged: prefix and branch axes, route
caller and arrow binder per prepared row, road/marking strips per source and
camera positions per stage. Single maneuvers only (one leg). Local saved
firmware; no HU, GPU or live admission.

Known gaps against the stock scene builder 0x1376524, which these producers
only partly reproduce: it draws strip kinds 0 (+636), 1/2/3/4/8 (+640, via
0x13FFA3C), 7 and 6 (+680), 10 (+684), 9 (+700) and the border (+676), with
UV offsets accumulated along each collection (0x136DBEC/0x136DB34); here
only kinds 0, 7 and the border run, each strip from offset 0. Bifurcation
models (directions 7 and 9 without straight) select other branch axes and
fail the producer's source-count check.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_exit_identifier import (
    run as decode, OBJECT, MODEL_OFFSET, DESCRIPTOR_OFFSET, DIRECTION_VECTOR, PREPARED_VECTOR,
    PREPARED_BYTES, MAX_RECORDS, NATIVE_SUCCESS)
from tools.firmware.emulate_p5092_exit_axis_layout import apply_config, bindings, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_exit_single_scene import typed_config, produce
from tools.firmware.emulate_p5092_exit_center import XML_SHA256

DIRECTION_BYTES = 4


def _vector(m, address, size):
    begin, end = m.read_words(address, 2)
    if end < begin or (end - begin) % size or end - begin > MAX_RECORDS * size:
        raise ValueError('Malformed native vector')
    return list(range(begin, end, size))


def run(elf, offsets, values, identifier):
    """Returns the decoded rows and the native scene, or only the decoder
    result when the identifier does not decode."""
    out = {}

    def scene(m, result):
        if result != NATIVE_SUCCESS:
            return result
        model = OBJECT + MODEL_OFFSET
        descriptor = model + DESCRIPTOR_OFFSET
        if m.read_words(descriptor, 1)[0]:
            raise ValueError('Linked maneuvers are not supported')
        apply_config(m, offsets, values)
        typed_config(m, offsets, values)
        choices = [m.read_words(at, 1)[0]
                   for at in _vector(m, descriptor + DIRECTION_VECTOR, DIRECTION_BYTES)]
        rows = _vector(m, model + PREPARED_VECTOR, PREPARED_BYTES)
        out.update(produce(m, choices, rows))
        out['choices'] = choices
        return result

    state = decode(elf, identifier, full=True, after=scene)
    row = dict(identifier=identifier, result=state['result'])
    if state['result'] == NATIVE_SUCCESS:
        row.update(prepared=state['prepared'][0], **out)
    return row


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('library', type=Path)
    p.add_argument('xml', type=Path)
    p.add_argument('identifiers', nargs='+')
    args = p.parse_args()
    elf = SavedELF(args.library, PATHFINDER_SHA256)
    assert hashlib.sha256(args.xml.read_bytes()).hexdigest() == XML_SHA256
    values = {e.attrib['name']: e for e in ET.parse(args.xml).getroot() if 'name' in e.attrib}
    offsets = bindings(elf)
    for identifier in args.identifiers:
        print(json.dumps(run(elf, offsets, values, identifier)))


if __name__ == '__main__':
    main()
