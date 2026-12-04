"""Persistent receiver keys: first boot, restart, migration, and failed storage."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='pair-store-test-') as directory:
    binary = Path(directory) / 'test'
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tests/pair_store_identity_test.c'),
                    str(ROOT / 'third_party/monocypher/monocypher.c'),
                    str(ROOT / 'third_party/monocypher/monocypher-ed25519.c'),
                    '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print('Persistent pairing identity: create/reuse, RFC8032 vector, peer retention, failures, QNX fcntl PASS')
