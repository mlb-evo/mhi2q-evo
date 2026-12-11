"""Actual USB SAP/control -> PCM IPC -> IPv6 RTP -> PCM driver boundary.
Only MFi firmware calls, native focus/COMM and QNX driver are explicit fixtures.
"""
import os
from pathlib import Path
import plistlib
import re
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time


def until(check, seconds=5):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(.01)
    raise AssertionError('wired audio test deadline')


class Peer:
    def __init__(self, sock):
        self.sock, self.seq, self.buf = sock, 0, b''
        sock.settimeout(5)

    def send(self, method, value=None, raw=None, path='/session'):
        self.seq += 1
        body = raw if raw is not None else plistlib.dumps(value, fmt=plistlib.FMT_BINARY) if value is not None else b''
        self.sock.sendall((f'{method} {path} RTSP/1.0\r\nCSeq: {self.seq}\r\nContent-Length: {len(body)}\r\n\r\n').encode() + body)

    def read(self, expected=200):
        while b'\r\n\r\n' not in self.buf:
            more = self.sock.recv(8192)
            assert more, 'unexpected EOF'
            self.buf += more
        head, self.buf = self.buf.split(b'\r\n\r\n', 1)
        lines = head.split(b'\r\n')
        fields = dict(line.split(b': ', 1) for line in lines[1:])
        size = int(fields[b'Content-Length'])
        while len(self.buf) < size:
            more = self.sock.recv(8192)
            assert more, "unexpected EOF in response body"
            self.buf += more
        body, self.buf = self.buf[:size], self.buf[size:]
        assert int(lines[0].split()[1]) == expected, (head, body)
        return plistlib.loads(body) if body.startswith(b'bplist') else body

    def request(self, method, value=None, expected=200, **kw):
        self.send(method, value, **kw)
        return self.read(expected)


