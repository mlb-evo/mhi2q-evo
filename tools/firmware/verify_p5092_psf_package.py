#!/usr/bin/env python3
"""Verify a saved map package locally; never execute package contents.

Checks file sizes, observed 512 KiB SHA-1 blocks and manifest byte regions.
These establish internal consistency, not publisher authenticity. Signature
verification and runtime layer selection are deliberately not inferred.
"""
import argparse
import configparser
import hashlib
import json
from pathlib import Path
import re

HASH_BLOCK_BYTES = 512 * 1024
HASH_LINE = re.compile(r'([A-Za-z][A-Za-z0-9]*)\s*=\s*"([^"\r\n]*)"')
SHA1_TEXT = re.compile(r'[0-9a-fA-F]{40}')


def hash_sections(text):
    sections, current = [], None
    for line in text.splitlines():
        if not line.strip():
            continue
        match = HASH_LINE.fullmatch(line.strip())
        if not match:
            raise ValueError('Malformed hashes.txt record')
        key, value = match.groups()
        if key == 'FileName':
            current = {}
            sections.append(current)
        if current is None or key in current:
            raise ValueError('Missing file owner or duplicate hash field')
        current[key] = value
    if not sections:
        raise ValueError('Empty hashes.txt')
    return sections


def verify(directory):
    directory = Path(directory).resolve()
    manifest = json.loads((directory / 'content.pkg').read_text())
    files, names, destinations = [], set(), {}
    for record in hash_sections((directory / 'hashes.txt').read_text()):
        name = record['FileName']
        destination = record.get('Destination', name)
        if name in names or destination in destinations:
            raise ValueError('Duplicate package file')
        names.add(name)
        path = (directory / name).resolve()
        size = int(record['FileSize'])
        if size < 0 or path.stat().st_size != size:
            raise ValueError('File size mismatch: ' + name)
        checks = {key: value for key, value in record.items() if key.startswith('CheckSum')}
        count = (size + HASH_BLOCK_BYTES - 1) // HASH_BLOCK_BYTES
        expected_keys = {'CheckSum' + (str(i) if i else '') for i in range(count)}
        if set(checks) != expected_keys:
            raise ValueError('Missing or unexpected checksum: ' + name)
        sha256 = hashlib.sha256()
        with path.open('rb') as source:
            for i in range(count):
                data = source.read(HASH_BLOCK_BYTES)
                expected = checks['CheckSum' + (str(i) if i else '')]
                if not SHA1_TEXT.fullmatch(expected) or hashlib.sha1(data).hexdigest() != expected.lower():
                    raise ValueError('SHA-1 block mismatch: ' + name + ' block ' + str(i))
                sha256.update(data)
            if source.read(1):
                raise ValueError('File changed during verification: ' + name)
        item = {'name': name, 'destination': destination, 'path': str(path),
                'bytes': size, 'sha1_blocks': count, 'sha256': sha256.hexdigest()}
        files.append(item)
        destinations[destination] = item
    manifest_names = set()
    for entry in manifest['file']:
        name = entry['name']
        if name in manifest_names or name not in destinations:
            raise ValueError('Duplicate or unhashed manifest file: ' + name)
        manifest_names.add(name)
        item = destinations[name]
        path = (directory / entry.get('source', '.') / name).resolve()
        if str(path) != item['path'] or entry['filesize'] != item['bytes']:
            raise ValueError('Manifest path/size mismatch: ' + name)
        region = entry['checksum']
        expected = bytes.fromhex(region['value'])
        offset, length = region['offset'], region['size']
        if offset < 0 or length != len(expected) or offset + length > item['bytes']:
            raise ValueError('Invalid manifest checksum region: ' + name)
        with path.open('rb') as source:
            source.seek(offset)
            if source.read(length) != expected:
                raise ValueError('Manifest checksum region mismatch: ' + name)
        item['manifest_region_equal'] = True
    if set(destinations) != manifest_names | {'content.pkg', 'content.sig'}:
        raise ValueError('Manifest/hash inventory differs')
    signature = configparser.ConfigParser(interpolation=None)
    signature.read(directory / 'content.sig')
    return {'region': manifest['region'], 'countries': manifest['countries'],
            'release': manifest['release'], 'psf_version': manifest['PSF_Detailed_Version'],
            'files': files, 'sha1_blocks': sum(f['sha1_blocks'] for f in files),
            'manifest_regions_equal': len(manifest_names),
            'signature_header': dict(signature['Header']),
            'signature_verified': False,
            'scope': 'Local consistency checks; no authenticity or runtime layer selection claim'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.directory), indent=2))


if __name__ == '__main__':
    main()
