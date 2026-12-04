#!/usr/bin/env python3
"""Embed exact reviewed full SI configuration for process-local launch admission."""
import argparse
from pathlib import Path


def generate(source):
    raw = source.read_bytes()
    return ('/* Reviewed full configuration; never written at runtime. */\n'
            'static const unsigned char si_managed_profile[] = {\n' +
            '\n'.join('    ' + ', '.join('0x%02x' % b for b in raw[at:at + 16]) + ','
                      for at in range(0, len(raw), 16)) + '\n};\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.source))
