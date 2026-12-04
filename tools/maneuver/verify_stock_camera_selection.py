#!/usr/bin/env python3
"""Verify native area-corner inputs and bounded caller/profile cases locally.

Synthetic area/type/flag/affine inputs; no CarPlay classifier or PSF reader.
"""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera_selection import area_points, selection
from tools.firmware.emulate_p5092_kdk_framing_fields import fields
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'area'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
                    '-fsanitize=address,undefined', '-g',
                    str(ROOT/'tools/maneuver/build_stock_camera_area.c'),
                    str(ROOT/'tools/maneuver/research/stock_camera_anchor.c'),
                    str(ROOT/'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT/'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    identity = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]
    moved = identity[:]; moved[12:15] = [13,-7,3]
    rotated = [math.cos(.4),math.sin(.4),0,0, -math.sin(.4),math.cos(.4),0,0, 0,0,1,0, -30,80,5,1]
    scaled = [.0043,0,0,0, 0,.0043,0,0, 0,0,.0043,0, -1.25,4.5,0,1]
    rectangles = [([12.25,-33.5],[100,0],[0,80]), ([-90.5,18.125],[-20,30],[70,-10]),
                  ([0,0],[0,0],[0,0]), ([1,2],[-100,0],[0,-80]),
                  ([16777216.75,-16777216.25],[5,7],[-3,11]),
                  ([300,-200],[2147483647,0],[0,-2147483648])]
    literal = area_points(elf, [12.25,-33.5], [100,0], [0,80], identity)
    assert literal == [[12.25,-33.5,0],[112.25,-33.5,0],[112.25,46.5,0],[12.25,46.5,0]]
    records = []
    for origin, first, second in rectangles:
        for matrix in (identity,moved,rotated,scaled):
            native = area_points(elf,origin,first,second,matrix)
            values = [*origin,*first,*second,*matrix]
            actual = json.loads(subprocess.check_output([str(binary)],input=(' '.join(map(str,values))+'\n').encode()))
            # JSON decimal precision can round a binary32 value at very large map
            # coordinates: compare after independently restoring binary32 values.
            from tools.firmware.emulate_p5092_kdk_camera_anchor import f32
            actual = [[f32(v) for v in p] for p in actual]
            if actual != native:
                raise ValueError('Area corners differ: %s vs %s'%(actual,native))
            records.append(dict(origin=origin,first=first,second=second,matrix=matrix,points=actual))
    elements = {e.attrib.get('name'):e for e in ET.fromstring((args.resources/'kdk.xml').read_bytes())}
    cfg = dict(viewport=[328,181],CameraScale=float(elements['CameraScale'].attrib['value']))
    for name in ('SingleManeuverPosition','ComplexManeuverPosition','RoundaboutManeuverPosition','ComplexManeuverScaleRange'):
        cfg[name] = list(map(float,elements[name].attrib['value'].split()))
    element = elements['ComplexManeuverBoundary']
    cfg['ComplexManeuverBoundary'] = [[float(element.attrib['x%d'%i]),float(element.attrib['y%d'%i])] for i in range(4)]
    caller_cases = []
    for modified in (False,True):
        inputs = dict(cfg)
        if modified:
            inputs.update(SingleManeuverPosition=[.41,.42],ComplexManeuverPosition=[.63,.64],
                          ComplexManeuverScaleRange=[.8,1.7],viewport=[210,153])
        for complex_flag in (False,True):
            events = selection(elf,inputs,[12.25,34.5],[100,0],[0,80],moved,complex_flag=complex_flag)
            expected = ['anchor','search'] if complex_flag else ['anchor','anchor']
            assert [e['event'] for e in events] == expected
            name = 'ComplexManeuverPosition' if complex_flag else 'SingleManeuverPosition'
            expected_offsets = [(p-.5)*d for p,d in zip(inputs[name],inputs['viewport'])]
            assert max(abs(a-b) for a,b in zip(events[-1]['pixel_offsets'],expected_offsets)) < 1e-4
            if complex_flag:
                expected_points = area_points(elf,[12.25,34.5],[100,0],[0,80],moved)
                assert events[-1]['points'] == expected_points
                assert max(abs(a-b) for a,b in zip(events[-1]['scales'],[inputs['CameraScale'],*inputs['ComplexManeuverScaleRange']])) < 1e-6
                bounds = [[p[0]*inputs['viewport'][0],p[1]*inputs['viewport'][1]] for p in inputs['ComplexManeuverBoundary']]
                assert max(abs(a-b) for p,q in zip(events[-1]['boundary'],bounds) for a,b in zip(p,q)) < 1e-4
            caller_cases.append(dict(modified=modified,complex_flag=complex_flag,events=events))
    # These raw engine values are observed branch guards, not CarPlay enums.
    for raw_type in (0,2,3,4,16,18,19,20):
        for complex_flag in (False,True):
            events = selection(elf,cfg,[12.25,34.5],[100,0],[0,80],identity,
                               raw_type=raw_type,complex_flag=complex_flag)
            if raw_type in (0,4):
                expected = ['anchor','search'] if complex_flag else ['anchor','anchor']
            else:
                expected = ['anchor']
            assert [e['event'] for e in events] == expected
            caller_cases.append(dict(raw_type=raw_type,complex_flag=complex_flag,
                                     external_overrides_absent=True,edge_lookup_unavailable=True,events=events))
    for modified in (False,True):
        inputs = dict(cfg)
        if modified:
            inputs['SingleManeuverPosition'] = [.41,.42]
        for complex_flag in (False,True):
            events = selection(elf,inputs,[0,34.5],[100,0],[0,80],identity,
                               complex_flag=complex_flag)
            assert [e['event'] for e in events] == ['anchor','anchor']
            caller_cases.append(dict(zero_origin_x=True,modified=modified,
                                     complex_flag=complex_flag,events=events))
    report = dict(area_cases=len(records),caller_cases=len(caller_cases),fields=fields(elf),
                  scope=__doc__,areas=records,callers=caller_cases)
    (args.output/'verification.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k in ('area_cases','caller_cases','scope')},indent=2))


if __name__ == '__main__':
    main()
