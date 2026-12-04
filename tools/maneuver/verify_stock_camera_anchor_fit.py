#!/usr/bin/env python3
"""Compare joint native scale/anchor branch with explicit XML and point fixtures.

Boundary/position/range names are fixture selection, not a maneuver classifier.
Native geometry extraction, alternative cameras and automatic heading stay out.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera_fit import fit
from tools.firmware.emulate_p5092_kdk_framing_fields import fields
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.maneuver.verify_stock_kdk_camera import settings


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'anchor-fit'
    subprocess.run(['cc','-std=c99','-Wall','-Wextra','-Werror','-ffp-contract=off',
                    '-fsanitize=address,undefined','-g',
                    str(ROOT/'tools/maneuver/build_stock_camera_anchor_fit.c'),
                    str(ROOT/'tools/maneuver/research/stock_camera_scale_fit.c'),
                    str(ROOT/'tools/maneuver/research/stock_camera_anchor.c'),
                    str(ROOT/'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT/'src/maneuver_render/stock_resources.c'),'-lm','-o',str(binary)],check=True)
    elf=SavedELF(args.pathfinder,PATHFINDER_SHA256)
    descriptor_fields=fields(elf)
    xml=(args.resources/'kdk.xml').read_bytes()
    cases={'empty':[], 'origin':[[0,0,0]], 'small':[[-30,0,0],[30,0,0]],
           'wide':[[-100,0,0],[100,0,0]], 'huge':[[-500,0,0],[500,0,0]],
           'behind':[[0,-1000,1000]]}
    report=[]
    for profile, position, bounds in [('center',(.5,.5),'1 1.5'),
                                      ('offset',(.6,.4),'.1 3'),
                                      ('reverse',(.36,.64),'.1 3')]:
        tree=ET.fromstring(xml)
        elements={e.attrib.get('name'):e for e in tree}
        elements['ComplexManeuverPosition'].attrib['value']=' '.join(map(str,position))
        elements['ComplexManeuverScaleRange'].attrib['value']=bounds
        folder=args.output/profile;folder.mkdir()
        payload=ET.tostring(tree);(folder/'kdk.xml').write_bytes(payload)
        cfg=settings(payload)
        boundary=elements['ComplexManeuverBoundary']
        polygon=[[float(boundary.attrib['x%d'%i]),float(boundary.attrib['y%d'%i])] for i in range(4)]
        low,high=map(float,bounds.split())
        for yaw in (0,.4,-1.1):
            anchor=[37,-22,0]
            for name, offsets in cases.items():
                points=[[p[k]+anchor[k] for k in range(3)] for p in offsets]
                for clamp in (False,True):
                    native=fit(elf,cfg,328,181,polygon,points,cfg['CameraScale'],low,high,
                               cfg['CameraScale'],clamp,anchor,yaw,position)
                    source='328 181 %d %d %s %s\n%s\n'%(len(points),int(clamp),
                              ' '.join(map(str,anchor)),yaw,'\n'.join(' '.join(map(str,p)) for p in points))
                    actual=json.loads(subprocess.check_output([str(binary),str(folder.resolve()),
                                        'ComplexManeuverBoundary','ComplexManeuverScaleRange',
                                        'ComplexManeuverPosition'],input=source.encode()))
                    scale_error=abs(actual['scale']-native['scale'])
                    pose_error=max(abs(a-b) for key in ('eye','target') for a,b in zip(actual[key],native[key]))
                    if actual['accepted']!=native['accepted'] or scale_error>2e-4 or pose_error>.05:
                        raise ValueError('%s/%s/yaw=%s/clamp=%s C=%s ARM=%s'%(profile,name,yaw,clamp,actual,native))
                    if len(actual['scales']) != len(native['scales']):
                        raise ValueError('Different search trace length')
                    trace_error=max(abs(a-b) for a,b in zip(actual['scales'],native['scales']))
                    if trace_error>2e-4:
                        raise ValueError('Different search trace: %s'%trace_error)
                    report.append(dict(profile=profile,case=name,yaw=yaw,clamp=clamp,
                                       scale_error=scale_error,pose_error=pose_error,trace_error=trace_error,c=actual,native=native))
    result=dict(cases=len(report),maximum_scale_error=max(r['scale_error'] for r in report),
                maximum_pose_error=max(r['pose_error'] for r in report),fields=descriptor_fields,
                scope=__doc__,results=report)
    (args.output/'verification.json').write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({k:v for k,v in result.items() if k not in ('results','fields')},indent=2))


if __name__=='__main__':
    main()
