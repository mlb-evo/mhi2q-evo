"""Real PTY USB worker, native parent adapter and shared PNG conversion worker."""
from pathlib import Path
import os
import re
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from carplay_manager_session_test import Peer, tlv, packet, link, csm, parse_tlvs


def until(check):
    end = time.monotonic() + 5
    while time.monotonic() < end:
        if check():
            return
        time.sleep(.01)
    raise AssertionError('wired application deadline')


def png():
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 1, 1, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b'\0\x80\x40\x20')) + chunk(b'IEND', b'')


def run(executable, fixture, output, cycle, ackless=False):
    with tempfile.TemporaryDirectory(prefix='wired-app.') as folder:
        p = Peer(executable, Path(folder), 'success', ackless, vehicle_engine=1 if cycle == 0 else None)
        parent = None
        cluster_listener = cluster_peer = None
        if cycle == 0:
            cluster_listener = socket.socket()
            cluster_listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            cluster_listener.bind(('127.0.0.1', 19810))
            cluster_listener.listen(1)
            cluster_listener.settimeout(5)
        path = Path(folder) / 'parent.log'
        try:
            # Negotiate a non-default file-session ID with independent literal SYN bytes.
            original = p.handshake
            def handshake():
                p.stage(1)
                from carplay_manager_session_test import read_exact
                assert read_exact(p.master, 6) == bytes.fromhex('ff550200ee10')
                os.write(p.master, bytes.fromhex('ff550200ee10'))
                p.stage(2)
                h, body = packet(p.master)
                assert body == bytes.fromhex('0101100007d001f404010a00020b0101')
                peer_syn = '010410000000000000000a0002110101' if ackless else '010410000064000002010a0002110101'
                os.write(p.master, link(0xc0, p.seq, p.ack, 0, bytes.fromhex(peer_syn)))
                assert packet(p.master)[0][4] == 0x40
                p.stage(3)
            handshake()
            p.identify()
            p.send(0xaa00)
            p.response(0xaa01)
            p.send(0xaa02, tlv(0, b'\x11' * 20))
            p.response(0xaa03)
            p.send(0xaa05)
            assert not packet(p.master)[1]
            p.stage(5)
            with path.open('w') as log:
                parent = subprocess.Popen([str(fixture), str(p.reader)], stdin=subprocess.PIPE,
                                          stderr=log, pass_fds=(p.reader,))
            # Six shared subscriptions (route guidance followed by phone lists), and no iAP2 HID startup.
            subscription = p.response(0x5000)
            assert subscription == bytes.fromhex('4040003e5000002000000004000100040004000400060004000c00040010000400120004001a001800010004000000040001000400050004000600040007')
            # Start artwork before the other subscriptions finish, like the wired HU capture.
            early_data = png()
            p.seq = (p.seq + 1) & 255
            os.write(p.master, link(0x40, p.seq, p.ack, 17,
                                   bytes([8, 4]) + struct.pack('>Q', len(early_data))))
            subscriptions = [0xae00, 0x4157, 0x4154, 0x5200, 0x4170]
            early_started = early_complete = False
            while subscriptions or not early_complete:
                header, payload = packet(p.master)
                if not payload:
                    continue
                p.ack = header[5]
                p.acknowledge()
                if header[7] == 10:
                    assert int.from_bytes(payload[4:6], 'big') == subscriptions.pop(0)
                    if payload[4:6] == b'\x52\x00':
                        # Component 0x0010 + source name/supports-RG/exit-info requests.
                        assert payload == bytes.fromhex('404000185200000600000010000400010004000200040003')
                else:
                    assert header[7] == 17 and payload[0] == 8
                    if payload[1] == 1:
                        assert not early_started and subscriptions, 'artwork Start waited for all unrelated subscriptions'
                        early_started = True
                        p.seq = (p.seq + 1) & 255
                        os.write(p.master, link(0x40, p.seq, p.ack, 17, bytes([8, 0xc0]) + early_data))
                    else:
                        assert payload == bytes([8, 5]) and early_started
                        early_complete = True
            until(lambda: parent.poll() is None)
            if cycle == 0:
                cluster_peer, _ = cluster_listener.accept()
                cluster_peer.settimeout(5)
                def bus_read(size):
                    data = b''
                    while len(data) < size:
                        part = cluster_peer.recv(size - len(data))
                        assert part
                        data += part
                    return data
                def bus_event(wanted):
                    while True:
                        magic, _, kind, _, _, size = struct.unpack('>IIHBBI', bus_read(16))
                        assert magic == 0x43504842
                        data = bus_read(size)
                        if kind == wanted:
                            return data
                assert b'r.n:n:0' in bus_event(0x40)
                # Real Java-shaped CPHB command -> manager -> USB worker -> iAP2.
                for action, value, message_id in ((3, 0, 0x415b), (4, 0, 0x415c),
                                                   (2, 1, 0x415f), (1, 1, 0x4160), (5, 0, 0x415d)):
                    cluster_peer.sendall(struct.pack('>IIHBBI', 0x43504842, 1, 0x117, 2, 0, 2) + bytes([action, value]))
                    expected = csm(message_id, b'' if action == 5 else tlv(0, bytes([value])))
                    assert p.response(message_id) == expected
                # Actual admitted phone ListUpdate reaches the same cluster socket.
                p.send(0x4171, bytes.fromhex('000600020001001a000100060000000000060001310000050005010005000603'))
                assert b'r.0.a:s:1' in bus_event(0x40)

                p.send(0xa100, bytes.fromhex('000400030004000400040006'))
                assert p.response(0xa101) == bytes.fromhex('40400017a1010006000301c200060004ffff0005000601')
                p.send(0xa102)
                assert not packet(p.master)[1]
                p.send(0xfffa, bytes.fromhex('00040001'))
                message = p.response(0xfffb)
                assert parse_tlvs(message[6:]) == [(0, b'$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\0')]
                p.send(0xfffc)
                assert not packet(p.master)[1]
                p.send(0xfffa, bytes.fromhex('00040004'))
                message = p.response(0xfffb)
                sentence, = [value for tag, value in parse_tlvs(message[6:]) if tag == 0]
                assert sentence.endswith(b'\0') and sentence.startswith(b'$PASCD,')
                content, checksum = sentence[1:-1].split(b'*')
                expected_checksum = 0
                for byte in content:
                    expected_checksum ^= byte
                assert int(checksum, 16) == expected_checksum
                fields = content.split(b',')
                assert fields[2:5] == [b'C', b'U', b'0'] and 1 <= int(fields[5]) <= 10
                assert all(value == b'10.000' for value in fields[7::2])
                p.send(0xfffc)
                assert not packet(p.master)[1]
                assert not select.select([p.master], [], [], 1.1)[0], 'Location continued after Stop'
                p.send(0xfffa, bytes.fromhex('0005000401'))
                assert not packet(p.master)[1]
                assert not select.select([p.master], [], [], .25)[0], 'Malformed replacement retained subscription'
            # Every additional stock receive declaration has an explicit stub.
            for message in (0x4e09, 0x4e0a, 0x4e0c, 0x4c01, 0x4c04, 0xea00, 0xea01):
                p.send(message, tlv(65000, b'PRIVATE_STUB_VALUE'))
                assert not packet(p.master)[1]
                until(lambda: f'wired_iap2=stub id=0x{message:04x}' in path.read_text())
            for message, payload, family in (
                    (0xae01, tlv(6, b'\x00\x64'), 2),
                    (0x4158, tlv(0, b'\x04'), 0),
                    (0x4155, tlv(2, b'\0'), 1)):
                p.send(message, payload)
                assert not packet(p.master)[1]
                until(lambda: f'fixture=phone family={family}' in path.read_text())
            assert 'PRIVATE_STUB_VALUE' not in path.read_text()
            p.send(0xea01, tlv(65000, b'PRIVATE_STUB_VALUE'))
            assert not packet(p.master)[1]
            p.send(0xae01, tlv(6, b'\xff'))
            assert not packet(p.master)[1]
            until(lambda: 'wired_iap2=phone_rejected id=0xae01' in path.read_text())
            assert path.read_text().count('wired_iap2=stub id=0xea01') == 1
            p.send(0x5001, tlv(0, tlv(1, b'USB Track\0') + tlv(12, b'USB Artist\0')))
            assert not packet(p.master)[1]
            until(lambda: 'fixture=now_playing updates=1' in path.read_text())
            p.send(0x5001, tlv(1, tlv(0, b'\x01') + tlv(1, struct.pack('>I', 1234))))
            assert not packet(p.master)[1]
            until(lambda: 'fixture=now_playing updates=2 status=1' in path.read_text())
            large = csm(0x5001, tlv(65000, b'x' * 4100) + tlv(1, tlv(0, b'\x01')))
            for at in range(0, len(large), 2000):
                p.seq = (p.seq + 1) & 255
                os.write(p.master, link(0x40, p.seq, p.ack, 10, large[at:at + 2000]))
                assert not packet(p.master)[1]
            until(lambda: 'fixture=now_playing updates=3 status=1' in path.read_text())
            p.send(0x5001, tlv(0, tlv(1, b'broken')))
            assert not packet(p.master)[1]
            until(lambda: 'wired_iap2=now_playing_rejected' in path.read_text())
            assert 'fixture=now_playing updates=4' not in path.read_text()
            # Repeated malformed metadata must remain counted without log spam.
            for _ in range(12):
                p.send(0x5001, tlv(0, tlv(1, b'broken')))
                assert not packet(p.master)[1]
            data = png()
            def file(payload, duplicate=False):
                p.seq = (p.seq + 1) & 255
                wire = link(0x40, p.seq, p.ack, 17, payload)
                os.write(p.master, wire)
                if duplicate:
                    os.write(p.master, wire)
            def reply(op):
                while True:
                    h, payload = packet(p.master)
                    if not payload:
                        continue
                    assert h[7] == 17 and payload == bytes([9, op]), (h, payload)
                    p.ack = h[5]
                    p.acknowledge()
                    return
            file(bytes([9, 4]) + struct.pack('>Q', len(data)))
            reply(1)
            file(bytes([9, 0x80]) + data[:23], duplicate=True)
            # Consume the two actual wire ACKs; duplicate file data is not delivered twice.
            assert not packet(p.master)[1]
            assert not packet(p.master)[1]
            file(bytes([9, 0x40]) + data[23:])
            reply(5)
            until(lambda: 'fixture=coverart_published' in path.read_text())
            image = (output / 'coverart.png').read_bytes()
            assert image[:8] == b'\x89PNG\r\n\x1a\n' and struct.unpack('>II', image[16:24]) == (256, 256)
            parent.stdin.write(b'E'); parent.stdin.flush()
            # Both transports send the same full Stop batch and retire it after ACK.
            while True:
                h, payload = packet(p.master)
                if payload:
                    break
            assert payload == bytes.fromhex(
                '40400006500240400006ae02404000064159404000064156'
                '4040000c5203000600000010404000064172'), payload.hex()
            p.ack = h[5]
            p.acknowledge()
            parent.wait(4)
            assert parent.returncode == 0 and 'fixture=epoch_closed' in path.read_text()
            os.kill(p.pid, signal.SIGTERM)
            p.wait_exit(0)
            worker_log, parent_log = p.log.read_text(), path.read_text()
            def counters(text, prefix):
                line = next(line for line in reversed(text.splitlines()) if prefix in line)
                return {key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', line)}
            usb = counters(worker_log, 'wired_usb_activity stage=exit ')
            app = counters(parent_log, 'wired_iap2_activity stage=stop ')
            assert usb['np_seen'] == usb['np_queued'] == usb['np_sent'] == 16, usb
            assert usb['np_filtered'] == 0 and usb['usb_reads'] and usb['usb_bytes'], usb
            assert usb['usb_writes'] and usb['usb_write_bytes'] and usb['last_write_ms'], usb
            assert usb['poll_calls'] >= usb['poll_input'] > 0, usb
            assert app['np_received'] == 16 and app['np_rejected'] == 13, app
            assert app['np_applied'] == app['np_dsi_accepted'] == 3, app
            assert app['np_dsi_failed'] == 0 and app['subscribed'] == app['subscriptions_total'] == 6, app
            assert 'wired_iap2=drained stops_complete=1 subscriptions=6' in parent_log
            assert usb['last_np_ms'] and app['last_np_ms'] and app['last_ipc_ms']
            assert 'wired_usb_activity stage=periodic ' in worker_log
            assert 'wired_iap2_activity stage=periodic ' in parent_log
            assert 'id=0x5000' in parent_log
            assert parent_log.count('wired_iap2=now_playing_rejected ') == 8
            assert 'wired_iap2_np_delivery' not in parent_log
            assert 'wired_iap2=now_playing revisions=' not in parent_log
            for private in ('USB Track', 'USB Artist', 'PRIVATE_STUB_VALUE'):
                assert private not in worker_log + parent_log
        finally:
            if cluster_peer:
                cluster_peer.close()
            if cluster_listener:
                cluster_listener.close()
            if parent and parent.poll() is None:
                parent.kill(); parent.wait()
            if sys.exc_info()[0]:
                print(p.log.read_text()[-6000:])
                if path.exists(): print(path.read_text()[-6000:])
            p.close()


def backpressure(executable):
    with tempfile.TemporaryDirectory(prefix='wired-pressure.') as folder:
        p = Peer(executable, Path(folder), 'success')
        try:
            p.handshake(); p.identify()
            p.send(0xaa00); p.response(0xaa01)
            p.send(0xaa02, tlv(0, b'\x11' * 20)); p.response(0xaa03)
            p.send(0xaa05); assert not packet(p.master)[1]; p.stage(5)
            # Independent CUA HELLO/READY, no parent reader while filling its queue.
            os.write(p.reader, struct.pack('<6I', 0x43554131, 2, 1, 0, 0, 0))
            assert select.select([p.reader], [], [], 3)[0]
            assert os.read(p.reader, 9000) == struct.pack('<8I', 0x43554131, 2, 2, 8, 0, 0, 0, 7)
            expected = []
            acknowledgments = 0
            blocked = False
            # The bound is the worker's SO_SNDBUF (CUA_SLOTS full messages):
            # macOS also caps queued local datagrams and blocks within 100
            # packets; Linux charges only the buffer and needs more.
            for index in range(2000):
                value = csm(0x5001, tlv(0, tlv(1, f'Packet-{index}\0'.encode())))
                expected.append(value)
                p.send(0x5001, value[6:])
                if not select.select([p.master], [], [], .05)[0]:
                    blocked = True
                    break
                assert not packet(p.master)[1]
                acknowledgments += 1
            assert blocked, 'worker did not propagate bounded backpressure to USB reads'
            seen = []
            deadline = time.monotonic() + 20
            while len(seen) < len(expected) or acknowledgments < len(expected):
                assert time.monotonic() < deadline
                ready, _, _ = select.select([p.reader, p.master], [], [], .1)
                if p.reader in ready:
                    message = os.read(p.reader, 9000)
                    fields = struct.unpack('<6I', message[:24])
                    assert fields[:3] == (0x43554131, 2, 3)
                    assert fields[4:] == (0, 10) and len(message) == 24 + fields[3]
                    seen.append(message[24:])
                if p.master in ready:
                    assert not packet(p.master)[1]
                    acknowledgments += 1
            assert seen == expected
            os.kill(p.pid, signal.SIGTERM); p.wait_exit(0)
            line = next(line for line in reversed(p.log.read_text().splitlines())
                        if 'wired_usb_activity stage=exit ' in line)
            totals = {key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', line)}
            assert totals['ipc_blocked'] > 0 and totals['np_sent'] == len(expected), totals
            assert totals['np_seen'] == len(expected) and totals['queued'] == 0, totals
            assert sum('wired_usb_activity stage=periodic ' in line
                       for line in p.log.read_text().splitlines()) <= 2
            assert 'Packet-' not in p.log.read_text()
        finally:
            if sys.exc_info()[0]: print(p.log.read_text()[-6000:])
            p.close()


for cycle in range(2):
    run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(sys.argv[3]), cycle)
run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), Path(sys.argv[3]), 2, ackless=True)
backpressure(Path(sys.argv[1]).resolve())
print('Wired iAP2: real USB/MFi -> subscription/NowPlaying -> native updates, Power/Communications/Call State and explicit stock stubs, negotiated file transfer/duplicate -> converted PNG/publication, reset/reconnect PASS')
