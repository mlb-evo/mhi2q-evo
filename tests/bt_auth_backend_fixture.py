#!/usr/bin/python3
import sys
import time
arg = sys.argv[1]
if arg.startswith('02'):
    sys.exit(77)
if arg.startswith('03'):
    time.sleep(40)
if arg.startswith('01'):
    sys.stdout.buffer.write(b'not a helper frame')
else:
    data = b'abc' if arg == 'certificate' else b'x'*128
    sys.stdout.buffer.write(b'MFI1'+len(data).to_bytes(4,'big')+data)
