"""Actual worker/child helpers with synthetic identity, MFI1 bytes and raw PTY.

No HU/iPhone/MFi hardware. Wire values are independent literals, not C encoder output.
"""
import os
from pathlib import Path
import pty
import select
import signal
import socket
import struct
import sys
import tempfile
import termios
import time
import tty

from carplay_manager_worker_test import read_exact


def tlv(tag, data=b''):
    return struct.pack('>HH', len(data) + 4, tag) + data


def csm(message, payload=b''):
    return b'@@' + struct.pack('>HH', len(payload) + 6, message) + payload


def link(flags, seq, ack, session=0, payload=b''):
    size = 9 if not payload else len(payload) + 10
    h = b'\xff\x5a' + struct.pack('>HBBBB', size, flags, seq, ack, session)
    return h + bytes([-sum(h) & 255]) + payload + (bytes([-sum(payload) & 255]) if payload else b'')


def packet(fd):
    h = read_exact(fd, 9)
    assert h[:2] == b'\xff\x5a' and sum(h) % 256 == 0
    size = int.from_bytes(h[2:4], 'big')
    p = read_exact(fd, size - 9) if size > 9 else b''
    assert not p or sum(p) % 256 == 0
    return h, p[:-1] if p else b''


def parse_tlvs(p):
    result = []
    while p:
        n, tag = struct.unpack('>HH', p[:4])
        assert 4 <= n <= len(p)
        result.append((tag, p[4:n]))
        p = p[n:]
    return result


def identity_source():
    fields = [(0, b'Test AP'), (1, b'MIB2'), (2, b'Test maker'),
              (3, b'900150983cd24fb0d6963f7d28e17f72'), (4, b'Test firmware'),
              (5, b'1.0.0'), (12, b'en'), (13, b'en'), (13, b'de')]
    return csm(0x1d01, b''.join(tlv(k, v + b'\0') for k, v in fields))


def no_status(fd):
    try:
        return not select.select([fd], [], [], .03)[0] or os.read(fd, 4) == b''
    except ConnectionResetError:
        return True


