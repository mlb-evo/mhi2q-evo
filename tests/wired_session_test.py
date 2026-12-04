"""Actual wired SAP/control -> scoped CVR2 -> AES IPv6 -> APV1 decoder child.
Firmware crypto, native focus, QNX PCM driver and graphics/decoder are explicit host fixtures.
"""
import hashlib
import os
from pathlib import Path
import plistlib
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

ROOT = Path(__file__).resolve().parents[1]
UUID = 'e5f7a68d-7b0f-4305-984b-974f677a150b'
CLUSTER_UUID = '5d91c446-7028-4ab8-a12b-9d9b771c0111'
MASTER = bytes(i ^ 0xa5 for i in range(16))


def until(fn, seconds=6):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = fn()
        if value:
            return value
        time.sleep(.01)
    raise AssertionError('wired session deadline')


def exact(sock, n):
    out = b''
    while len(out) < n:
        chunk = sock.recv(n-len(out))
        assert chunk
        out += chunk
    return out


def backend_free(path):
    with socket.socket(socket.AF_UNIX) as probe:
        probe.settimeout(2)
        probe.connect(path)
        probe.sendall(b'CVR2\x03'+bytes(107))
        return exact(probe, 8)[4] == 0


class Peer:
    def __init__(self, sock):
        self.sock, self.buf, self.sequence = sock, b'', 0
        sock.settimeout(4)

    def read(self):
        while b'\r\n\r\n' not in self.buf:
            part = self.sock.recv(8192)
            assert part, 'unexpected protocol EOF'
            self.buf += part
        header, self.buf = self.buf.split(b'\r\n\r\n', 1)
        lines = header.split(b'\r\n')
        fields = dict(line.split(b': ', 1) for line in lines[1:])
        n = int(fields.get(b'Content-Length', b'0'))
        while len(self.buf) < n:
            part = self.sock.recv(8192)
            assert part
            self.buf += part
        body, self.buf = self.buf[:n], self.buf[n:]
        return lines[0], fields, body

    def request(self, method, value=None, raw=None, expected=200, path='/session'):
        self.sequence += 1
        body = raw if raw is not None else plistlib.dumps(value, fmt=plistlib.FMT_BINARY) if value is not None else b''
        wire = (f'{method} {path} RTSP/1.0\r\nCSeq: {self.sequence}\r\nContent-Length: {len(body)}\r\n\r\n'.encode() + body)
        for at in range(0, len(wire), 17):
            self.sock.sendall(wire[at:at+17])
        line, fields, body = self.read()
        assert line.split()[1] == str(expected).encode(), (line, body)
        assert fields[b'CSeq'] == str(self.sequence).encode()
        return plistlib.loads(body) if body.startswith(b'bplist00') else body

    def reply(self, fields, status=200):
        self.sock.sendall(b'RTSP/1.0 '+str(status).encode()+b' Result\r\nCSeq: '+fields[b'CSeq']+b'\r\nContent-Length: 0\r\n\r\n')

    def reply_unsequenced(self, protocol=b'HTTP/1.1', status=200):
        # Literal phone response from successful HU wireless captures.
        wire = protocol + b' ' + str(status).encode() + b' Result\r\nContent-Length: 0\r\n\r\n'
        for at in range(0, len(wire), 9):
            self.sock.sendall(wire[at:at+9])


def ue(value):
    word = bin(value + 1)[2:]
    return '0' * (len(word) - 1) + word


