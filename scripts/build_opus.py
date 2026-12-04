#!/usr/bin/env python3
"""Pinned libopus 1.6.1 portable fixed-point build, without SIMD/DNN/assembly."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

p = argparse.ArgumentParser()
p.add_argument('--qnx', action='store_true')
p.add_argument('--sanitize', action='store_true')
p.add_argument('output', type=Path)
a = p.parse_args()
root = Path(__file__).resolve().parents[1]
src = root / 'third_party/opus'
out = a.output.resolve()
out.mkdir(parents=True, exist_ok=True)
cc = '/opt/qnx650/host/linux/x86/usr/bin/arm-unknown-nto-qnx6.5.0eabi-gcc' if a.qnx else os.getenv('CC', 'cc')
ar = '/opt/qnx650/host/linux/x86/usr/bin/arm-unknown-nto-qnx6.5.0eabi-ar' if a.qnx else 'ar'
flags = ['-std=c99', '-O2', '-DOPUS_BUILD', '-DFIXED_POINT', '-DDISABLE_FLOAT_API',
         '-DVAR_ARRAYS', '-I' + str(src / 'include'), '-I' + str(src),
         '-I' + str(src / 'celt'), '-I' + str(src / 'silk'), '-I' + str(src / 'silk/fixed')]
if a.sanitize:
    flags += ['-g', '-fsanitize=address,undefined']
units = []
for file, groups in [('opus_sources.mk', ['OPUS_SOURCES']),
                     ('celt_sources.mk', ['CELT_SOURCES']),
                     ('silk_sources.mk', ['SILK_SOURCES', 'SILK_SOURCES_FIXED'])]:
    content = (src / file).read_text().replace('\\\n', ' ')
    for group in groups:
        match = re.search(r'^' + group + r'\s*=([^\n]+)', content, re.M)
        units.extend(match.group(1).split())
signature = {'compiler': subprocess.check_output([cc, '--version'], text=True).splitlines()[0],
             'flags': flags, 'sources': {str(f.relative_to(src)): hashlib.sha256(f.read_bytes()).hexdigest()
                                        for f in sorted(src.rglob('*')) if f.suffix in ('.c', '.h', '.mk')}}
sig = out / 'build-signature.json'
reuse = sig.exists() and json.loads(sig.read_text()) == signature
objects = []
for unit in units:
    obj = out / (unit.replace('/', '_') + '.o')
    if not reuse or not obj.exists():
        subprocess.run([cc, *flags, '-c', str(src / unit), '-o', str(obj)], check=True)
    objects.append(str(obj))
subprocess.run([ar, 'rcs', str(out / 'libopus.a'), *objects], check=True)
sig.write_text(json.dumps(signature, indent=2) + '\n')
