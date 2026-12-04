"""Offline fixture tests: never connect to mmi or any network endpoint."""
import copy
import hashlib
import json
from pathlib import Path
import plistlib
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import check_wireless_endpoint as check


class Connection:
    def __init__(self, chunks):
        self.chunks = iter(chunks)
        self.sent = []

    def __enter__(self):
        return self

    def __exit__(self, *args):
        pass

    def sendall(self, data):
        self.sent.append(data)

    def settimeout(self, timeout):
        assert 0 < timeout <= 5

    def recv(self, size):
        return next(self.chunks, b'')


class EndpointTest(unittest.TestCase):
    def setUp(self):
        self.expected = {'address': '192.168.1.1', 'port': 42100,
                         'device_id': '02:00:00:00:00:01', 'source_version': '210.81',
                         'pairing_id': '12345678-1234-1234-1234-123456789abc'}
        instance = 'fixture._airplay._tcp.local'
        self.packet = {'response': True, 'records': [
            {'type': 12, 'name': '_airplay._tcp.local', 'target': instance, 'ttl': 120},
            {'type': 33, 'name': instance, 'target': 'fixture.local', 'port': 42100, 'ttl': 120},
            {'type': 16, 'name': instance, 'ttl': 120, 'txt': [
                'deviceid=02:00:00:00:00:01', 'srcvers=210.81',
                'pi=12345678-1234-1234-1234-123456789abc']},
            {'type': 1, 'name': 'fixture.local', 'address': '192.168.1.1', 'ttl': 120}]}

    def test_advertisement_requires_complete_matching_live_records(self):
        self.assertTrue(check.matching_advertisement(self.packet, self.expected))
        for index in range(4):
            packet = copy.deepcopy(self.packet)
            packet['records'][index]['ttl'] = 0
            self.assertFalse(check.matching_advertisement(packet, self.expected))
        for key, value in [('address', '192.168.1.2'), ('port', 42101),
                           ('device_id', 'other'), ('pairing_id', 'other'),
                           ('source_version', 'other')]:
            expected = dict(self.expected, **{key: value})
            self.assertFalse(check.matching_advertisement(self.packet, expected))
        self.packet['response'] = False
        self.assertFalse(check.matching_advertisement(self.packet, self.expected))

    def test_fragmented_response_and_binary_body(self):
        body = plistlib.dumps({'deviceID': self.expected['device_id']}, fmt=plistlib.FMT_BINARY)
        wire = b'RTSP/1.0 200 OK\r\nContent-Length: ' + str(len(body)).encode() + b'\r\n\r\n' + body
        self.assertEqual(check.read_info(Connection([wire[i:i+3] for i in range(0, len(wire), 3)])), body)

    def test_response_rejections_and_absolute_deadline(self):
        for wire in [b'RTSP/1.0 403 Forbidden\r\nContent-Length: 1\r\n\r\nx',
                     b'RTSP/1.0 200 OK\r\n\r\nx',
                     b'RTSP/1.0 200 OK\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx',
                     b'RTSP/1.0 200 OK\r\nContent-Length: 65537\r\n\r\nx',
                     b'RTSP/1.0 200 OK\r\nContent-Length: 2\r\n\r\nx',
                     b'x' * 8193]:
            with self.assertRaises(ValueError):
                check.read_info(Connection([wire]))
        with patch.object(check.time, 'monotonic', side_effect=[0, 6]):
            with self.assertRaises(TimeoutError):
                check.read_info(Connection([]))

    def test_info_probe_sends_only_one_get_and_checks_identity(self):
        body = plistlib.dumps({'deviceID': self.expected['device_id'], 'sourceVersion': '210.81'})
        wire = b'RTSP/1.0 200 OK\r\nContent-Length: ' + str(len(body)).encode() + b'\r\n\r\n' + body
        connection = Connection([wire])
        with tempfile.TemporaryDirectory() as tmp, patch.object(check.socket, 'create_connection', return_value=connection) as connect:
            result = check.check_info(self.expected, Path(tmp))
            connect.assert_called_once_with(('192.168.1.1', 42100), 5)
            self.assertEqual(connection.sent, [b'GET /info RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 0\r\n\r\n'])
            self.assertEqual(result, {'tcp_get_info': True, 'device_id_matches': True, 'source_version_matches': True})
            self.assertEqual((Path(tmp) / 'info.bin').read_bytes(), body)

    def test_main_claims_check_once_without_repeating_network_operations(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(sys, 'argv', ['check', '--session', tmp]), \
                patch.object(check, 'session_expected', return_value=self.expected), \
                patch.object(check, 'receive_mdns', return_value={'matching_advertisement': True}) as mdns, \
                patch.object(check, 'check_info', return_value={'tcp_get_info': True, 'device_id_matches': True, 'source_version_matches': True}) as info:
            self.assertEqual(check.main(), 0)
            with self.assertRaises(SystemExit):
                check.main()
            mdns.assert_called_once()
            info.assert_called_once()

    def test_session_checks_are_offline_and_follow_captured_bind_address(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build = root / 'build/wireless-receiver'
            build.mkdir(parents=True)
            info = json.dumps({'deviceID': self.expected['device_id'], 'sourceVersion': '210.81'}).encode()
            (build / 'info-profile.json').write_bytes(info)
            (root / 'state.json').write_text(json.dumps({'phase': 'installed', 'token': 'a' * 32}))
            (root / 'bundle-manifest.json').write_text(json.dumps({'info-profile.json': hashlib.sha256(info).hexdigest()}))
            (root / 'receiver-identity.bin').write_bytes(b'WCPID1\0\0' + self.expected['pairing_id'].encode() + bytes(32))
            log = 'token=' + 'a' * 32 + '\nreceiver_listener=ready\ninfo_mac_selection interface=uap0 entries=18\n'
            (root / 'receiver.log').write_text(log)
            (root / 'network.log').write_text('uap0: flags=UP\n\tssid fixture\n\tinet 192.168.1.1 netmask mask\n\n')
            with patch.object(check, 'ROOT', root), patch.object(check.socket, 'socket') as sock:
                self.assertEqual(check.session_expected(root), self.expected)
                sock.assert_not_called()
                for extra in ['control_connected=1\n', 'receiver_end clients=0\n']:
                    (root / 'receiver.log').write_text(log + extra)
                    with self.assertRaisesRegex(ValueError, 'already ended or accepted'):
                        check.session_expected(root)
                (root / 'state.json').write_text(json.dumps({'phase': 'restored'}))
                with self.assertRaisesRegex(ValueError, 'installed session'):
                    check.session_expected(root)


if __name__ == '__main__':
    unittest.main()