def ebsp(bits):
    bits += '1'
    bits += '0' * (-len(bits) % 8)
    raw = int(bits, 2).to_bytes(len(bits) // 8, 'big')
    out, zeros = bytearray(), 0
    for b in raw:
        if zeros == 2 and b <= 3:
            out.append(3)
            zeros = 0
        out.append(b)
        zeros = zeros + 1 if b == 0 else 0
    return bytes(out)


sps = b'\x67' + ebsp('010000100000000000011110' + ue(0)*4 + ue(1) + '0' + ue(63) + ue(29) + '1100')
pps = b'\x68' + ebsp(ue(0)*2 + '00' + ue(0)*3 + '000' + ue(0)*3 + '100')
config = b'\x01\x42\x00\x1e\xff\xe1' + struct.pack('>H', len(sps)) + sps + b'\x01' + struct.pack('>H', len(pps)) + pps
frame = bytes.fromhex('00000003650102')
cluster_sps = b'\x67' + ebsp('010000100000000000100000' + ue(0)*4 + ue(1) + '0' + ue(89) + ue(28) + '111' + ue(0)*3 + ue(4) + '0')
cluster_config = b'\x01\x42\x00\x20\xff\xe1' + struct.pack('>H', len(cluster_sps)) + cluster_sps + b'\x01' + struct.pack('>H', len(pps)) + pps

with tempfile.TemporaryDirectory(prefix='wired-session-') as name:
    root = Path(name)
    ipc = '/tmp/cv-wired-session-%d.sock' % os.getpid()
    sources = (ROOT / 'tests/wired_server_sources.list').read_text().split()
    flags = ['-std=c99', '-D_POSIX_C_SOURCE=200809L', '-Wall', '-Wextra', '-Werror', '-pthread',
             '-fsanitize=address,undefined', '-g', '-DCV_CONTROL_PATH="'+ipc+'"']
    # All fd operations are real, then setters report QNX-style positive success.
    shim = root / 'fcntl.o'
    subprocess.run(['cc', '-c', 'tests/positive_fcntl_shim.c', '-o', str(shim)], cwd=ROOT, check=True)
    subprocess.run(['cc', *flags, '-Dfcntl=cp_positive_fcntl', 'tests/wired_server_test.c', *sources,
                    str(shim), '-o', str(root / 'server')], cwd=ROOT, check=True)
    decoder = root / 'wireless_video_decoder'
    decoder.write_text('''#!/usr/bin/env python3
import os,socket
from pathlib import Path
s=socket.socket(fileno=3); s.sendall(b'R')
with (Path(__file__).parent/(str(os.getpid())+'.apv')).open('wb',buffering=0) as f:
 while True:
  data=s.recv(65536)
  if not data:break
  f.write(data)
''')
    decoder.chmod(0o755)
    cluster_decoder = root / 'carplay_video_decoder'
    cluster_decoder.write_text('''#!/usr/bin/env python3
import os,socket
from pathlib import Path
source=socket.socket(fileno=4); control=socket.socket(fileno=3)
source.settimeout(.03); control.setblocking(False)
source.sendall(b'R')
with (Path(__file__).parent/(str(os.getpid())+'.cluster.apv')).open('wb',buffering=0) as output:
 while True:
  try:
   data=source.recv(65536)
   if not data:break
   output.write(data)
  except socket.timeout:pass
  try:
   control.send(b'P')
   data=control.recv(128)
   if not data:break
   for command in data:
    if command in b'FSC':source.sendall(bytes([command]))
  except BlockingIOError:pass
''')
    cluster_decoder.chmod(0o755)
    for filename, content in [('dmdt_capture', '#!/bin/sh\necho "displaymanager knows 1 displayables:"\necho "99 background"\n')]:
        (root / filename).write_text(content)
        (root / filename).chmod(0o755)
    (root / 'carplay_video_auto.enabled').touch()
    probe = socket.socket()
    probe.bind(('127.0.0.1', 0))
    session_port = probe.getsockname()[1]
    probe.close()
    args = ['sh', 'scripts/build_video_service_host.sh', str(root / 'service'), flags[-1],
            '-DVS_MAIN_DECODER_PATH="'+str(decoder)+'"', '-DVS_SESSION_CONTROL_PORT='+str(session_port),
            '-Dfcntl=cp_positive_fcntl', str(shim)]
    for define, filename in [('VS_SERVICE_PID', 'pid'), ('VS_STOP_FILE', 'stop'),
                             ('VS_SERVICE_LOCK', 'lock'), ('VS_DECODER_LOG', 'decoder.log')]:
        args.append('-D'+define+'="'+str(root / filename)+'"')
    subprocess.run(args, cwd=ROOT, env={**os.environ, 'CARPLAY_VIDEO_MAIN': '1'}, check=True)
    subprocess.run(['sh', 'scripts/build_carplay_audio_service_host.sh'], cwd=ROOT, check=True)
    helper = ROOT / 'build/wired-sap-host/helper'
    assert helper.exists(), 'Run scripts/test_wired_sap_session.sh first'
    processes = []
    with (root / 'service.log').open('w') as service_log:
        service = subprocess.Popen([str(root / 'service'), str(root)], stdout=service_log, stderr=service_log)
        try:
            until(lambda: Path(ipc+'.main').exists())
            for cycle in range(2):
                log_path = root / ('server-%d.log' % cycle)
                with log_path.open('w') as log:
                    server = subprocess.Popen([str(root / 'server'), str(helper)], stdin=subprocess.PIPE,
                                              stdout=subprocess.PIPE, stderr=log)
                    processes.append(server)
                    port = int(server.stdout.readline())
                    control = Peer(socket.create_connection(('::1', port), 3))
                    info = control.request('GET', path='/info')
                    assert [display['type'] for display in info['displays']] == [110, 111]
                    assert info['displays'][1]['uuid'] == CLUSTER_UUID
                    control.request('POST', raw=b'\1'+bytes(32), path='/auth-setup')
                    initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3'*16,
                                                        'features': ['altScreen', 'viewAreas'] +
                                                                    (['mainBuffered'] if cycle else [])})
                    # Wired echoes an offered mainBuffered (type 103 is advertised).
                    assert initial['enabledFeatures'] == ['altScreen', 'viewAreas'] + \
                        (['mainBuffered'] if cycle else [])
                    event = Peer(socket.create_connection(('::1', initial['eventPort']), 3))
                    stream_id = (2**64 - 1) if not cycle else 2**32 + 1
                    stream = {'type': 110, 'streamConnectionID': stream_id, 'uuid': UUID}
                    control.request('RECORD')
                    control.request('POST', {'type': 'unknown\ncommand', 'params': {'private': 'DO_NOT_LOG_PARAMETERS'}},
                                    path='/command', expected=200)
                    # Match WLAN compatibility acknowledgements on both channels.
                    for peer in (control, event):
                        for invalid in ({}, {'type': 7}, {'type': 'modesChanged'},
                                        {'type': 'modesChanged', 'params': []},
                                        {'type': 'futureCommandFixture'}):
                            peer.request('POST', invalid, path='/command', expected=200)
                        peer.request('POST', raw=b'not a plist', path='/command', expected=200)
                    control.request('POST', {}, path='/unknown?DO_NOT_LOG_QUERY', expected=404)
                    until(lambda: 'wired_command channel=control type=unknown?command' in log_path.read_text())
                    assert 'DO_NOT_LOG_PARAMETERS' not in log_path.read_text()
                    assert 'DO_NOT_LOG_QUERY' not in log_path.read_text()
                    mode_update = {'type': 'modesChanged', 'params': {
                        'resources': [{'resourceID': 2, 'entity': 1}]}}
                    control.request('POST', mode_update, path='/command')
                    event.request('POST', mode_update, path='/command')
                    for peer in (control, event):
                        for mode in (0, 1, 2, 0xffffffff):
                            peer.request('POST', {'type': 'hidSetInputMode', 'params': {'hidInputMode': mode}}, path='/command')
                        for params in ({}, {'hidInputMode': True}, {'hidInputMode': '1'}, {'hidInputMode': []}):
                            peer.request('POST', {'type': 'hidSetInputMode', 'params': params}, path='/command', expected=400)
                    for channel in ('control', 'event'):
                        until(lambda: f'text_input channel={channel} state=1 accepted=1' in log_path.read_text())
                        until(lambda: f'text_input channel={channel} state=0 accepted=1' in log_path.read_text())
                    for channel in ('control', 'event'):
                        until(lambda: f'modes_changed channel={channel} resources=1 truncated=0' in log_path.read_text())
                    assert log_path.read_text().count('wired_fixture=modes_changed screen=0 audio=1') >= 2

                    control.request('SETUP', {'streams': [dict(stream, type=100)]}, expected=461)
                    control.request('SETUP', {'streams': [dict(stream, type=99)]}, expected=461)
                    malformed = dict(stream)
                    del malformed['streamConnectionID']
                    control.request('SETUP', {'streams': [malformed]}, expected=400)
                    # Real service rollback: first screen prepares, second is busy.
                    with socket.socket(socket.AF_UNIX) as held:
                        held.settimeout(2)
                        held.connect(ipc)
                        address = bytes([6])+bytes(7)+socket.inet_pton(socket.AF_INET6, '::1')
                        request = b'CVR2\x01\x00'+bytes(2)+address*2+struct.pack('<Q', 9)+bytes(48)
                        assert len(request) == 112
                        held.sendall(request)
                        assert exact(held, 8)[4] == 0
                        first = dict(stream, streamConnectionID=stream_id-10)
                        second = dict(stream, type=111, streamConnectionID=stream_id-11,
                                      uuid='5d91c446-7028-4ab8-a12b-9d9b771c0111')
                        # One SETUP contract for both transports: the busy cluster is
                        # refused alone and the accepted main screen is still returned.
                        partial = control.request('SETUP', {'streams': [first, second]})
                        assert [r['type'] for r in partial['streams']] == [110]
                        assert not backend_free(ipc+'.main')
                        control.request('TEARDOWN', {'streams': [{'type': 110}]})
                        until(lambda: backend_free(ipc+'.main'))
                        # Rollback may never steal the pre-existing cluster owner.
                        held.settimeout(.03)
                        try:
                            unexpected = held.recv(1)
                        except socket.timeout:
                            pass
                        else:
                            raise AssertionError(('foreign owner changed', unexpected))
                    until(lambda: backend_free(ipc))
                    for refused in (first, second):
                        control.request('SETUP', {'streams': [refused]}, expected=455)
                    before_legacy = len((root / 'service.log').read_text())
                    with socket.socket(socket.AF_UNIX) as legacy:
                        legacy.settimeout(2)
                        legacy.connect(ipc)
                        wildcard = bytes([4])+bytes(23)
                        legacy.sendall(b'CVR2\x01\x00'+bytes(2)+wildcard*2+struct.pack('<Q', 19)+bytes(48))
                        legacy_reply = exact(legacy, 8)
                        assert legacy_reply[4] == 0
                        legacy_port = int.from_bytes(legacy_reply[6:8], 'big')
                        legacy_phone = socket.create_connection(('127.0.0.1', legacy_port), 3)
                        legacy_cipher = Cipher(algorithms.AES(bytes(16)), modes.CTR(bytes(16))).encryptor()
                        legacy_phone.sendall(struct.pack('<I', len(cluster_config))+b'\1'+bytes(123)+cluster_config+
                                             struct.pack('<I', len(frame))+bytes(124)+legacy_cipher.update(frame))
                        time.sleep(.2)
                        assert 'VS decoder-start' not in (root / 'service.log').read_text()[before_legacy:]
                    assert legacy_phone.recv(1) == b''
                    legacy_phone.close()
                    until(lambda: backend_free(ipc))
                    for reopen in range(2):
                        prior_outputs = {p for p in root.glob('*.apv') if '.cluster.' not in p.name}
                        chosen = dict(stream, streamConnectionID=stream_id-reopen)
                        mixed_audio = {'type': 100, 'audioFormat': 32768, 'audioType': 'media',
                                       'streamConnectionID': 500 + cycle}
                        cluster = {'type': 111, 'uuid': CLUSTER_UUID,
                                   'streamConnectionID': 900 + cycle}
                        requested = [chosen, cluster, mixed_audio] if reopen == 0 else [chosen]
                        cluster_phone = None
                        cluster_views = []
                        cluster_zooms = []
                        def check_event(command):
                            if command['type'] == 'changeMapZoomLevel':
                                assert command['params']['uuid'] == CLUSTER_UUID
                                assert set(command['params']) == {'uuid', 'zoomDirection'}
                                assert type(command['params']['zoomDirection']) is int
                                cluster_zooms.append(command['params']['zoomDirection'])
                            elif command['type'] == 'updateViewArea':
                                assert command['params']['uuid'] == CLUSTER_UUID
                                cluster_views.append(command['params']['viewAreaIndex'])
                            else:
                                assert command['type'] == 'forceKeyFrame'
                                assert command['params']['uuid'] in (UUID, CLUSTER_UUID)
                                if command['params']['uuid'] == CLUSTER_UUID and cluster_phone:
                                    # A fresh IDR is required after the decoder's Ready boundary.
                                    cluster_phone.sendall(header+cluster_cipher.update(frame))
                                    cluster_phone.sendall(header+cluster_cipher.update(frame))
                        reply = control.request('SETUP', {'streams': requested})
                        assert list(reply) == ['streams']
                        assert [r['type'] for r in reply['streams']] == ([110, 111, 100] if reopen == 0 else [110])
                        row = reply['streams'][0]
                        if reopen == 0:
                            audio_row = reply['streams'][2]
                            assert audio_row['dataPort'] == 42106 and audio_row['controlPort'] == 42107
                            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as audio_udp:
                                pcm = bytes.fromhex('1234fffe') * 480
                                audio_udp.sendto(struct.pack('>BBHII', 0x80, 96, 0, 0, 7) + pcm,
                                                 ('::1', audio_row['dataPort']))
                        assert set(row) == {'type', 'dataPort'} and row['type'] == 110
                        control.request('SETUP', {'streams': [dict(chosen, streamConnectionID=3)]}, expected=455)
                        phone = socket.create_connection(('::1', row['dataPort']), 3)
                        derived = [hashlib.sha512((prefix+str(chosen['streamConnectionID'])).encode()+MASTER).digest()[:16]
                                   for prefix in ('AirPlayStreamKey', 'AirPlayStreamIV')]
                        cipher = Cipher(algorithms.AES(derived[0]), modes.CTR(derived[1])).encryptor()
                        wire = struct.pack('<I', len(config))+b'\1'+bytes(123)+config
                        header = struct.pack('<I', len(frame))+bytes(124)
                        wire += header+cipher.update(frame)
                        for at in range(0, len(wire), 13):
                            phone.sendall(wire[at:at+13])
                        if reopen == 0:
                            cluster_row = reply['streams'][1]
                            assert cluster_row == {'type': 111, 'dataPort': 6100}
                            cluster_phone = socket.create_connection(('::1', cluster_row['dataPort']), 3)
                            cluster_keys = [hashlib.sha512((prefix+str(cluster['streamConnectionID'])).encode()+MASTER).digest()[:16]
                                            for prefix in ('AirPlayStreamKey', 'AirPlayStreamIV')]
                            cluster_cipher = Cipher(algorithms.AES(cluster_keys[0]), modes.CTR(cluster_keys[1])).encryptor()
                            cluster_wire = struct.pack('<I', len(cluster_config))+b'\1'+bytes(123)+cluster_config
                            cluster_wire += header+cluster_cipher.update(frame)
                            cluster_wire += header+cluster_cipher.update(frame)
                            for at in range(0, len(cluster_wire), 17):
                                cluster_phone.sendall(cluster_wire[at:at+17])
                        while True:
                            _, fields, body = event.read()
                            command = plistlib.loads(body)
                            check_event(command)
                            event.reply_unsequenced(protocol=b'HTTP/1.1' if cycle == 0 else b'RTSP/1.0')
                            if command == {'type': 'forceKeyFrame', 'params': {'uuid': UUID}}:
                                break
                        # Actual AirPlay Eso_Playback array values (not iAP2 HID bits).
                        for button, value in ((b'N', 5), (b'P', 6)):
                            server.stdin.write(button); server.stdin.flush()
                            reports = []
                            while reports != [value, 0]:
                                line, fields, body = event.read()
                                command = plistlib.loads(body)
                                if command['type'] == 'hidSendReport':
                                    assert command['uuid'] == '80e52f90-d37d-4b89-b6ff-eaf963d83c88'
                                    assert len(command['hidReport']) == 1
                                    reports.append(command['hidReport'][0])
                                    assert reports in ([value], [value, 0]), reports
                                else:
                                    check_event(command)
                                # Hold one input reply back: it arrives after a later UI request.
                                if not (button == b'P' and reports == [value, 0]):
                                    event.reply_unsequenced()
                        server.stdin.write(b'X'); server.stdin.flush()
                        rejected_before = log_path.read_text().count('wired_fixture=command_completed client=7 result=22')
                        server.stdin.write(b'N'); server.stdin.flush()
                        until(lambda: log_path.read_text().count('wired_fixture=command_completed client=7 result=22') == rejected_before+1)
                        server.stdin.write(b'Y'); server.stdin.flush()
                        completed_before_home = log_path.read_text().count('wired_fixture=command_completed')
                        server.stdin.write(b'H')
                        server.stdin.flush()
                        while True:
                            _, fields, body = event.read()
                            command = plistlib.loads(body)
                            if command['type'] == 'requestUI':
                                break
                            check_event(command)
                            event.reply(fields)
                        # UI completes on full write, as on WLAN; replies own nothing.
                        until(lambda: log_path.read_text().count('wired_fixture=command_completed') == completed_before_home+1)
                        ignored_before = log_path.read_text().count('event_response=ignored policy=socket_write cseq=absent')
                        # Late input reply and UI phone errors, numbered or not, are only logged.
                        event.reply_unsequenced(status=503)
                        event.reply_unsequenced(protocol=b'RTSP/1.0', status=503)
                        event.reply(fields, 503)
                        until(lambda: log_path.read_text().count('event_response=ignored policy=socket_write cseq=absent') == ignored_before+2)
                        until(lambda: f'event_response=ignored policy=socket_write cseq={int(fields[b"CSeq"])} status=503' in log_path.read_text())
                        assert log_path.read_text().count('wired_fixture=command_completed') == completed_before_home+1
                        # A VC dial URL uses the same encrypted event path as UI commands.
                        before_url = log_path.read_text().count('wired_fixture=command_completed')
                        server.stdin.write(b'T'); server.stdin.flush()
                        while True:
                            _, url_fields, body = event.read()
                            url_command = plistlib.loads(body)
                            if url_command['type'] == 'requestUI':
                                assert url_command == {'type': 'requestUI',
                                                       'params': {'url': 'tel:+37112345678'}}
                                break
                            check_event(url_command)
                            event.reply(url_fields)
                        until(lambda: log_path.read_text().count('wired_fixture=command_completed') == before_url+1)
                        event.reply(url_fields)
                        # Reproduce the captured changeModes -> unsequenced 200 sequence.
                        completed_before_mode = log_path.read_text().count('wired_fixture=command_completed')
                        server.stdin.write(b'M'); server.stdin.flush()
                        while True:
                            _, mode_fields, body = event.read()
                            mode_command = plistlib.loads(body)
                            if mode_command['type'] == 'changeModes':
                                break
                            check_event(mode_command)
                            event.reply(mode_fields)
                        event.reply_unsequenced()
                        until(lambda: log_path.read_text().count('wired_fixture=command_completed') == completed_before_mode+1)
                        for night in (0, 1):
                            before_night = log_path.read_text().count('wired_fixture=command_completed')
                            server.stdin.write(str(night).encode()); server.stdin.flush()
                            while True:
                                _, night_fields, body = event.read()
                                night_command = plistlib.loads(body)
                                if night_command['type'] == 'setNightMode':
                                    assert night_command == {'type': 'setNightMode', 'params': {'nightMode': bool(night)}}
                                    assert type(night_command['params']['nightMode']) is bool
                                    break
                                check_event(night_command)
                                event.reply(night_fields)
                            event.reply(night_fields, 503 if night else 200)
                            until(lambda: log_path.read_text().count('wired_fixture=command_completed') == before_night + 1)
                        time.sleep(3.1)  # The old implementation killed the session at 3 seconds.
                        assert server.poll() is None
                        control.request('TEARDOWN', {'streams': [dict(chosen, streamConnectionID=123)]}, expected=400)
                        # Selector validation must leave the established lane usable.
                        phone.sendall(header+cipher.update(frame))
                        expected = b'APV1'+bytes(4)+b'\1'+bytes(3)+struct.pack('<I', len(config))+config
                        record = bytes(4)+struct.pack('<I', len(frame))+frame
                        until(lambda: any(p.read_bytes() == expected+record*2
                                          for p in {p for p in root.glob('*.apv') if '.cluster.' not in p.name} - prior_outputs))
                        if reopen == 0:
                            cluster_expected = b'APV1'+bytes(4)+b'\1'+bytes(3)+struct.pack('<I', len(cluster_config))+cluster_config
                            def cluster_complete():
                                for output in root.glob('*.cluster.apv'):
                                    data = output.read_bytes()
                                    count = (len(data) - len(cluster_expected)) // len(record)
                                    if count >= 2 and data == cluster_expected+record*count:
                                        return True
                                return False
                            deadline = time.monotonic() + 6
                            while not cluster_views or not cluster_complete():
                                assert time.monotonic() < deadline, 'cluster IDR/view deadline'
                                if not select.select([event.sock], [], [], .05)[0]:
                                    continue
                                _, fields, body = event.read()
                                check_event(plistlib.loads(body))
                                event.reply(fields)
                            assert cluster_views[0] in (0, 1, 2)  # Existing HMI view may persist across reconnect.
                            # Existing view/menu channel can update a native owner even
                            # with connected=0: renderer ownership stays with CVR2.
                            with socket.create_connection(('127.0.0.1', session_port), 3) as view_control:
                                for view in (0, 1, 2):
                                    view_control.sendall(f'CPMAP3 100-1 0 {view} 0\n'.encode())
                                    assert exact(view_control, 1) == b'V'
                                    deadline = time.monotonic() + 4
                                    while view not in cluster_views:
                                        assert time.monotonic() < deadline
                                        if not select.select([event.sock], [], [], .05)[0]:
                                            continue
                                        _, fields, body = event.read()
                                        check_event(plistlib.loads(body))
                                        event.reply(fields)
                                view_control.sendall(b'CPMAP5 100-1 0 2 0 0 0\n')
                                lease = exact(view_control, 9)
                                assert lease[:1] in (b'V', b'M'), lease
                                epoch = struct.unpack('>Q', lease[1:])[0]
                                assert epoch
                                for steps, expected_zoom in ((-2, [0, 0]), (3, [0, 0, 1, 1, 1])):
                                    view_control.sendall(f'CPMAP5 100-1 0 2 0 {epoch} {steps}\n'.encode())
                                    assert exact(view_control, 9) == lease
                                    deadline = time.monotonic() + 4
                                    while len(cluster_zooms) < len(expected_zoom):
                                        assert time.monotonic() < deadline, 'cluster zoom deadline'
                                        if not select.select([event.sock], [], [], .05)[0]:
                                            continue
                                        _, fields, body = event.read()
                                        check_event(plistlib.loads(body))
                                        event.reply(fields)
                                    assert cluster_zooms == expected_zoom
                            assert set(cluster_views) >= {0, 1, 2}
                            control.request('TEARDOWN', {'streams': [cluster]})
                            assert cluster_phone.recv(1) == b''
                            cluster_phone.close()
                            # Main and audio survive selective cluster teardown.
                            phone.sendall(header+cipher.update(frame))
                            until(lambda: any(p.read_bytes() == expected+record*3
                                              for p in {p for p in root.glob('*.apv') if '.cluster.' not in p.name} - prior_outputs))
                            control.request('SETUP', {'streams': [cluster]}, expected=455)
                        control.request('TEARDOWN', {'streams': [chosen]})
                        assert phone.recv(1) == b''
                        phone.close()
                        if reopen == 0:
                            until(lambda: 'driver_bytes=1920' in log_path.read_text())
                            live_audio = control.request('POST', path='/feedback')['streams']
                            assert [entry['type'] for entry in live_audio] == [100]
                            control.request('TEARDOWN', {'streams': [mixed_audio]})
                        # Crypto identity cannot be reused after a partial teardown.
                        control.request('SETUP', {'streams': [chosen]}, expected=455)
                    control.request('POST', path='/feedback')
                    control.request('TEARDOWN')
                    assert control.sock.recv(1) == b''
                    control.sock.close()
                    event.sock.close()
                    server.wait(timeout=6)
                    assert server.returncode == 0, log_path.read_text()
                    text = log_path.read_text()
                    assert text.count('fake_sap=decrypt') == 1 and text.count('fake_sap=delete') == 1
                    assert 'wired_fixture=command_completed client=7 result=0' in text, text
                    assert 'event_response=matched' not in text, text
            expected = b'APV1'+bytes(4)+b'\1'+bytes(3)+struct.pack('<I', len(config))+config
            record = bytes(4)+struct.pack('<I', len(frame))+frame
            outputs = [p for p in root.glob('*.apv') if '.cluster.' not in p.name]
            cluster_outputs = list(root.glob('*.cluster.apv'))
            cluster_expected = b'APV1'+bytes(4)+b'\1'+bytes(3)+struct.pack('<I', len(cluster_config))+cluster_config
            assert len(cluster_outputs) == 2
            for output in cluster_outputs:
                data = output.read_bytes()
                frames = (len(data) - len(cluster_expected)) // len(record)
                assert frames >= 2 and data == cluster_expected+record*frames
            assert len(outputs) == 4, outputs
            assert sum(p.read_bytes() == expected+record*2 for p in outputs) == 2
            assert sum(p.read_bytes() == expected+record*3 for p in outputs) == 2
        finally:
            for p in processes:
                if p.poll() is None:
                    p.kill()
                    p.wait()
            service.terminate()
            service.wait(timeout=8)
            if sys.exc_info()[0] is not None:
                print((root / 'service.log').read_text()[-8000:])
                for p in root.glob('server-*.log'):
                    print(p.read_text()[-6000:])
            for suffix in ('', '.main', '.splash'):
                Path(ipc+suffix).unlink(missing_ok=True)
print('Wired session: actual SAP, RECORD, CVR2/AES IPv6/APV1, simultaneous main+cluster+audio, cluster view commands, write-completed commands with explicit-CSeq replies only, ignored unnumbered/late replies and changeModes timeout regression, native command replies, selective/full teardown, ID reuse refusal and restart PASS')
