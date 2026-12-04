"""Real service, owner IPC and TCP111; independent AES/AEAD phone vectors.

Fake graphics/decoder executable records the inherited APV1 socket. No HU access.
"""
import os
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

ROOT = Path(__file__).resolve().parents[1]
CONFIG = bytes.fromhex('0142001effe100046742001e01000268ce')
KEY = bytes(range(32))
IV = bytes(range(16, 32))
ID = 18446744073709551615
FRAME = bytes.fromhex('00000003650102')
NON_IDR = bytes.fromhex('000000024101')
MIXED_IDR = bytes.fromhex('00000002091000000003650102')


def exact(sock, n):
    result = b''
    while len(result) < n:
        part = sock.recv(n-len(result))
        assert part, (n, result)
        result += part
    return result


def until(fn, timeout=8):
    deadline = time.monotonic()+timeout
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.03)
    raise AssertionError('Deadline waiting for '+repr(fn))


def exact_eof(sock):
    return sock.recv(128) == b''


def process_exists(pid):
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False


with tempfile.TemporaryDirectory(prefix='cv-rx-') as temp:
    d = Path(temp)
    # Keep Unix pathname below QNX/macOS sun_path limit.
    ipc = '/tmp/cv-receive-test-%d.sock' % os.getpid()
    probe = socket.socket()
    probe.bind(('127.0.0.1', 0))
    port = probe.getsockname()[1]
    probe.close()
    subprocess.run(['sh', str(ROOT/'scripts/build_video_service_host.sh'), str(d/'service'),
                    '-DCV_CONTROL_PATH="'+ipc+'"', '-DVS_SESSION_CONTROL_PORT='+str(port),
                    '-DVS_SERVICE_PID="'+str(d/'pid')+'"',
                    '-DVS_STOP_FILE="'+str(d/'stop')+'"',
                    '-DVS_SERVICE_LOCK="'+str(d/'lock')+'"',
                    '-DVS_DECODER_LOG="'+str(d/'decoder.log')+'"'], check=True,
                   env={**os.environ, 'CARPLAY_VIDEO_MAIN':'0'})
    (d/'carplay_video_auto.enabled').touch()
    (d/'inventory').write_text('displaymanager knows 1 displayables:\n99 background\n')
    (d/'dmdt_capture').write_text('#!/bin/sh\ncat "'+str(d/'inventory')+'"\n')
    (d/'carplay_video_decoder').write_text('''#!/usr/bin/env python3
import os,socket,time,sys
from pathlib import Path
p=Path(__file__).parent
assert '--stream-fd=4' in sys.argv and '--ipc-fd=3' in sys.argv
control=socket.socket(fileno=3); source=socket.socket(fileno=4)
assert source.family==socket.AF_UNIX
source.settimeout(.05); control.setblocking(False)
source.sendall(b'R')
with (p/'starts').open('a') as f:f.write(str(os.getpid())+'\\n')
with (p/(str(os.getpid())+'.apv')).open('wb',buffering=0) as output:
 while True:
  try:
   data=source.recv(65536)
   if not data:break
   output.write(data)
  except socket.timeout:pass
  try:
   control.send(b'P')
   message=control.recv(128)
   if not message:break
   for c in message:
    if c in b'FSC':source.sendall(bytes([c]))
  except BlockingIOError:pass
''')
    for name in ('dmdt_capture', 'carplay_video_decoder'):
        (d/name).chmod(0o755)
    log = (d/'service.log').open('w')
    service = subprocess.Popen([str(d/'service'), str(d)], stdout=log, stderr=log)
    stop = threading.Event()
    java = None
    owner = None
    splash_owner = None
    phone = None
    thread = None
    try:
        until(lambda: Path(ipc).exists())
        assert not Path(ipc+'.main').exists(), 'disabled build must not expose type110'
        symbols = subprocess.check_output(['nm', str(d/'service')], text=True)
        assert '_wvs_start' not in symbols and '_wss_init' not in symbols
        assert b'carplay-wireless-main-receiver=1' not in (d/'service').read_bytes()
        # BT bootstrap owns splash before Java connected, TCP111 or any video.
        splash_owner = socket.socket(socket.AF_UNIX)
        splash_owner.settimeout(3)
        splash_owner.connect(ipc+'.splash')
        java = socket.create_connection(('127.0.0.1', port), 2)
        java.settimeout(2)
        splash_owner.sendall(b'CVR2')
        java.sendall(b'CPMAP3 100-1 0 0\n')
        assert exact(java, 1) == b'A'  # Partial request cannot activate splash.
        splash_owner.sendall(b'\x04'+bytes(107))
        assert exact(splash_owner, 8) == b'CVR2'+bytes(4)
        def presentation_reply(expected):
            java.sendall(b'CPMAP3 100-1 0 0\n')
            return exact(java, 1) == expected
        until(lambda: presentation_reply(b'P'))
        assert not (d/'starts').exists(), 'Splash alone started the video decoder'
        splash_owner.shutdown(socket.SHUT_WR)
        while splash_owner.recv(128): pass
        splash_owner.close(); splash_owner = None
        until(lambda: presentation_reply(b'A'))
        java.sendall(b'CPMAP3 100-1 1 0\n')
        assert exact(java, 1) == b'P', 'Wired intent must use the same presentation status'
        assert not (d/'starts').exists(), 'Wired splash started a decoder without media'
        java.sendall(b'CPMAP3 100-1 0 0\n')
        assert exact(java, 1) == b'A'
        java.close(); java = None
        java = socket.create_connection(('127.0.0.1', port), 2)
        java.settimeout(.5)
        replies = []
        def heartbeat():
            while not stop.is_set():
                try:
                    java.sendall(b'CPMAP3 100-1 1 0 0\n')
                    replies.append(java.recv(1))
                except OSError:
                    return
                stop.wait(.1)
        thread = threading.Thread(target=heartbeat)
        thread.start()

        def request(mode):
            wire = b'CVR2'+bytes([mode, 0])+b'\0\0'
            wire += (bytes([4])+bytes(7)+socket.inet_aton('127.0.0.1')+bytes(12))*2
            wire += struct.pack('<Q', ID)+KEY+IV
            assert len(wire) == 112
            return wire

        def open_stream(mode):
            o = socket.socket(socket.AF_UNIX)
            o.settimeout(4)
            o.connect(ipc)
            # Exercise partial owner requests as well as fragmented phone frames.
            for b in request(mode):
                o.sendall(bytes([b]))
            reply = exact(o, 8)
            assert reply[:5] == b'CVR2\0', reply
            return o, struct.unpack('>H', reply[6:])[0]

        events_seen = []
        def wait_event(o, expected):
            def receive():
                event = exact(o, 1)
                events_seen.append(event)
                return event == expected
            until(receive)

        def packet(kind, body):
            return struct.pack('<I', len(body))+bytes([kind])+bytes(123)+body

        # Independent readiness vector: no TCP allocation, no stream epoch.
        probe = socket.socket(socket.AF_UNIX)
        probe.settimeout(4)
        probe.connect(ipc)
        probe.sendall(b'CVR2\x03'+bytes(107))
        assert exact(probe, 8) == b'CVR2'+bytes(4)
        assert probe.recv(1) == b''
        probe.close()

        # Invalid IPC never creates a usable data stream or replaces an owner.
        malformed = socket.socket(socket.AF_UNIX)
        malformed.settimeout(4)
        malformed.connect(ipc)
        bad_request = bytearray(request(1)); bad_request[4] = 99
        malformed.sendall(bad_request)
        assert exact(malformed, 8)[4] == 2
        while malformed.recv(128): pass
        malformed.close()
        stalled = socket.socket(socket.AF_UNIX)
        stalled.settimeout(4)
        stalled.connect(ipc)
        stalled.sendall(b'CVR2')
        assert stalled.recv(128) == b'X'
        assert stalled.recv(1) == b''
        stalled.close()

        for mode in (1, 2):
            if mode == 2:
                stop.set()
                thread.join(timeout=2)
                java.close()
                java = None
                thread = None
            events_seen.clear()
            owner, data_port = open_stream(mode)
            busy = socket.socket(socket.AF_UNIX)
            busy.settimeout(2)
            busy.connect(ipc)
            assert exact(busy, 8)[4] == 1
            busy.close()
            phone = socket.create_connection(('127.0.0.1', data_port), 3)
            aes = Cipher(algorithms.AES(KEY[:16]), modes.CTR(IV)).encryptor()
            aead_key = HKDF(algorithm=hashes.SHA512(), length=32,
                           salt=b'DataStream-Salt'+str(ID).encode(),
                           info=b'DataStream-Output-Encryption-Key').derive(KEY)
            def video(counter, frame=FRAME):
                if mode == 1:
                    return packet(0, aes.update(frame))
                header = struct.pack('<I', len(frame)+16)+bytes(124)
                return header+ChaCha20Poly1305(aead_key).encrypt(bytes(4)+struct.pack('<Q', counter), frame, header)
            offset_counter = 0
            if mode == 2:
                # Clear codec config / TCP alone must not authorize a display.
                starts = (d/'starts').read_text()
                (d/'inventory').write_text('displaymanager knows 2 displayables:\n99 background\n3 occupied\n')
                phone.sendall(packet(1, CONFIG))
                time.sleep(.6)
                assert (d/'starts').read_text() == starts
                phone.sendall(video(0))
                until(lambda: 'preflight=1 status=0 pass=0' in (d/'service.log').read_text())
                assert (d/'starts').read_text() == starts
                (d/'inventory').write_text('displaymanager knows 1 displayables:\n99 background\n')
                offset_counter = 1
            wait_event(owner, b'I')
            if b'F' not in events_seen:
                wait_event(owner, b'F')
            pid = int((d/'starts').read_text().splitlines()[-1])
            output = d/(str(pid)+'.apv')
            if mode == 2:
                java = socket.create_connection(('127.0.0.1', port), 2)
                java.settimeout(2)
                java.sendall(b'CPMAP3 100-1 0 0\n')
                assert exact(java, 1) == b'V'
                # Versioned Java control: independently read BE64 lease and literal detents.
                java.sendall(b'CPMAP5 100-1 0 0 0 0 0\n')
                status = exact(java, 9)
                assert status[:1] == b'V'
                epoch = struct.unpack('>Q', status[1:])[0]
                assert epoch
                for steps, expected in ((-2, b'++'), (3, b'---')):
                    java.sendall(('CPMAP5 100-1 0 0 0 %d %d\n' % (epoch, steps)).encode())
                    assert exact(java, 9) == status
                    for detent in expected:
                        wait_event(owner, bytes([detent]))
                java.sendall(('CPMAP5 100-1 0 0 0 %d -2\n' % (epoch+1)).encode())
                assert exact(java, 9) == status
            data = (packet(1, CONFIG) if mode == 1 else b'')+video(offset_counter)+video(offset_counter+1)
            for offset in range(0, len(data), 11):
                phone.sendall(data[offset:offset+11])
            expected_config = b'APV1' + bytes(4) + struct.pack('<II', 1, len(CONFIG)) + CONFIG
            expected = expected_config + (struct.pack('<II', 0, len(FRAME)) + FRAME) * 2
            until(lambda: output.exists() and output.read_bytes() == expected)
            if mode == 1:
                until(lambda: replies and replies[-1] == b'V')
            # Child restart keeps cipher state, supplies config, requests fresh IDR.
            os.kill(pid, signal.SIGKILL)
            until(lambda: int((d/'starts').read_text().splitlines()[-1]) != pid)
            wait_event(owner, b'I')
            pid2 = int((d/'starts').read_text().splitlines()[-1])
            # A dependent picture stays gated. The next frame has an AUD before its IDR.
            phone.sendall(video(offset_counter + 2, NON_IDR) + video(offset_counter + 3, MIXED_IDR))
            fresh = d/(str(pid2)+'.apv')
            expected_restart = expected_config + struct.pack('<II', 0, len(MIXED_IDR)) + MIXED_IDR
            until(lambda: fresh.exists() and fresh.read_bytes() == expected_restart)
            if mode == 2:
                # VC stock-map selection (CPMAP6 cluster=0) stops type111 decoding
                # without a restart; selecting CarPlay again relaunches it with an IDR.
                # Each poll is also the session-control heartbeat (3 s idle limit).
                def select(cluster, check):
                    java.sendall(('CPMAP6 100-1 0 0 0 %d 0 0\n' % cluster).encode())
                    exact(java, 9)
                    return check()
                log_text = lambda: (d/'service.log').read_text()
                until(lambda: select(0, lambda: 'reason=stock-map-selected' in log_text()))
                until(lambda: select(0, lambda: not process_exists(pid2)))
                stopped = (d/'starts').read_text()
                for _ in range(4):
                    time.sleep(.2)
                    select(0, lambda: True)
                assert (d/'starts').read_text() == stopped, 'stock map selection relaunched decoder'
                starts_count = lambda: len((d/'starts').read_text().splitlines())
                until(lambda: select(1, lambda: 'decoder-start' in log_text()[log_text().rindex('selection=carplay'):]
                                     if 'selection=carplay' in log_text() else False))
                # The parent's decoder-start log precedes exec and the child's
                # starts-file write. Wait for the actual child, keeping heartbeats.
                until(lambda: select(1, lambda: starts_count() > len(stopped.splitlines())))
                wait_event(owner, b'I')
                select(1, lambda: True)
                damaged = video(offset_counter + 4)
                phone.sendall(damaged[:-1]+bytes([damaged[-1]^1]))
                wait_event(owner, b'X')
                until(lambda: exact_eof(owner))
                java.sendall(b'CPMAP3 100-1 0 0\n')
                assert exact(java, 1) == b'A'
                java.close(); java = None
            else:
                owner.shutdown(socket.SHUT_WR)
                while owner.recv(128):
                    pass
            phone.close(); phone = None
            owner.close(); owner = None
            until(lambda: not process_exists(pid2))
        # An explicit-peer native wired owner starts presentation without Java.
        # The legacy wildcard Java requirement is covered by wired_session_test.
        starts = (d/'starts').read_text()
        owner, data_port = open_stream(1)
        phone = socket.create_connection(('127.0.0.1', data_port), 3)
        aes = Cipher(algorithms.AES(KEY[:16]), modes.CTR(IV)).encryptor()
        phone.sendall(packet(1, CONFIG)+packet(0, aes.update(FRAME)))
        until(lambda: len((d/'starts').read_text().splitlines()) == len(starts.splitlines()) + 1)
        native_pid = int((d/'starts').read_text().splitlines()[-1])
        phone.close(); phone = None
        owner.close(); owner = None
        until(lambda: not process_exists(native_pid))
        assert not list(d.glob('*.endpoint')), 'Service created legacy endpoint'
        assert service.poll() is None
    except BaseException:
        log.flush()
        print((d/'service.log').read_text())
        raise
    finally:
        stop.set()
        if thread: thread.join(timeout=2)
        if java: java.close()
        if owner: owner.close()
        if splash_owner: splash_owner.close()
        if phone: phone.close()
        service.terminate()
        try: service.wait(timeout=8)
        except subprocess.TimeoutExpired: service.kill(); service.wait()
        log.close()
        if Path(ipc).exists(): Path(ipc).unlink()
    assert service.returncode == 0, (d/'service.log').read_text()
print('Video service: owner IPC, AES/AEAD, fragmented TCP, exact private APV1, busy refusal, decoder restart, tamper and teardown PASS')
