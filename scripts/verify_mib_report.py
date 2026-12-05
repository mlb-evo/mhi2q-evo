#!/usr/bin/env python3
"""Verify an installer readback.report brought back from the SD card. No transport.

The report lists the cksum of every installed target as read on the unit. It
must match the retained bundle that ran: its token, mode and full-file bytes.
"""
import argparse
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import single_profile_bundle as single
from verify_native_wireless_readback import verify


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('report', type=Path)
    parser.add_argument('bundle', type=Path, help='the SD bundle (mod/mhi2q-evo) that wrote the report')
    parser.add_argument('--mode', choices=('install', 'restore'), required=True)
    args = parser.parse_args()
    verify(args.bundle, expected=args.bundle)
    single.verify_report(args.report, args.mode, args.bundle,
                         lambda data: subprocess.check_output(['cksum'], input=data).decode())
    print('Installed files match the bundle (%s): PASS' % args.mode)


if __name__ == '__main__':
    main()