def run(binary, helper, folder, label, failure=None, selector='media'):
    path = folder / (label + '.log')
    with path.open('w') as log:
        env = dict(os.environ)
        if failure and failure.startswith('WAI_'):
            env[failure] = '1'
        p = subprocess.Popen([binary, helper], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, env=env)
        control = event = held = None
        def text():
            return path.read_text()
        def command(value):
            p.stdin.write(value.encode())
            p.stdin.flush()
            time.sleep(.03)
        try:
            port = int(p.stdout.readline())
            control = Peer(socket.create_connection(('::1', port), 3))
            control.request('POST', raw=b'\1' + bytes(32), path='/auth-setup')
            initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16})
            assert initial['eventPort'] == 5001 and initial['timingPort'] == 6020
            event = socket.create_connection(('::1', initial['eventPort']), 3)
            main = {'type': 100, 'audioFormat': 32768, 'streamConnectionID': 71, 'dataPort': 0, 'controlPort': 0}
            if selector is not None:
                main['audioType'] = selector
            alt = {'type': 101, 'audioFormat': 16, 'audioType': 'default', 'streamConnectionID': 72}
            if selector == 'compatibility':
                alt['audioType'] = selector
            control.request('RECORD')
            command('D')
            if failure == 'bind':
                held = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
                held.bind(('::1', 42106))
            control.send('SETUP', {'streams': [main, alt]})
            if failure == 'cancel':
                assert not select.select([control.sock], [], [], .15)[0]
                control.sock.close()
                p.wait(4)
                assert p.returncode == 0 and 'audio_started' not in text(), text()
                return
            if failure:
                command('F' if failure == 'focus' else 'G')
                control.read(503)
                assert 'audio_started' not in text()
                control.request('TEARDOWN')
                p.wait(4)
                assert p.returncode == 0, text()
                return
            assert not select.select([control.sock], [], [], .15)[0], text()
            assert 'audio_started' not in text(), text()
            command('G')
            streams = control.read()['streams']
            assert [s['type'] for s in streams] == [100, 101]
            assert [(s['dataPort'], s['controlPort']) for s in streams] == [(42106, 42107), (42108, 42109)]
            assert len({s[k] for s in streams for k in ('dataPort', 'controlPort')}) == 4
            assert all(set(s) == {'type', 'dataPort', 'controlPort'} for s in streams)
            def driver_bytes(lane, expected, start=0):
                return any(int(n) >= expected for n in re.findall(
                    rf'audio_state lane={lane} type=\d+ generation=\d+ .*?driver_bytes=(\d+)', text()[start:]))
            def send_audio(lanes, packets=20):
                with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                    for seq in range(packets):
                        for lane, stream in enumerate(lanes):
                            frames = 480 if stream['type'] == 100 else 160
                            payload = bytes.fromhex('1234fffe') * (frames if stream['type'] == 100 else frames // 2)
                            wire = struct.pack('>BBHII', 0x80, 96, seq, seq * frames, 7) + payload
                            udp.sendto(wire, ('::1', stream['dataPort']))
                        time.sleep(.01)
            send_audio(streams)
            until(lambda: driver_bytes(0, 38400) and driver_bytes(1, 6400))
            feedback = control.request('POST', path='/feedback')['streams']
            assert [x['type'] for x in feedback] == [100, 101]
            assert [x['sampleRate'] for x in feedback] == [48000, 16000]
            assert [x['streamConnectionID'] for x in feedback] == [71, 72]
            assert all(x['timestampRawNs'] > 0 for x in feedback)
            # Auxiliary replies must preserve live PCM lanes and the media owner.
            assert control.request('GET_PARAMETER', raw=b'name\r\n') == b'name: Wired host fixture\r\n'
            assert control.request('OPTIONS') == b''
            assert control.request('POST', path='/diag-info', value={'status': 1}) == b''
            assert [row['streamConnectionID'] for row in control.request('POST', path='/feedback')['streams']] == [71, 72]
            first_gen = int(re.findall(r'audio_started lane=0 type=\d+ generation=(\d+)', text())[-1])
            # Like WLAN, focus loss closes the lanes; the phone tears the streams
            # down (already closed) and resumes with a fresh SETUP (item 12).
            command('L')
            until(lambda: 'stage=close op=7' in text())
            assert control.request('POST', path='/feedback') == b''
            control.request('TEARDOWN', {'streams': [main, alt]})
            command('R')
            offset = len(text())
            main = dict(main, streamConnectionID=76)
            alt = dict(alt, streamConnectionID=77)
            streams = control.request('SETUP', {'streams': [main, alt]})['streams']
            until(lambda: len(re.findall(r'audio_started lane=0 type=\d+ generation=\d+', text()[offset:])) > 0)
            second_gen = int(re.findall(r'audio_started lane=0 type=\d+ generation=(\d+)', text())[-1])
            assert second_gen > first_gen
            send_audio(streams, 10)
            until(lambda: driver_bytes(0, 19200, offset) and driver_bytes(1, 3200, offset))
            control.request('SETUP', {'streams': [dict(main, streamConnectionID=90, audioFormat=16384)]}, expected=461)
            control.request('SETUP', {'streams': [dict(main, streamConnectionID=90, dataPort=1234)]}, expected=461)
            # Every 461 names its reason; SETUP structure is logged without key material.
            offset = len(text())
            control.request('SETUP', {'streams': [dict(main, streamConnectionID=90, audioType='speech')]}, expected=461)
            assert 'wired_audio_rejected lane=0 reason=audio_type_not_supported audio_type=speech ' \
                   'audio_type_bytes=6 format_present=1 format=32768' in text()[offset:], text()[offset:]
            assert 'wired_setup_rejected type=100 reason=audio_format' in text()[offset:]
            assert "wired_plist source=setup depth=3 field=audioFormat kind=1 size=2 value=32768" in text()[offset:]
            assert 'wired_plist source=setup depth=3 field=audioType kind=5 size=6' in text()[offset:]
            control.request('SETUP', {'streams': [dict(main, streamConnectionID=90, audioType='private-x')]}, expected=461)
            assert 'audio_type=unrecognized audio_type_bytes=9' in text()[offset:]
            assert 'private-x' not in text()[offset:]
            # Without negotiated mainBuffered, wired type 103 reports the shared
            # profile check and is refused before any lane opens.
            offset = len(text())
            buffered = {'type': 103, 'audioType': 'media', 'audioFormat': 0x800000,
                        'audioFormatIndex': 23, 'packetFormatAPAP': True, 'spf': 1024,
                        'shk': bytes(range(32))}
            control.request('SETUP', {'streams': [buffered]}, expected=461)
            assert 'buffered_setup rejected=profile mainBuffered=0 audioType=media role_ok=1 ' \
                   'shk=ok shk_bytes=32 audioMode=absent mode_ok=1' in text()[offset:], text()[offset:]
            assert 'buffered_setup_field audioFormatIndex result=ok type=integer value=23 ' \
                   'expected=23' in text()[offset:]
            assert 'buffered_setup_field spf result=ok type=integer value=1024 expected=1024' \
                   in text()[offset:]
            assert 'wired_setup_rejected type=103 reason=buffered_profile' in text()[offset:]
            assert 'audio_started lane=' not in text()[offset:]
            no_format = {k: v for k, v in main.items() if k != 'audioFormat'}
            control.request('SETUP', {'streams': [dict(no_format, streamConnectionID=90)]}, expected=461)
            assert 'reason=format_absent audio_type=absent' in text()[offset:]
            control.request('TEARDOWN', {'streams': [{'type': 100, 'streamConnectionID': 999}]}, expected=400)
            control.request('TEARDOWN', {'streams': [{'type': 100, 'streamConnectionID': 76}]})
            replacement = dict(main, streamConnectionID=73)
            new = control.request('SETUP', {'streams': [replacement]})['streams'][0]
            send_audio([new], 10)
            control.request('TEARDOWN', {'streams': [{'type': 100}, {'type': 101}]})
            control.request('SETUP', {'streams': [main]}, expected=455)  # An exposed ID is never reused.
            restarted = control.request('SETUP', {'streams': [dict(main, streamConnectionID=74)]})
            assert restarted['streams'][0]['dataPort']
            # Actual helper death must not strand the lane or poison a new child.
            command('K')
            until(lambda: 'audio_state lane=' in text())
            time.sleep(.1)
            control.request('SETUP', {'streams': [dict(main, streamConnectionID=75)]})
            control.request('TEARDOWN')
            p.wait(4)
            assert p.returncode == 0, text()
            assert 'async-log shutdown' in text()
        finally:
            if held:
                held.close()
            if control:
                control.sock.close()
            if event:
                event.close()
            if p.poll() is None:
                p.kill()
                p.wait()
            if sys.exc_info()[0]:
                print(text()[-12000:])



def run_without_ids(binary, helper, folder):
    """USB PCM omits the screen/AEAD connection ID; native owners remain unique."""
    path = folder / 'without-ids.log'
    with path.open('w') as log:
        p = subprocess.Popen([binary, helper], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        control = event = None
        try:
            control = Peer(socket.create_connection(('::1', int(p.stdout.readline())), 3))
            control.request('POST', raw=b'\1' + bytes(32), path='/auth-setup')
            initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16})
            event = socket.create_connection(('::1', initial['eventPort']), 3)
            control.request('RECORD')
            # Like WLAN, every stream carries an audioType; default takes the
            # lane's fixed PCM route (main 48 kHz stereo media, alt announcement).
            main = {'type': 100, 'audioFormat': 32768, 'audioType': 'default'}
            alt = {'type': 101, 'audioFormat': 16, 'audioType': 'default'}
            # A stream without audioType is refused, as on WLAN.
            control.request('SETUP', {'streams': [{'type': 100, 'audioFormat': 32768}]}, expected=461)
            assert 'reason=audio_type_absent' in path.read_text()
            # Malformed explicit IDs still fail before native/backend mutation.
            for value in ('invalid', b'bytes', True):
                control.request('SETUP', {'streams': [dict(main, streamConnectionID=value)]}, expected=400)
            assert 'fixture_audio_begin' not in path.read_text()
            # One SETUP contract for both transports: a refused entry is skipped and
            # the accepted streams are still returned in request order.
            for batch in ([main, main], [main, dict(alt, streamConnectionID='invalid')],
                          [dict(main, streamConnectionID=99), dict(alt, streamConnectionID=99)]):
                rows = control.request('SETUP', {'streams': batch})['streams']
                assert [row['type'] for row in rows] == [100]
                control.request('TEARDOWN', {'streams': [{'type': 100}]})
            for cycle in range(2):
                # Both absent IDs are distinct lanes, not duplicate zero IDs.
                streams = control.request('SETUP', {'streams': [main, alt]})['streams']
                assert [row['type'] for row in streams] == [100, 101]
                assert all(set(row) == {'type', 'dataPort', 'controlPort'} for row in streams)
                with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                    for seq in range(20):
                        for row in streams:
                            frames = 480 if row['type'] == 100 else 160
                            payload = bytes.fromhex('1234fffe') * (frames if row['type'] == 100 else frames // 2)
                            udp.sendto(struct.pack('>BBHII', 0x80, 96, seq, seq * frames, 7) + payload,
                                       ('::1', row['dataPort']))
                        time.sleep(.01)
                def anchored():
                    rows = control.request('POST', path='/feedback')['streams']
                    return rows if len(rows) == 2 and all('timestampRawNs' in row for row in rows) else None
                feedback = until(anchored)
                assert [row['sampleRate'] for row in feedback] == [48000, 16000]
                assert all('streamConnectionID' not in row for row in feedback)
                # A fabricated explicit zero selector must not match an absent ID.
                control.request('TEARDOWN', {'streams': [dict(main, streamConnectionID=0)]}, expected=400)
                control.request('SETUP', {'streams': [main]})  # Same role replaces only this instance.
                control.request('TEARDOWN', {'streams': [{'type': 100}, {'type': 101}]})
            # Explicit zero and full-width uint64 remain tracked, unlike absence.
            for connection_id in (0, 2**64 - 1):
                explicit = dict(main, streamConnectionID=connection_id)
                row = control.request('SETUP', {'streams': [explicit]})['streams'][0]
                with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                    for seq in range(20):
                        udp.sendto(struct.pack('>BBHII', 0x80, 96, seq, seq * 480, 7) +
                                   bytes.fromhex('1234fffe') * 480, ('::1', row['dataPort']))
                        time.sleep(.01)
                def explicit_feedback():
                    rows = control.request('POST', path='/feedback')['streams']
                    return rows if rows and 'timestampRawNs' in rows[0] else None
                assert until(explicit_feedback)[0]['streamConnectionID'] == connection_id
                control.request('TEARDOWN', {'streams': [explicit]})
                control.request('SETUP', {'streams': [explicit]}, expected=455)
            tokens = re.findall(r'fixture_audio_begin role=\d+ token=(\d+)', path.read_text())
            assert len(tokens) == 11 and len(set(tokens)) == 11 and '0' not in tokens, tokens
            control.request('TEARDOWN')
            p.wait(4)
            assert p.returncode == 0, path.read_text()
        finally:
            if control:
                control.sock.close()
            if event:
                event.close()
            if p.poll() is None:
                p.kill()
                p.wait()
            if sys.exc_info()[0]:
                print(path.read_text()[-12000:])


def run_voice(binary, helper, folder, role, selector):
    label = role + '-' + (selector or 'generic')
    path = folder / (label + '.log')
    with path.open('w') as log, socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as microphone, \
            socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as downlink:
        microphone.bind(('::1', 0))
        microphone.settimeout(3)
        p = subprocess.Popen([binary, helper], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        control = event = None
        def text():
            return path.read_text()
        def command(value):
            p.stdin.write(value.encode())
            p.stdin.flush()
            time.sleep(.03)
        def packet():
            wire, source = microphone.recvfrom(4096)
            assert source[1] == 42106, source
            assert len(wire) == 652 and wire[:2] == bytes.fromhex('8064'), wire[:12]
            assert wire[8:12] == bytes(4)
            assert wire[12:] == bytes.fromhex('1234') * 320
            return struct.unpack('>HI', wire[2:8])
        def drain():
            microphone.setblocking(False)
            try:
                while True:
                    microphone.recv(4096)
            except BlockingIOError:
                pass
            finally:
                microphone.settimeout(3)
        try:
            port = int(p.stdout.readline())
            control = Peer(socket.create_connection(('::1', port), 3))
            control.request('POST', raw=b'\1' + bytes(32), path='/auth-setup')
            initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16})
            event = socket.create_connection(('::1', initial['eventPort']), 3)
            control.request('RECORD')
            # Capture needs an explicit telephony/speechRecognition role, as on WLAN.
            for selector_text in (None, 'default', 'compatibility'):
                generic = {'type': 100, 'audioFormat': 16, 'streamConnectionID': 805 + len(selector_text or ''),
                           'dataPort': microphone.getsockname()[1]}
                if selector_text:
                    generic['audioType'] = selector_text
                control.request('SETUP', {'streams': [generic]}, expected=461)
            voice = {'type': 100, 'audioFormat': 16,
                     'streamConnectionID': 801, 'dataPort': microphone.getsockname()[1]}
            if selector is not None:
                voice['audioType'] = selector
            if selector != role:
                # Mono generic output can play on ALERT without opening capture.
                mono = dict(voice, streamConnectionID=804, dataPort=0)
                control.request('SETUP', {'streams': [mono]})
                for seq in range(10):
                    downlink.sendto(struct.pack('>BBHII', 0x80, 100, seq, seq * 320, 23) +
                                    bytes.fromhex('1234') * 320, ('::1', 42106))
                    time.sleep(.02)
                until(lambda: any(int(n) >= 6400 for n in re.findall(r'driver_bytes=(\d+)', text())))
                assert not select.select([microphone], [], [], .08)[0]
                assert 'role=1 format=16 input=0 valid=1' in text()
                control.request('TEARDOWN', {'streams': [mono]})
                control.request('SETUP', {'streams': [voice]}, expected=461)
                # A contradictory mode must not choose a microphone route.
                control.request('POST', {'type': 'modesChanged', 'params': {'appStates': [
                    {'appStateID': 1, 'entity': 1, 'speechMode': 2},
                    {'appStateID': 2, 'entity': 1}]}}, path='/command')
                control.request('SETUP', {'streams': [voice]}, expected=461)
                apps = [{'appStateID': 1, 'entity': 1, 'speechMode': 2}] if role == 'speechRecognition' else [
                    {'appStateID': 2, 'entity': 1}]
                control.request('POST', {'type': 'modesChanged', 'params': {'appStates': apps}}, path='/command')
            # Reject unsupported geometry/input and conflicting native transactions before mutation.
            control.request('SETUP', {'streams': [dict(voice, audioFormat=32768)]}, expected=461)
            control.request('SETUP', {'streams': [dict(voice, dataPort=65536)]}, expected=461)
            alt = {'type': 101, 'audioFormat': 16, 'audioType': 'default', 'streamConnectionID': 802}
            command('D')
            control.send('SETUP', {'streams': [voice]})
            assert not select.select([control.sock, microphone], [], [], .15)[0]
            assert 'microphone_ready' not in text()
            if role == 'speechRecognition':
                command('p')
            command('G')
            assert control.read()['streams'] == [{'type': 100, 'dataPort': 42106, 'controlPort': 42107}]
            if role == 'speechRecognition':
                # Like WLAN, initial capture opens at START; the gate is applied
                # after STARTED. Do not assert that the initial window has no RTP.
                until(lambda: 'microphone_capture paused=1' in text())
                assert 'microphone_ready' in text()
                time.sleep(.05)
                drain()
                assert not select.select([microphone], [], [], .1)[0]
                command('u')
            first = packet()
            second = packet()
            assert (second[0] - first[0]) % 65536 == 1
            assert (second[1] - first[1]) % 2**32 == 320
            receive_started = time.monotonic()
            for seq in range(10):
                downlink.sendto(struct.pack('>BBHII', 0x80, 100, seq, seq * 320, 23) +
                                bytes.fromhex('1234') * 320, ('::1', 42106))
                time.sleep(.02)
            until(lambda: any(int(n) >= 6400 for n in re.findall(r'driver_bytes=(\d+)', text())))
            # Like WLAN, input (duplex) lanes are not listed in /feedback.
            assert control.request('POST', path='/feedback') == b''
            # An announcement has an independent native transaction and output.
            control.request('SETUP', {'streams': [alt]})
            control.request('TEARDOWN', {'streams': [alt]})
            if role == 'telephony':
                # Stop only the helper for >200 ms. The manager/control session
                # stays live; UDP speech continues arriving during the pause.
                for recovery in range(2):
                    offset = len(text())
                    command('S')
                    drain()
                    driver_before = max(int(n) for n in re.findall(r'driver_bytes=(\d+)', text()))
                    for seq in range(16):
                        elapsed = time.monotonic() - receive_started
                        downlink.sendto(struct.pack('>BBHII', 0x80, 100,
                                        10 + recovery * 28 + seq, int(elapsed * 16000), 23) +
                                        bytes.fromhex('1234') * 320, ('::1', 42106))
                        time.sleep(.02)
                    command('C')
                    until(lambda: re.search(r'microphone_recovery reason=(service|read)_backlog', text()[offset:]))
                    packet()  # Capture recovers without a new SETUP or owner ACK.
                    for seq in range(12):
                        elapsed = time.monotonic() - receive_started
                        downlink.sendto(struct.pack('>BBHII', 0x80, 100,
                                        26 + recovery * 28 + seq, int(elapsed * 16000), 23) +
                                        bytes.fromhex('1234') * 320, ('::1', 42106))
                        time.sleep(.02)
                    control.request('POST', path='/feedback')
                    assert 'stage=close op=4' not in text()[offset:]
                    until(lambda: any(int(n) > driver_before for n in re.findall(r'driver_bytes=(\d+)', text()[offset:])))
            command('p')
            if role == 'speechRecognition':
                until(lambda: 'microphone_capture paused=1' in text())
                time.sleep(.05)
                drain()
                assert not select.select([microphone], [], [], .12)[0]
                # Downlink remains live while capture is paused.
                before = len(text())
                resume_timestamp = int((time.monotonic() - receive_started) * 16000) + 640
                for seq in range(10, 20):
                    downlink.sendto(struct.pack('>BBHII', 0x80, 100, seq, resume_timestamp + (seq - 10) * 320, 23) +
                                    bytes.fromhex('1234') * 320, ('::1', 42106))
                    time.sleep(.02)
                until(lambda: any(int(n) >= 12800 for n in re.findall(r'driver_bytes=(\d+)', text()[before:])))
                command('u')
                resumed = packet()
                assert resumed[0] > second[0] and resumed[1] == resumed[0] * 320
            else:
                drain()
                packet()  # A Siri speaking transition must not pause telephone capture.
                assert 'microphone_capture paused=1' not in text()
            # Focus loss closes the voice lane; the phone's TEARDOWN finds it closed.
            command('L')
            until(lambda: 'stage=close op=7' in text())
            drain()
            assert not select.select([microphone], [], [], .1)[0]
            command('R')
            control.request('TEARDOWN', {'streams': [voice]})
            time.sleep(.08)
            drain()
            assert not select.select([microphone], [], [], .1)[0]
            # Output-only Siri/phone does not open capture; fixed ports can be reused immediately.
            offset = len(text())
            control.request('SETUP', {'streams': [dict(voice, streamConnectionID=803, dataPort=0)]})
            assert 'microphone_ready' not in text()[offset:]
            control.request('TEARDOWN')
            p.wait(4)
            assert p.returncode == 0, text()
        finally:
            if control:
                control.sock.close()
            if event:
                event.close()
            if p.poll() is None:
                p.kill()
                p.wait()
            if sys.exc_info()[0]:
                print(text()[-14000:])


