#!/usr/bin/env python3
"""Pinned, unmodified FDK 2.0.3, decoder-only static library (host or QNX)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--qnx', action='store_true')
p.add_argument('--sanitize', action='store_true')
p.add_argument('output', type=Path)
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
src = root / 'third_party/fdk-aac'
out = a.output.resolve()
out.mkdir(parents=True, exist_ok=True)
modules = ['libAACdec', 'libArithCoding', 'libDRCdec', 'libSACdec',
           'libSBRdec', 'libMpegTPDec', 'libSYS', 'libFDK', 'libPCMutils']
cc = '/opt/qnx650/host/linux/x86/usr/bin/arm-unknown-nto-qnx6.5.0eabi-g++' if a.qnx else os.getenv('CXX', 'c++')
ar = '/opt/qnx650/host/linux/x86/usr/bin/arm-unknown-nto-qnx6.5.0eabi-ar' if a.qnx else 'ar'
flags = ['-O2', '-fno-exceptions', '-fno-rtti']
if a.sanitize:
    flags += ['-g', '-fsanitize=address']
includes = ['-I' + str(d) for d in sorted(src.glob('*/include'))]
signature = {'compiler': subprocess.check_output([cc, '--version'], text=True).splitlines()[0],
             'flags': flags,
             'sources': {str(p.relative_to(src)): hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in sorted(src.rglob('*')) if p.suffix in ('.cpp', '.h')}}
signature_path = out / 'build-signature.json'
reuse = signature_path.exists() and json.loads(signature_path.read_text()) == signature
objects = []
for module in modules:
    for unit in sorted((src / module / 'src').glob('*.cpp')):
        obj = out / (module + '_' + unit.stem + '.o')
        if not reuse or not obj.exists():
            subprocess.run([cc, *flags, *includes, '-c', str(unit), '-o', str(obj)], check=True)
        objects.append(str(obj))
subprocess.run([ar, 'rcs', str(out / 'libfdk-aac.a'), *objects], check=True)

signature_path.write_text(json.dumps(signature, indent=2)+'\n')
