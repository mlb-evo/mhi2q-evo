"""Real main service lifecycle; synthetic APV1 child, independent phone AEAD.
No HU connection, Screen or OMX. Hardware output is not simulated as proof.
"""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

ROOT = Path(__file__).resolve().parents[1]
SHARED = bytes(range(32))


def until(fn, seconds=8):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if fn():
            return
        time.sleep(.02)
    raise AssertionError('local main service deadline')


def exact(sock, count):
    out = b''
    while len(out) < count:
        part = sock.recv(count - len(out))
        assert part
        out += part
    return out


def ue(value):
    word = bin(value + 1)[2:]
    return '0' * (len(word) - 1) + word


def ebsp(bits):
    bits += '1'
    bits += '0' * (-len(bits) % 8)
    raw = int(bits, 2).to_bytes(len(bits) // 8, 'big')
    out = bytearray()
    zeros = 0
    for byte in raw:
        if zeros == 2 and byte <= 3:
            out.append(3)
            zeros = 0
        out.append(byte)
        zeros = zeros + 1 if byte == 0 else 0
    return bytes(out)


# Literal independent AVC vector: baseline 1024x480, one IDR NAL.
sps = b'\x67' + ebsp('010000100000000000011110' + ue(0)*4 + ue(1) + '0' +
                     ue(63) + ue(29) + '1100')
pps = b'\x68' + ebsp(ue(0)*2 + '00' + ue(0)*3 + '000' + ue(0)*3 + '100')
config = b'\x01\x42\x00\x1e\xff\xe1' + struct.pack('>H', len(sps)) + sps + b'\x01' + struct.pack('>H', len(pps)) + pps
frame = b'\x00\x00\x00\x03\x65\x01\x02'

with tempfile.TemporaryDirectory(prefix='main-recovery-') as name:
    root = Path(name)
    ipc = '/tmp/cv-main-recovery-%d.sock' % os.getpid()
    decoder = root / 'wireless_video_decoder'
    decoder.write_text('''#!/usr/bin/env python3
import os,socket,sys
from pathlib import Path
assert '--stream-fd=3' in sys.argv
s=socket.socket(fileno=3); s.sendall(b'R')
p=Path(__file__).parent/(str(os.getpid())+'.apv')
with p.open('wb',buffering=0) as f:
 while True:
  data=s.recv(65536)
  if not data:break
  f.write(data)
''')
    decoder.chmod(0o755)
    (root / 'carplay_video_decoder').write_text('#!/bin/sh\nexit 0\n')
    (root / 'carplay_video_decoder').chmod(0o755)
    (root / 'dmdt_capture').write_text('#!/bin/sh\necho "displaymanager knows 0 displayables:"\n')
    (root / 'dmdt_capture').chmod(0o755)
    (root / 'carplay_video_auto.enabled').touch()
    probe = socket.socket()
    probe.bind(('127.0.0.1', 0))
    port = probe.getsockname()[1]
    probe.close()
    args = ['sh', str(ROOT / 'scripts/build_video_service_host.sh'), str(root / 'service'),
            '-DCV_CONTROL_PATH="' + ipc + '"',
            '-DVS_MAIN_DECODER_PATH="' + str(decoder) + '"',
            '-DVS_SESSION_CONTROL_PORT=' + str(port)]
    for define, filename in [('VS_SERVICE_PID', 'pid'), ('VS_STOP_FILE', 'stop'),
                             ('VS_SERVICE_LOCK', 'lock'), ('VS_DECODER_LOG', 'decoder.log')]:
        args.append('-D' + define + '="' + str(root / filename) + '"')
    # Execute real fcntl setters before returning QNX-style positive success.
    shim = root / 'fcntl.o'
    subprocess.run(['cc', '-c', str(ROOT / 'tests/positive_fcntl_shim.c'), '-o', str(shim)], check=True)
    args += ['-Dfcntl=cp_positive_fcntl', str(shim)]
    subprocess.run(args, check=True, env={**os.environ, 'CARPLAY_VIDEO_MAIN': '1'})
    with (root / 'service.log').open('w') as log:
        service = subprocess.Popen([str(root / 'service'), str(root)], stdout=log, stderr=log)
        try:
            until(lambda: Path(ipc + '.main').exists())
            for cycle in range(4):
                stream_id = 100 + cycle
                owner = socket.socket(socket.AF_UNIX)
                owner.settimeout(3)
                owner.connect(ipc + '.main')
                wired = cycle >= 2
                address = (bytes([6])+bytes(7)+socket.inet_pton(socket.AF_INET6, '::1') if wired else
                           bytes([4])+bytes(7)+socket.inet_aton('127.0.0.1')+bytes(12))
                request = b'CVR2' + bytes([1 if wired else 2, 0]) + bytes(2)
                request += address * 2 + struct.pack('<Q', stream_id) + SHARED + bytes(16)
                owner.sendall(request)
                reply = exact(owner, 8)
                assert reply[:6] == b'CVR2\x00\x00'
                phone = socket.create_connection(('::1' if wired else '127.0.0.1',
                                                  struct.unpack('>H', reply[6:])[0]), 3)
                key = HKDF(algorithm=hashes.SHA512(), length=32,
                           salt=('DataStream-Salt%d' % stream_id).encode(),
                           info=b'DataStream-Output-Encryption-Key').derive(SHARED)
                if wired:
                    cipher = Cipher(algorithms.AES(SHARED[:16]), modes.CTR(bytes(16))).encryptor()
                    header = struct.pack('<I', len(frame)) + bytes(124)
                    wire = struct.pack('<I', len(config)) + b'\x01' + bytes(123) + config
                    wire += header + cipher.update(frame)
                    # Repeated configuration and keepalive cannot reset AES CTR.
                    wire += struct.pack('<I', len(config)) + b'\x01' + bytes(123) + config
                    wire += bytes(4) + b'\x02' + bytes(123)
                    wire += header + cipher.update(frame)
                    for at in range(0, len(wire), 11): phone.sendall(wire[at:at+11])
                else:
                    header = struct.pack('<I', len(frame) + 16) + bytes(124)
                    encrypted = ChaCha20Poly1305(key).encrypt(bytes(12), frame, header)
                    phone.sendall(struct.pack('<I', len(config)) + b'\x01' + bytes(123) + config + header + encrypted)
                assert exact(owner, 1) == b'I', 'main startup did not request fresh IDR'
                if cycle == 0:
                    owner.settimeout(.1)
                    events = b'I'
                    until_at = time.monotonic() + 6.2
                    while time.monotonic() < until_at:
                        try:
                            events += owner.recv(32)
                        except socket.timeout:
                            pass
                    assert events == b'I' * 5, events  # four startup + one static refresh
                    assert service.poll() is None
                    text = (root / 'service.log').read_text()
                    assert 'video_main_input' in text and 'idrs=1' in text
                    assert 'session_reason=network_idle' not in text
                phone.close()
                owner.settimeout(4)
                # A normal network EOF drains child output and ends this owner.
                events = b''
                while b'E' not in events:
                    events += exact(owner, 1)
                assert b'X' not in events
                while owner.recv(64):
                    pass
                owner.close()
            assert len(list(root.glob('*.apv'))) == 4
            # All bytes reaching the decoder are independent expected plaintext.
            expected = b'APV1'+bytes(4)+b'\x01'+bytes(3)+struct.pack('<I', len(config))+config
            record = bytes(4)+struct.pack('<I', len(frame))+frame
            outputs = [p.read_bytes() for p in root.glob('*.apv')]
            assert sorted(outputs) == sorted([expected+record]*2 + [expected+record*2]*2)
        finally:
            if sys.exc_info()[0] is not None:
                log.flush()
                print((root / 'service.log').read_text()[-10000:])
            service.terminate()
            service.wait(timeout=8)
            for suffix in ('', '.main', '.splash'):
                Path(ipc + suffix).unlink(missing_ok=True)
print('Main service: AES/IPv6 and AEAD/IPv4, continuous cipher across config/keepalive, literal APV1, positive fcntl, static video, EOF/reap/restart PASS')