def run_role_streams(binary, helper, folder):
    path = folder / 'same-type-roles.log'
    with path.open('w') as log:
        p = subprocess.Popen([binary, helper], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        control = event = None
        try:
            control = Peer(socket.create_connection(('::1', int(p.stdout.readline())), 3))
            control.request('POST', raw=b'\1' + bytes(32), path='/auth-setup')
            initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16})
            event = socket.create_connection(('::1', initial['eventPort']), 3)
            control.request('RECORD')
            entries = [dict(type=100, audioType=role, audioFormat=fmt, streamConnectionID=301+i)
                       for i, (role, fmt) in enumerate((('media', 32768), ('alert', 16), ('speechRecognition', 16)))]
            rows = control.request('SETUP', {'streams': entries})['streams']
            assert len(rows) == 3 and len({r[k] for r in rows for k in ('dataPort', 'controlPort')}) == 6
            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                for seq in range(20):
                    for entry, row in zip(entries, rows):
                        frames = 480 if entry['audioFormat'] == 32768 else 160
                        channels = 2 if entry['audioFormat'] == 32768 else 1
                        udp.sendto(struct.pack('>BBHII', 0x80, 96, seq, seq * frames, 7) +
                                   bytes.fromhex('1234') * frames * channels, ('::1', row['dataPort']))
                    time.sleep(.01)
            assert len(control.request('POST', path='/feedback')['streams']) == 3
            control.request('TEARDOWN', {'streams': [{'type': 100}]}, expected=400)
            # Every selector must validate before any stream closes.
            control.request('TEARDOWN', {'streams': [entries[0], dict(type=100, streamConnectionID=999)]}, expected=400)
            assert len(control.request('POST', path='/feedback')['streams']) == 3
            replacement = dict(entries[1], audioType='AlErT', streamConnectionID=304)
            replaced = control.request('SETUP', {'streams': [replacement]})['streams'][0]
            assert replaced['dataPort'] == rows[1]['dataPort']
            control.request('TEARDOWN', {'streams': [entries[1]]}, expected=400)
            assert len(control.request('POST', path='/feedback')['streams']) == 3
            # Two selectors of the same numeric type close two distinct instances.
            control.request('TEARDOWN', {'streams': [replacement, entries[2]]})
            assert len(control.request('POST', path='/feedback')['streams']) == 1
            # A delayed selector for a closed role cannot close the remaining media.
            control.request('TEARDOWN', {'streams': [dict(type=100, audioType='alert')]})
            assert len(control.request('POST', path='/feedback')['streams']) == 1
            control.request('TEARDOWN', {'streams': [dict(type=100)]})
            assert control.request('POST', path='/feedback') == b''
            control.request('TEARDOWN')
            p.wait(4)
            assert p.returncode == 0
            text = path.read_text()
            assert text.count('audio_started lane=') >= 4
        finally:
            if control: control.sock.close()
            if event: event.close()
            if p.poll() is None: p.kill(); p.wait()
            if sys.exc_info()[0]: print(path.read_text()[-16000:])


