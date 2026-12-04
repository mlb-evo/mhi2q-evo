#!/usr/bin/env python3
"""Extract the original ColorSpecular material from a saved P5092 app.img.

No mounting, head-unit access or shader execution. Decode the observed sections
using the rolling XOR routine recovered from the saved loader.
The archive's v3 directory and member hashes/ranges are validated before export.
"""

import argparse
import hashlib
import json
from pathlib import Path
import sys
import struct

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_audi_connect_image import Image
from tools.firmware.extract_p5092_guidance_resources import read_cff

ARCHIVE_PATH = 'navigation/Materials/materials.cff'
ARCHIVE_SHA256 = 'a852e68f6552dc7fa31446106ac0feb68a6e2e1cdcba57d7714a026220c76a79'
MATERIAL_NAME = 'ColorSpecular.mtlbin'
MATERIAL_SHA256 = 'f489e891566834e6cbe76482d86aeea3eb058c712aefd68df50968d2a80d6b9f'

ROAD_MATERIAL_SHA256 = 'e5d37746aeb69c749bfed8242df9bbe6d265425f17e5019a6d57d67a8c8d1f3a'

SECTION_HEADER = struct.Struct('<II')
TAG_VERSION = 0
TAG_UNIFORM_NAMES = 4
TAG_BINARY_FORMAT = 6
TAG_PROGRAM_BINARY = 8
XOR_INITIAL_STATE = 0x89
BYTE_MASK = 0xFF


def decode_payload(payload):
    state = XOR_INITIAL_STATE
    result = bytearray()
    for value in payload:
        plain = value ^ state
        result.append(plain)
        state = (state + plain + 1) & BYTE_MASK
    return bytes(result)


def decode_material(data):
    sections, values, cursor = [], {}, 0
    known = {TAG_VERSION, TAG_UNIFORM_NAMES, TAG_BINARY_FORMAT, TAG_PROGRAM_BINARY}
    while cursor < len(data):
        if cursor + SECTION_HEADER.size > len(data):
            raise ValueError('Truncated material section header')
        tag, size = SECTION_HEADER.unpack_from(data, cursor)
        if size < SECTION_HEADER.size or size > len(data) - cursor:
            raise ValueError('Invalid material section size')
        if tag not in known or tag in values:
            raise ValueError('Unsupported or duplicate material section')
        raw = data[cursor + SECTION_HEADER.size:cursor + size]
        decoded = decode_payload(raw) if tag in (TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY) else raw
        values[tag] = decoded
        sections.append({'tag': tag, 'offset': cursor, 'size': size,
                         'payload_size': len(raw), 'decoded_sha256': hashlib.sha256(decoded).hexdigest()})
        cursor += size
    if set(values) != known:
        raise ValueError('Missing required material section')
    if len(values[TAG_BINARY_FORMAT]) != struct.calcsize('<I'):
        raise ValueError('Invalid binary format section')
    version = values[TAG_VERSION].rstrip(b'\0').decode('ascii')
    names = values[TAG_UNIFORM_NAMES]
    if not version or not names:
        raise ValueError('Invalid version or empty uniform table')
    # Native 0x854c6c allocates payload_size+1 and appends a decoded NUL.
    # ColorFadeoutLighting relies on that byte for its last name.
    uniforms = [name.decode('ascii') for name in names.rstrip(b'\0').split(b'\0')]
    if not all(uniforms) or len(set(uniforms)) != len(uniforms):
        raise ValueError('Empty or duplicate uniform name')
    return {'version': version, 'binary_format': struct.unpack('<I', values[TAG_BINARY_FORMAT])[0],
            'uniforms': uniforms, 'program_binary': values[TAG_PROGRAM_BINARY],
            'uniform_payload': names, 'sections': sections}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    image = Image(args.image)
    try:
        inode = next(info for path, info in image.walk() if path == ARCHIVE_PATH)
        data = image.data(inode)
    finally:
        image.file.close()
    if hashlib.sha256(data).hexdigest() != ARCHIVE_SHA256:
        raise ValueError('Unsupported stock material archive')
    entries = read_cff(data)
    member, = [entry for entry in entries if entry['name'] == MATERIAL_NAME]
    material = data[member['offset']:member['offset'] + member['size']]
    if hashlib.sha256(material).hexdigest() != MATERIAL_SHA256:
        raise ValueError('Unsupported ColorSpecular payload')
    decoded = decode_material(material)
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'materials.cff').write_bytes(data)
    (args.output / MATERIAL_NAME).write_bytes(material)
    (args.output / 'ColorSpecular.program.bin').write_bytes(decoded.pop('program_binary'))
    (args.output / 'ColorSpecular.uniforms.bin').write_bytes(decoded.pop('uniform_payload'))
    (args.output / 'material.json').write_text(json.dumps({
        'image': str(args.image.resolve()), 'archive': ARCHIVE_PATH, 'archive_sha256': ARCHIVE_SHA256,
        'members': entries, 'selected': member, 'decoded': decoded,
        'scope': 'Decoded original uniform table and opaque program binary; no recovered GLSL, GPU execution or final appearance claim.'
    }, indent=2) + '\n')
    print(len(entries), 'validated CFF v3 members;', MATERIAL_NAME, len(material), 'bytes')
    print('Version', decoded['version'], 'binary format', hex(decoded['binary_format']), decoded['uniforms'])


if __name__ == '__main__':
    main()
