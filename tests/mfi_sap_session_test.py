"""Real helper/client processes with a synthetic SAP backend and literal IPC.

No firmware library, Apple trust, iPhone or head-unit access.
"""
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

HEADER = struct.Struct('>4sBBHIQI')
HELPER = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else None
CLIENT = Path(sys.argv.pop(1)).resolve() if len(sys.argv) > 1 else None


def frame(op, request, epoch, payload=b'', status=0):
    return HEADER.pack(b'MSS1', 1, op, status, request, epoch, len(payload)) + payload


def exact(channel, n):
    data = b''
    while len(data) < n:
        part = channel.recv(n - len(data))
        assert part, 'unexpected helper EOF'
        data += part
    return data


class Session(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='wired-sap.')
        self.directory = Path(self.temp.name)
        self.log = self.directory / 'helper.log'
        self.channel, child = socket.socketpair()
        self.channel.settimeout(3)
        output = os.open(self.log, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        actions = [(os.POSIX_SPAWN_DUP2, child.fileno(), 3),
                   (os.POSIX_SPAWN_DUP2, output, 2)]
        self.pid = os.posix_spawn(str(HELPER), [str(HELPER), '--session-worker'],
                                 dict(os.environ), file_actions=actions,
                                 setsigmask=(signal.SIGTERM, signal.SIGALRM))
        child.close()
        os.close(output)

    def tearDown(self):
        self.channel.close()
        if self.pid:
            result, _ = os.waitpid(self.pid, os.WNOHANG)
            if not result:
                os.kill(self.pid, 9)
                os.waitpid(self.pid, 0)
        self.temp.cleanup()

    def request(self, data):
        for byte in data:
            self.channel.sendall(bytes([byte]))
        values = HEADER.unpack(exact(self.channel, 24))
        body = exact(self.channel, values[-1])
        return values, body

    def reap(self, code=0):
        end = time.monotonic() + 3
        while True:
            result, status = os.waitpid(self.pid, os.WNOHANG)
            if result:
                self.pid = 0
                self.assertTrue(os.WIFEXITED(status))
                self.assertEqual(os.WEXITSTATUS(status), code)
                return
            self.assertLess(time.monotonic(), end)
            time.sleep(0.01)

    def auth(self):
        header, data = self.request(frame(1, 1, 7, b'\1' + b'\0' * 32))
        self.assertEqual(header, (b'MSS1', 1, 1, 0, 1, 7, 40))
        self.assertEqual(data, b'R' * 40)

    def test_retained_context_advances_once_per_decrypt_and_closes(self):
        self.auth()
        for request in (2, 3):
            header, data = self.request(frame(2, request, 7, bytes(range(16))))
            self.assertEqual(header[3], 0)
            self.assertEqual(data, bytes(value ^ (0xa3 + request) for value in range(16)))
        header, data = self.request(frame(3, 4, 7))
        self.assertEqual(header[-1], 0)
        self.reap()
        text = self.log.read_text()
        self.assertEqual(text.count('fake_sap=create'), 1)
        self.assertEqual(text.count('fake_sap=delete'), 1)
        self.assertLess(text.index('fake_sap=exchange'), text.index('fake_sap=decrypt'))

    def assert_peer_closed(self):
        # A helper that rejects a request closes with the request unread:
        # macOS reports EOF, Linux a connection reset.
        try:
            self.assertEqual(self.channel.recv(1), b'')
        except ConnectionResetError:
            pass

    def test_decrypt_before_exchange_rejected(self):
        header, data = self.request(frame(2, 1, 7, bytes(16)))
        self.assertEqual(header[3], 2)
        self.assertEqual(data, b'')
        self.reap(1)
        self.assertNotIn('fake_sap=create', self.log.read_text())

    def test_second_exchange_rejected_and_context_deleted(self):
        self.auth()
        header, _ = self.request(frame(1, 2, 7, b'\1' + bytes(32)))
        self.assertEqual(header[3], 2)
        self.reap(1)
        self.assertEqual(self.log.read_text().count('fake_sap=delete'), 1)

    def test_changed_epoch_rejected(self):
        self.auth()
        self.channel.sendall(frame(2, 2, 8, bytes(16)))
        self.assert_peer_closed()
        self.reap(1)
        self.assertEqual(self.log.read_text().count('fake_sap=delete'), 1)

    def test_duplicate_request_id_rejected(self):
        self.auth()
        self.channel.sendall(frame(2, 1, 7, bytes(16)))
        self.assert_peer_closed()
        self.reap(1)

    def test_eof_with_partial_request_deletes_context(self):
        self.auth()
        self.channel.sendall(frame(2, 2, 7, bytes(16))[:-3])
        self.channel.shutdown(socket.SHUT_WR)
        self.assert_peer_closed()
        self.reap(1)
        self.assertEqual(self.log.read_text().count('fake_sap=delete'), 1)

    def test_inherited_blocked_term_is_unblocked_for_cleanup(self):
        self.auth()
        os.kill(self.pid, signal.SIGTERM)
        self.reap()
        self.assertEqual(self.log.read_text().count('fake_sap=delete'), 1)

    def test_oversized_header_rejected(self):
        self.channel.sendall(HEADER.pack(b'MSS1', 1, 1, 0, 1, 7, 8193))
        self.assert_peer_closed()
        self.reap(1)


class Client(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='sap-client.')
        self.directory = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def check_case(self, helper_name, mode):
        helper = self.directory / helper_name
        shutil.copy2(HELPER, helper)
        result = subprocess.run([str(CLIENT), str(helper), mode], capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        return result.stderr.decode()

    def test_security_replay_epoch_wipe_and_reconnect(self):
        text = self.check_case('helper', 'success')
        self.assertEqual(text.count('fake_sap=create'), 2)
        self.assertEqual(text.count('fake_sap=delete'), 2)
        self.assertEqual(text.count('fake_sap=decrypt'), 1)

    def test_maximum_auth_response(self):
        self.check_case('helper-max', 'authmax')

    def test_backend_failures(self):
        for name, mode in [('helper-openfail', 'authfail'), ('helper-exchangefail', 'authfail'),
                           ('helper-decryptfail', 'decryptfail')]:
            with self.subTest(name=name):
                self.check_case(name, mode)

    def test_cancel_during_exchange(self):
        text = self.check_case('helper-slow', 'cancel')
        self.assertEqual(text.count('fake_sap=delete'), 1)

    def test_cancel_during_decrypt(self):
        text = self.check_case('helper-keyhold', 'keycancel')
        self.assertEqual(text.count('fake_sap=delete'), 1)
        self.assertNotIn('wired_sap=key_ready', text)

    def test_epoch_cancel_during_exchange(self):
        self.check_case('helper-slow', 'epochcancel')

    def test_clock_regression(self):
        self.check_case('helper-slow', 'clock')

    def test_deadline_forces_kill_without_blocking(self):
        self.check_case('helper-ignoreterm', 'deadline')

    def test_missing_helper(self):
        result = subprocess.run([str(CLIENT), str(self.directory / 'absent'), 'spawnfail'],
                                capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr.decode())

    def test_forged_response_metadata(self):
        for change in ('epoch', 'id', 'op', 'status', 'trailing', 'version'):
            with self.subTest(change=change):
                helper = self.directory / ('forged-' + change)
                helper.write_text(f'''#!{sys.executable}
import socket,struct,time
s=socket.socket(fileno=3)
h=struct.Struct('>4sBBHIQI')
def read(n):
 b=b''
 while len(b)<n:
  p=s.recv(n-len(b))
  if not p: raise SystemExit(1)
  b+=p
 return b
v=list(h.unpack(read(24)));read(v[-1]);v[-1]=40
if '{change}'=='epoch':v[5]+=1
if '{change}'=='id':v[4]+=1
if '{change}'=='op':v[2]=2
if '{change}'=='status':v[3]=3
if '{change}'=='version':v[1]=2
s.sendall(h.pack(*v)+b'R'*40+(b'x' if '{change}'=='trailing' else b''))
time.sleep(60)
''')
                helper.chmod(0o700)
                result = subprocess.run([str(CLIENT), str(helper), 'authfail'],
                                        capture_output=True, timeout=5)
                self.assertEqual(result.returncode, 0, result.stderr.decode())


if __name__ == '__main__':
    unittest.main()