class Peer:
    def __init__(self, executable, directory, scenario, ackless=False, supervisor=False, vehicle_engine=None):
        self.vehicle_engine = vehicle_engine
        self.master, self.slave = pty.openpty()
        tty.setraw(self.slave, termios.TCSANOW)
        status_parent, status_child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.reader, writer = status_parent.detach(), status_child.detach()
        identity = directory / 'identity'
        identity.write_text(f'''#!{sys.executable}
import os,sys,time,errno
assert 'LD_PRELOAD' not in os.environ
assert os.getpgrp() == os.getppid(), 'identity helper escaped worker group'
assert os.environ.get('CM_SESSION_CONFIG_PROBE') == 'preserved'
try:
    os.fstat(3)
except OSError as error:
    assert error.errno == errno.EBADF
else:
    raise AssertionError('identity inherited status fd')
if '{scenario}' == 'cancel_identity':
    open('{directory / 'helper.pid'}','w').write(str(os.getpid()))
    time.sleep(60)
if '{scenario}' == 'identity_failure':
    sys.exit(1)
data=bytes.fromhex('{identity_source().hex()}')
fd=os.open(sys.argv[2],os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600)
os.write(fd,data);os.close(fd)
''')
        auth = directory / 'auth'
        auth.write_text(f'''#!{sys.executable}
import os,sys,time,errno
assert 'LD_PRELOAD' not in os.environ
assert 'CM_SESSION_CONFIG_PROBE' not in os.environ
assert os.getpgrp() == os.getppid(), 'auth helper escaped worker group'
with open('{directory / 'auth.calls'}', 'a') as calls:
    calls.write(sys.argv[1]+'\\n')
try:
    os.fstat(3)
except OSError as error:
    assert error.errno == errno.EBADF
else:
    raise AssertionError('auth inherited status fd')
if '{scenario}' == 'helper_failure':
    os.write(1,b'bad');sys.exit(1)
if '{scenario}' in ('cancel_helper', 'unplug_helper'):
    open('{directory / 'helper.pid'}','w').write(str(os.getpid()))
    time.sleep(60)
if '{scenario}' == 'forged_during_sign' and sys.argv[1]!='certificate':
    open('{directory / 'helper.pid'}','w').write(str(os.getpid()))
    time.sleep(60)
data=(b'C'*4200 if sys.argv[1]=='certificate' else
      b'S'*1024 if '{scenario}'.startswith('signature_fragmented_') else b'SIGN')
if sys.argv[1]!='certificate':
    assert sys.argv[1]=='11'*20
os.write(1,b'MFI1\x00\x00'+len(data).to_bytes(2,'big')+data)
'''.replace('\x00', '\\x00'))
        identity.chmod(0o700)
        auth.chmod(0o700)
        self.log = directory / 'worker.log'
        null = os.open(self.log, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        actions = [(os.POSIX_SPAWN_CLOSE, 0), (os.POSIX_SPAWN_CLOSE, 1),
                   (os.POSIX_SPAWN_CLOSE, self.reader), (os.POSIX_SPAWN_DUP2, writer, 3),
                   (os.POSIX_SPAWN_DUP2, null, 2)]
        endpoint = (str(directory / 'missing-endpoint') if scenario == 'missing_endpoint'
                    else os.ttyname(self.slave))
        self.supervisor = supervisor
        args = [str(executable)] if supervisor else [str(executable), '--usb-session-worker',
                                                    endpoint, str(identity), str(auth)]
        env = dict(os.environ, CM_SESSION_CONFIG_PROBE='preserved',
                   CM_RESTART_ENDPOINT=endpoint, CM_RESTART_IDENTITY=str(identity),
                   CM_RESTART_AUTH=str(auth), CM_RESTART_LOG=str(self.log))
        self.pid = os.posix_spawn(str(executable), args, env,
                                 file_actions=actions, setpgroup=0)
        self.worker_pid = self.pid
        if not supervisor:
            metadata = struct.pack('<II', int(vehicle_engine is not None), vehicle_engine or 0)
            os.write(self.reader, struct.pack('<6I', 0x43554131, 2, 6, len(metadata), 0, 0) + metadata)
        os.close(writer)
        os.close(null)
        self.seq, self.ack = 7, 99
        self.ackless = ackless
        self.duplicate_wire = scenario == 'duplicate_wire'
        self.fragmented_signature = scenario.startswith('signature_fragmented_')

    def stage(self, value):
        if self.supervisor:
            return  # The actual supervisor consumes its worker's status records.
        assert read_exact(self.reader, 4) == bytes([0, 0, 0, value])

    def send(self, message, payload=b''):
        self.seq = (self.seq + 1) & 255
        p = link(0x40, self.seq, self.ack, 10, csm(message, payload))
        # Fragment all receive packets to exercise the stream accumulator.
        for copy in range(2 if self.duplicate_wire else 1):
            for at in range(0, len(p), 3):
                os.write(self.master, p[at:at + 3])

    def acknowledge(self):
        os.write(self.master, link(0x40, self.seq, self.ack))

    def response(self, expected, retransmit=False, ack_final=True):
        assembled = b''
        while True:
            h, payload = packet(self.master)
            if not payload:
                continue
            assert h[7] == 10
            self.previous_ack = self.ack
            self.ack = h[5]
            self.last_response_packet = (h, payload)
            if retransmit:
                h2, p2 = packet(self.master)
                assert h2 == h and p2 == payload
                retransmit = False
            assembled += payload
            complete = len(assembled) >= 6 and len(assembled) == int.from_bytes(assembled[2:4], 'big')
            if not self.ackless and (ack_final or not complete):
                self.acknowledge()
            if complete:
                assert int.from_bytes(assembled[4:6], 'big') == expected
                return assembled

    def handshake(self):
        self.stage(1)
        assert read_exact(self.master, 6) == bytes.fromhex('ff550200ee10')
        os.write(self.master, bytes.fromhex('ff550200ee10'))
        self.stage(2)
        h, p = packet(self.master)
        assert h[4] == 0x80
        assert p == bytes.fromhex('0101100007d001f404010a00020b0101')
        peer = bytes.fromhex('010410000064000002010a0002')
        if self.fragmented_signature:
            peer = bytes.fromhex('010400800064000002010a0002')
        if self.ackless:
            peer = bytes.fromhex('010410000000000000000a0002')
        os.write(self.master, link(0xc0, self.seq, self.ack, 0, peer))
        assert packet(self.master)[0][4] == 0x40
        self.stage(3)

    def identify(self):
        self.send(0x1d00)
        response = self.response(0x1d01)
        fields = parse_tlvs(response[6:])
        sent = bytes.fromhex('50005002ae00ae02ae034154415641574159fffb4c004c024c034c0552005203415b415c415d415f416041704172ea03')
        received = bytes.fromhex('4e094e0a4e0c5001ae0141554158fffafffc4c014c045201520252044171ea00ea01')
        if self.vehicle_engine is not None:
            sent += bytes.fromhex('a101')
            received += bytes.fromhex('a100a102')
            info, = [value for tag, value in fields if tag == 20]
            assert (2, bytes([self.vehicle_engine])) in parse_tlvs(info)
            status, = [value for tag, value in fields if tag == 21]
            assert [tag for tag, value in parse_tlvs(status) if not value] == [3, 4, 6]
        assert (6, sent) in fields and (7, received) in fields
        assert not any(tag == 18 for tag, _ in fields), 'USB must not declare iAP2 HID'
        assert (8, b'\2') in fields and (9, b'\0\0') in fields
        assert not any(tag in (14, 15, 17, 24) for tag, _ in fields)
        usb, = [p for tag, p in fields if tag == 16]
        assert parse_tlvs(usb) == [(0, b'\0\1'), (1, b'USBHostTransport\0'),
                                   (2, b''), (3, b'\1'), (4, b'')]
        # Exact stock EA + Location groups, including repeated tag10.
        components = b''.join(struct.pack('>HH', len(value) + 4, tag) + value for tag, value in fields if tag in (10, 22))
        assert components == bytes.fromhex('0021000a000500000100130001636f6d2e617564692e65786c61700000050002000029000a0005000002001b0001636f6d2e617564692e636172706c61792e65786c61700000050002000027000a000500000300190001636f6d2e766f6c6b73776167656e2e65786c61700000050002000036000a000500000400280001636f6d2e767761672e696e666f7461696e6d656e742e636172706c61792e65786c6170000005000200002d00160006000000010017000143696e656d6f475053436f6d706f6e656e7400000400110004001200040014')
        self.send(0x1d02)
        assert not packet(self.master)[1]
        self.stage(4)

    def wait_exit(self, expected):
        end = time.monotonic() + 4
        while True:
            got, status = os.waitpid(self.pid, os.WNOHANG)
            if got:
                self.pid = 0
                assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == expected
                assert not Path(f'/tmp/carplay-manager-id-{self.worker_pid}').exists()
                return
            assert time.monotonic() < end, 'worker did not exit'
            time.sleep(0.01)

    def unplug(self):
        os.close(self.master)
        self.master = -1

    def close(self):
        if self.pid:
            exited, _ = os.waitpid(self.pid, os.WNOHANG)
            if not exited:
                if self.supervisor:
                    os.kill(self.pid, signal.SIGTERM)
                    end = time.monotonic() + 3
                    while not exited and time.monotonic() < end:
                        exited, _ = os.waitpid(self.pid, os.WNOHANG)
                        time.sleep(0.01)
                if not exited:
                    os.killpg(self.pid, signal.SIGKILL)
                    os.waitpid(self.pid, 0)
            self.pid = 0
        for fd in (self.master, self.slave, self.reader):
            if fd >= 0:
                os.close(fd)


def endpoint_lost(log):
    # The closed pty master is seen by poll (macOS) or, when a write is
    # pending, by the write first (Linux: EIO).
    return 'usb_poll_failed' in log or 'usb_write_failed' in log


def run(executable, scenario, ackless=False):
    with tempfile.TemporaryDirectory(prefix='cm-session.') as temp:
        p = Peer(executable, Path(temp), scenario, ackless)
        try:
            if scenario == 'missing_endpoint':
                p.wait_exit(1)
                assert 'usb_open_failed stage=open' in p.log.read_text()
                assert no_status(p.reader), 'USB milestone after failed open'
                return
            if scenario == 'unplug_open':
                p.stage(1)
                p.unplug()
                p.wait_exit(1)
                assert endpoint_lost(p.log.read_text())
                assert no_status(p.reader), 'milestone after endpoint loss'
                return
            if scenario == 'identity_failure':
                p.wait_exit(1)
                assert no_status(p.reader), 'USB started without identity'
                return
            if scenario == 'cancel_identity':
                path = Path(temp) / 'helper.pid'
                end = time.monotonic() + 3
                while not path.exists():
                    assert time.monotonic() < end
                    time.sleep(0.01)
                child = int(path.read_text())
                os.kill(p.pid, signal.SIGTERM)
                p.wait_exit(1)
                try:
                    os.kill(child, 0)
                except ProcessLookupError:
                    pass
                else:
                    raise AssertionError('identity helper survived cancellation')
                return
            p.handshake()
            if scenario == 'identify_without_ack':
                p.send(0x1d00)
                p.response(0x1d01, ack_final=False)
                p.ack = p.previous_ack
                p.send(0x1d02)
                p.wait_exit(1)
                assert no_status(p.reader), 'Identify accepted without its ACK'
                return
            if scenario in ('identify_rejected', 'identify_rejected_empty'):
                payload = (tlv(6, b'PRIVATE_REJECTION_VALUE') + tlv(24)
                           if scenario == 'identify_rejected' else b'')
                p.send(0x1d03, payload)
                p.wait_exit(1)
                log = p.log.read_text()
                if payload:
                    assert 'usb_identification_rejected field=6\n' in log, log
                    assert 'usb_identification_rejected field=24\n' in log, log
                    assert 'usb_identification_rejected fields=2\n' in log, log
                else:
                    assert 'usb_identification_rejected fields=0\n' in log, log
                assert 'PRIVATE_REJECTION_VALUE' not in log, log
                return
            if scenario != 'auth_first':
                p.identify()
            if scenario == 'forged_success':
                p.send(0xaa05)
                p.wait_exit(1)
                return
            p.send(0xaa00)
            if scenario == 'helper_failure':
                p.wait_exit(1)
                return
            if scenario in ('cancel_helper', 'unplug_helper'):
                path = Path(temp) / 'helper.pid'
                end = time.monotonic() + 3
                while not path.exists():
                    assert time.monotonic() < end
                    time.sleep(0.01)
                child = int(path.read_text())
                if scenario == 'unplug_helper':
                    p.unplug()
                    p.wait_exit(1)
                    assert endpoint_lost(p.log.read_text())
                else:
                    os.kill(p.pid, signal.SIGTERM)
                    p.wait_exit(0)
                try:
                    os.kill(child, 0)
                except ProcessLookupError:
                    pass
                else:
                    raise AssertionError('helper survived cancellation')
                return
            certificate = p.response(0xaa01, retransmit=not ackless)
            assert certificate[6:] == tlv(0, b'C' * 4200)
            if scenario == 'bad_challenge':
                p.send(0xaa02, tlv(0, b'\x11'))
                p.wait_exit(1)
                return
            p.send(0xaa02, tlv(0, b'\x11' * 20))
            if scenario == 'forged_during_sign':
                path = Path(temp) / 'helper.pid'
                end = time.monotonic() + 3
                while not path.exists():
                    assert time.monotonic() < end
                    time.sleep(0.01)
                child = int(path.read_text())
                p.send(0xaa05)
                p.wait_exit(1)
                try:
                    os.kill(child, 0)
                except ProcessLookupError:
                    pass
                else:
                    raise AssertionError('signature helper survived rejected success')
                return
            ack_final = scenario not in ('signature_without_ack', 'signature_piggyback',
                                         'signature_retry_exhausted') and not p.fragmented_signature
            signature = p.response(0xaa03, ack_final=ack_final)
            assert signature[6:] == tlv(0, b'S' * 1024 if p.fragmented_signature else b'SIGN')
            assert not select.select([p.reader], [], [], 0.05)[0], 'premature session ready'
            if scenario in ('signature_retry_exhausted', 'signature_fragmented_retry_exhausted'):
                for retry in range(2):  # Literal peer SYN retry count.
                    assert packet(p.master) == p.last_response_packet, 'retry changed reply bytes'
                p.wait_exit(1)
                assert 'transport_failure=retry_exhausted retries=2' in p.log.read_text()
                assert no_status(p.reader), 'ready with unacknowledged signature'
                return
            if scenario in ('signature_without_ack', 'signature_fragmented_without_ack'):
                p.ack = p.previous_ack
                p.send(0xaa05)
                p.wait_exit(1)
                assert no_status(p.reader), 'success accepted without signature ACK'
                return
            p.send(0xaa05)
            assert not packet(p.master)[1]
            if scenario == 'auth_first':
                assert not select.select([p.reader], [], [], 0.05)[0], 'ready before Identify'
                p.identify()
            p.stage(5)
            if scenario == 'repeated_success':
                p.send(0xaa05)
                assert not packet(p.master)[1]
                assert not select.select([p.reader], [], [], 0.05)[0], 'duplicate ready milestone'
            if scenario == 'late_auth_failure':
                p.send(0xaa04)
                p.wait_exit(1)
                assert no_status(p.reader), 'readiness survived AuthenticationFailed'
                return
            if scenario == 'duplicate_wire':
                assert (Path(temp) / 'auth.calls').read_text().splitlines() == [
                    'certificate', '11' * 20], 'wire duplicate started a second helper'
            assert os.waitpid(p.pid, os.WNOHANG)[0] == 0, 'authenticated worker exited'
            if scenario == 'unplug_ready':
                p.unplug()
                p.wait_exit(1)
                assert endpoint_lost(p.log.read_text())
            else:
                os.kill(p.pid, signal.SIGTERM)
                p.wait_exit(0)
        finally:
            p.close()


if __name__ == '__main__':
    exe = Path(sys.argv[1]).resolve()
    for case in (
            'success', 'identify_rejected', 'identify_rejected_empty', 'forged_success', 'helper_failure',
            'cancel_helper', 'bad_challenge', 'forged_during_sign', 'identity_failure',
            'cancel_identity', 'missing_endpoint', 'unplug_open', 'unplug_helper',
            'unplug_ready', 'auth_first', 'duplicate_wire', 'identify_without_ack',
            'signature_without_ack', 'signature_piggyback', 'signature_retry_exhausted',
            'signature_fragmented_without_ack', 'signature_fragmented_piggyback',
            'signature_fragmented_retry_exhausted', 'repeated_success', 'late_auth_failure'):
        run(exe, case)
    run(exe, 'success', ackless=True)
    run(exe, 'auth_first', ackless=True)
    run(exe, 'duplicate_wire', ackless=True)
    print('USB Identify/MFi: helper fd/group/environment isolation, identity failure/cancel, endpoint loss before/during/after auth, auth-before-Identify/duplicate packets, final ACK/piggyback/retry exhaustion, certificate fragmentation/retransmit, reject/forgery/cancel and ackless passed')