def rtp_record(key, timestamp, sequence, nonce, unit):
    """Legacy buffered RTP over TCP: inclusive BE16 length, RTP header, AEAD
    over raw AAC with timestamp+SSRC AAD and a trailing 8-byte nonce."""
    from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
    header = struct.pack('>III', 0x80000000 | sequence, timestamp, 0x1234)
    nonce_bytes = struct.pack('<Q', nonce)
    sealed = ChaCha20Poly1305(key).encrypt(bytes(4) + nonce_bytes, unit, header[4:12])
    packet = header + sealed + nonce_bytes
    return struct.pack('>H', len(packet) + 2) + packet


def run_buffered(binary, helper, folder):
    """Wired type 103: negotiated mainBuffered, legacy RTP SETUP on the USB IPv6
    tuple, control commands applied by the real audio service, teardown."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from buffered_audio_service_test import AAC, COOKIE, KEY
    path = folder / 'buffered.log'
    with path.open('w') as log:
        p = subprocess.Popen([binary, helper], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log)
        control = event = data = None
        def text():
            return path.read_text()
        try:
            control = Peer(socket.create_connection(('::1', int(p.stdout.readline())), 3))
            control.request('POST', raw=b'\1' + bytes(32), path='/auth-setup')
            # Buffered control before negotiation or before a lane is refused.
            control.request('SETRATE', {'rate': 0.0}, expected=455)
            initial = control.request('SETUP', {'et': 16, 'ekey': bytes(range(16)), 'eiv': b'3' * 16,
                                                'features': ['mainBuffered']})
            assert 'mainBuffered' in initial['enabledFeatures'], initial
            event = socket.create_connection(('::1', initial['eventPort']), 3)
            control.request('RECORD')
            control.request('SETRATE', {'rate': 0.0}, expected=455)
            # Captured 2026-12-02: media starts on realtime type 100, then the
            # phone upgrades it to type 103 with the type-100 stream still set up.
            realtime = {'type': 100, 'audioFormat': 32768, 'audioType': 'media',
                        'audioLatencyMs': 32, 'supportsHighAccuracyTimestamps': True}
            row = control.request('SETUP', {'streams': [realtime]})['streams'][0]
            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                for seq in range(20):
                    udp.sendto(struct.pack('>BBHII', 0x80, 96, seq, seq * 480, 7) +
                               bytes.fromhex('1234fffe') * 480, ('::1', row['dataPort']))
                    time.sleep(.01)
            until(lambda: re.search(r'audio_state lane=0 type=100 .*driver_bytes=[1-9]', text()))
            setup = {'type': 103, 'audioType': 'media', 'audioFormat': 0x800000,
                     'audioFormatIndex': 23, 'packetFormatAPAP': False, 'spf': 1024,
                     'shk': bytes(range(32)), 'audioMode': 'moviePlayback'}
            # Metadata values are unrestricted; malformed plist types are not.
            control.request('SETUP', {'streams': [dict(setup, audioMode=123)]}, expected=461)
            control.request('SETUP', {'streams': [dict(setup, shk=bytes(31))]}, expected=461)
            assert 'wired_setup_rejected type=103 reason=buffered_profile' in text()
            row = control.request('SETUP', {'streams': [setup]})['streams'][0]
            assert row['type'] == 103 and row['dataPort'] == 42112, row
            assert row['audioBufferSize'] > 0, row
            assert 'wired_buffered_setup accepted=aac_lc_48000_stereo packet_format=rtp ' \
                   'data_port=42112 stream_id_present=0' in text(), text()
            assert re.search(r'audio_state lane=0 type=100 .*reason=media_handover', text()), text()
            # The phone's later TEARDOWN of the stale realtime stream keeps type 103.
            control.request('TEARDOWN', {'streams': [{'type': 100}]})
            # The data listener accepts the session's own peer address.
            data = socket.create_connection(('::1', row['dataPort']), 3)
            # Legacy RTP records across the 32-bit timestamp wrap, queued before
            # the phone starts playback (as captured on the car).
            base, sequence = 0x100000000 - 3 * 1024, 0xfffffe
            data.sendall(b''.join(rtp_record(KEY, (base + i * 1024) & 0xffffffff,
                                             (sequence + i) & 0xffffff, i, AAC[i % len(AAC)])
                                  for i in range(8)))
            control.request('SETMAGICCOOKIE', {'magicCookieID': 41, 'magicCookie': COOKIE})
            # The media-time form is the APAP control; an RTP lane needs rtpTime.
            control.request('SETRATE', {'rate': 1, 'mediaTimeValue': 0, 'mediaTimeScale': 48000},
                            expected=400)
            # Captured 2026-12-02 USB control shape: SETRATE {rate, rtpTime}.
            control.request('SETRATE', {'rate': 1, 'rtpTime': base})
            assert f'field=rtpTime kind=1 size=8 value={base}' in text() or \
                   f'field=rtpTime kind=1 size=4 value={base}' in text(), text()
            def decoded():
                values = re.findall(r'buffered_audio queued_bytes=\d+ playing=\d+ authenticated=(\d+) '
                                    r'auth_failures=(\d+) decoded_samples=(\d+) driver_bytes=(\d+)', text())
                return values and int(values[-1][2]) >= 8 * 1024 and int(values[-1][3]) > 0 and values[-1]
            stats = until(decoded, 8)
            assert stats[1] == '0', stats
            anchor = control.request('GETANCHOR', {'rate': 1})
            assert set(anchor) >= {'rtpTime', 'networkTimeSecs', 'networkTimeFrac'}, anchor
            # AirTunesTime as the phone reads it (diplay BufferedAudioStream.anchorPlist):
            # 1970-epoch seconds on the session clock and a 64-bit fraction.
            assert abs(anchor['networkTimeSecs'] - time.time()) < 60, anchor
            assert 0 <= anchor['networkTimeFrac'] < 1 << 64, anchor
            assert anchor['networkTimeFrac'] & 0xffffffff == 0, anchor
            assert anchor['rate'] == 1, anchor
            assert anchor['status'] == 0
            control.request('SETRATE', {'rate': 0, 'rtpTime': base})
            # Captured FLUSHBUFFERED shape: {flushUntilSeq, flushUntilTS}.
            control.request('FLUSHBUFFERED', {'flushUntilSeq': (sequence + 8) & 0xffffff,
                                              'flushUntilTS': (base + 8 * 1024) & 0xffffffff})
            # A sequence-only flush is valid; a sequence beyond 24 bits is not.
            control.request('FLUSHBUFFERED', {'flushUntilSeq': (sequence + 8) & 0xffffff})
            control.request('FLUSHBUFFERED', {'flushUntilSeq': 1 << 24}, expected=400)
            control.request('SETRATE', {'rate': 2}, expected=400)
            assert text().count('wired_buffered_reply status=200') >= 5, text()
            # Reverse move: realtime type-100 media while type 103 is still set up.
            offset = len(text())
            row = control.request('SETUP', {'streams': [realtime]})['streams'][0]
            assert re.search(r'audio_state lane=2 type=103 .*reason=media_handover', text()[offset:]), text()[offset:]
            with socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) as udp:
                for seq in range(20):
                    udp.sendto(struct.pack('>BBHII', 0x80, 96, seq, seq * 480, 7) +
                               bytes.fromhex('1234fffe') * 480, ('::1', row['dataPort']))
                    time.sleep(.01)
            until(lambda: re.search(r'audio_state lane=0 type=100 .*driver_bytes=[1-9]', text()[offset:]))
            control.request('SETRATE', {'rate': 1, 'rtpTime': base}, expected=455)
            control.request('TEARDOWN', {'streams': [{'type': 103}]})
            data.close()
            control.request('SETRATE', {'rate': 0.0}, expected=455)
            # The lane reopens with a fresh identity after teardown.
            # A changed audioMode is metadata, including on a reopened lane.
            again = control.request('SETUP', {'streams': [dict(setup, packetFormatAPAP=True,
                         audioMode='PRIVATE-BUFFERED-MODE\n')]})['streams'][0]
            assert again['dataPort'] == 42112
            assert 'PRIVATE-BUFFERED-MODE' not in text()
            control.request('SETMAGICCOOKIE', {'magicCookieID': 42, 'magicCookie': COOKIE})
            control.request('TEARDOWN')
            p.wait(4)
            assert p.returncode == 0, text()
        finally:
            if control: control.sock.close()
            if event: event.close()
            if data: data.close()
            if p.poll() is None: p.kill(); p.wait()
            if sys.exc_info()[0]: print(text()[-16000:])


with tempfile.TemporaryDirectory(prefix='wired-playback-') as temporary:
    root = Path(temporary)
    run_role_streams(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root)
    run_without_ids(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root)
    run_buffered(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root)
    for role in ('speechRecognition', 'telephony'):
        for selector in (role,):
            run_voice(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root, role, selector)
    for cycle, selector in enumerate(('media', 'default', 'compatibility')):
        run(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root, f'cycle{cycle}', selector=selector)
    for label, failure in [('driver-fail', 'WAI_TEST_OPEN_FAIL'), ('focus-fail', 'focus'), ('bind-fail', 'bind'), ('cancel', 'cancel')]:
        run(str(Path(sys.argv[1]).resolve()), str(Path(sys.argv[2]).resolve()), root, label, failure)
print('Wired playback: SAP/RECORD/IPv6 SETUP, focus/START gating, main+alt PCM driver output with/without IDs, native owner generations, wired type-103 buffered control, Siri/phone PCM capture+downlink and pause/resume, focus return, selective teardown, helper death and reconnect PASS')
