"""Independent HTTP/RTSP and binary-plist inputs with synthetic SAP only."""
import hashlib
import plistlib
from pathlib import Path
import subprocess
import sys
import tempfile

client, helper = map(lambda p: str(Path(p).resolve()), sys.argv[1:])
base = {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16}
master = bytes(i ^ 0xa5 for i in range(16))
expected = b''.join(hashlib.sha512(prefix + b'77' + master).digest()[:16]
                    for prefix in (b'AirPlayStreamKey', b'AirPlayStreamIV'))
with tempfile.TemporaryDirectory(prefix='wired-control.') as temp:
    path = Path(temp) / 'setup'
    failed_helper = Path(temp) / 'helper-decryptfail'
    failed_helper.symlink_to(helper)
    max_helper = Path(temp) / 'helper-max'
    max_helper.symlink_to(helper)
    count = 0
    def run(mode, value=base, raw=None):
        global count
        count += 1
        body = plistlib.dumps(value, fmt=plistlib.FMT_BINARY) if raw is None else raw
        path.write_bytes(b'SETUP /session RTSP/1.0\r\nCSeq: 2\r\nContent-Length: ' +
                         str(len(body)).encode() + b'\r\n\r\n' + body)
        selected = str(failed_helper) if mode == 'decryptfail' else str(max_helper) if mode == 'max' else helper
        r = subprocess.run([client, selected, str(path), mode], capture_output=True, timeout=10)
        assert r.returncode == 0, (mode, r.stderr.decode(errors='replace'))
        if mode in ('partial', 'replay', 'rtsp', 'keyrevoke', 'max'):
            assert r.stdout == expected, mode
        else:
            assert not r.stdout, mode
        if mode not in ('gate', 'clock', 'idle', 'beforeauth', 'framing', 'cancelpending'):
            assert r.stderr.count(b'fake_sap=create') == 1, mode
            assert r.stderr.count(b'fake_sap=exchange') == 1, mode
            assert r.stderr.count(b'fake_sap=delete') == 1, mode
            decrypts = 1 if mode in ('partial', 'replay', 'rtsp', 'keyrevoke', 'decryptfail', 'max') else 0
            assert r.stderr.count(b'fake_sap=decrypt') == decrypts, mode
    for mode in ('gate', 'clock', 'idle', 'beforeauth', 'framing', 'partial', 'replay',
                 'rtsp', 'staleusb', 'stalecontrol', 'revoked', 'writebound', 'keyrevoke',
                 'inputbound', 'cancelpending', 'decryptfail', 'max', 'presession'):
        run(mode)
    for change in ({'et': 0}, {'et': -1}, {'ekey': b'k' * 15}, {'ekey': 'not-data'},
                   {'eiv': b''}, {'timingPort': 0}, {'timingPort': -1},
                   {'timingPort': 65536}, {'timingPort': 'bad'}, {'features': True},
                   {'features': ['altScreen', 1]}, {'features': {'viewAreas': True}}):
        run('invalid', dict(base, **change))
    run('invalid', {'ekey': base['ekey'], 'eiv': base['eiv']})
    duplicate = plistlib.dumps(dict(base, zz=16), fmt=plistlib.FMT_BINARY)
    assert b'\x52zz' in duplicate
    run('invalid', raw=duplicate.replace(b'\x52zz', b'\x52et'))
    # Shared admission table: a stream SETUP or an unparsable body before the
    # session SETUP is refused with 400 instead of ending the control session.
    run('refused', dict(base, streams=[]))
    run('refused', raw=b'not a plist')
print('Wired control:', count, 'independent request/order/owner/cleanup scenarios passed')
