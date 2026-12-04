"""Independent hashlib vectors for synthetic wired master/64-bit stream IDs."""
import hashlib
from pathlib import Path
import subprocess
import sys

exe = Path(sys.argv[1]).resolve()
subprocess.run([str(exe)], check=True)
master = bytes(range(16))
for stream in (0, 1, 77, 2**32 + 1, 2**63, 2**64 - 1):
    expected = [hashlib.sha512((prefix + str(stream)).encode('ascii') + master).digest()[:16].hex()
                for prefix in ('AirPlayStreamKey', 'AirPlayStreamIV')]
    actual = subprocess.check_output([str(exe), str(stream)], text=True).split()
    assert actual == expected, (stream, actual, expected)
print('Wired screen keys: independent SHA512/decimal uint64 vectors passed')
