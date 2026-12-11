"""Independent plistlib vectors across real C manager/Java HMI loopback sockets."""
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    messages = [
        {'item': {'Content-Location': 'https://example.invalid/video.mp4', 'Start-Position-Seconds': 12.5}},
        {'rate': 1.0}, {'time': {'value': 90999, 'timescale': 1000}}, {},
        {'item': {'Content-Location': 'file:///private/unsupported.mp4'}},
    ]
    paths = []
    for i, message in enumerate(messages):
        path = root / str(i)
        path.write_bytes(plistlib.dumps(message, fmt=plistlib.FMT_BINARY)); paths.append(str(path))
    hmi_log = root / 'hmi.log'
    with hmi_log.open('w') as log:
        hmi = subprocess.Popen(sys.argv[2:], stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
        try:
            manager = subprocess.run([sys.argv[1], *paths], capture_output=True, text=True, timeout=25)
            if manager.returncode:
                raise AssertionError(manager.stdout + manager.stderr + hmi_log.read_text())
            assert 'PLAYBACK_MANAGER_PASS' in manager.stdout
            hmi.communicate(b'q', timeout=8)
            if hmi.returncode or 'PLAYBACK_HMI_PASS' not in hmi_log.read_text():
                raise AssertionError(hmi_log.read_text())
        finally:
            if hmi.poll() is None: hmi.kill(); hmi.wait()
    print('Playback CPHB: real manager/Java sockets, deferred ACK, native ID/ms seek, same-ID reopen, socket preemption and Park revoke PASS')
