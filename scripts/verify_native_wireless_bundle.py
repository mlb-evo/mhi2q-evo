#!/usr/bin/env python3
"""Verify a native wireless bundle against its retained LOCAL SHA-256 index. No transport."""
import argparse
import hashlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = ROOT / 'build/p5092-native-wireless'


def sha(path):
    if not path.is_file() or path.is_symlink():
        raise ValueError('Missing/nonregular file: ' + path.name)
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(folder, expected=BUNDLE):
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError('Invalid bundle directory')
    lines = (expected / 'SHA256SUMS').read_text().splitlines()
    for line in lines:
        digest, name = line.split('  ', 1)
        if Path(name).name != name or sha(folder / name) != digest:
            raise ValueError('Bundle SHA-256 mismatch: ' + name)
    if (folder / 'SHA256SUMS').read_bytes() != (expected / 'SHA256SUMS').read_bytes():
        raise ValueError('Checksum index differs from retained local bundle')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    args = parser.parse_args()
    verify(args.folder)
    print('Local SHA-256 bundle verification: PASS')
