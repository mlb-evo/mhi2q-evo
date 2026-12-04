#!/usr/bin/env python3
"""User-run Mac check: passive mDNS and one diagnostic receiver GET /info.

No SSH, uploads, pairing or SETUP. The agent must only run offline unit tests.
Run while a new wireless test is waiting for its first network connection.
"""
import argparse
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import plistlib
import re
import socket
import tempfile
import time

from analyze_wireless_discovery import dns
from wireless_firewall import ports

ROOT = Path(__file__).resolve().parents[1]
MDNS_GROUP = '224.0.0.251'
MDNS_PORT = 5353
DNS_PTR = 12
DNS_SRV = 33
DNS_TXT = 16
DNS_A = 1
AIRPLAY_SERVICE = '_airplay._tcp.local'
MDNS_PACKET_MAX_BYTES = 65535
MDNS_PACKET_LIMIT = 256
MDNS_WAIT_SECONDS = 12
TCP_TIMEOUT_SECONDS = 5
RTSP_HEADER_LIMIT_BYTES = 8192
INFO_LIMIT_BYTES = 65536
HEADER_END = b'\r\n\r\n'
INFO_REQUEST = b'GET /info RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 0\r\n\r\n'


def session_expected(folder):
    state = json.loads((folder / 'state.json').read_text())
    if state.get('phase') != 'installed':
        raise ValueError('Check requires an installed session with a running receiver')
    log = (folder / 'receiver.log').read_text()
    if log.splitlines().count('token=' + state['token']) != 1:
        raise ValueError('Receiver capture token mismatch')
    if 'receiver_end ' in log or 'control_connected=1' in log:
        raise ValueError('Receiver already ended or accepted a client; preserve that capture')
    if 'receiver_listener=ready' not in log:
        raise ValueError('Collect receiver readiness before checking the endpoint')
    # Use the address actually observed on the bound interface in this session.
    name = re.search(r'^info_mac_selection interface=([^ ]+)', log, re.M)
    if not name:
        raise ValueError('Capture does not identify the receiver interface')
    network = (folder / 'network.log').read_text()
    addresses = re.findall(r'(?m)^' + re.escape(name[1]) + r':[^\n]*\n'
                           r'(?:(?:[ \t].*|)\n)*?[ \t]+inet ([0-9.]+) ', network)
    if not addresses or len(set(addresses)) != 1:
        raise ValueError('Receiver IPv4 missing or changed in capture')
    ip = ipaddress.IPv4Address(addresses[0])
    address = str(ip)
    if not ip.is_private or ip.is_loopback or ip.is_multicast or ip.is_unspecified:
        raise ValueError('Expected a private AP IPv4 address')
    manifest = json.loads((folder / 'bundle-manifest.json').read_text())
    info_bytes = (ROOT / 'build/wireless-receiver/info-profile.json').read_bytes()
    if hashlib.sha256(info_bytes).hexdigest() != manifest['info-profile.json']:
        raise ValueError('Local info-profile.json changed since this session')
    identity = (folder / 'receiver-identity.bin').read_bytes()
    if len(identity) != 76 or identity[:8] != b'WCPID1\0\0':
        raise ValueError('Invalid session receiver identity')
    info = json.loads(info_bytes)
    return {'address': address, 'port': ports()['CONTROL'],
            'device_id': info['deviceID'], 'source_version': info['sourceVersion'],
            'pairing_id': identity[8:44].decode('ascii')}


def matching_advertisement(packet, expected):
    """Check one complete receiver announcement; no inferred phone identity."""
    if not packet['response']:
        return False
    records = packet['records']
    for ptr in records:
        if ptr['type'] != DNS_PTR or ptr['name'] != AIRPLAY_SERVICE or not ptr.get('ttl'):
            continue
        instance = ptr.get('target')
        srv = next((r for r in records if r['type'] == DNS_SRV and r['name'] == instance
                    and r.get('port') == expected['port'] and r.get('ttl')), None)
        txt = next((r for r in records if r['type'] == DNS_TXT and r['name'] == instance
                    and r.get('ttl')), None)
        if not srv or not txt:
            continue
        fields = dict(x.split('=', 1) for x in txt.get('txt', []) if '=' in x)
        if (fields.get('deviceid') != expected['device_id'] or
                fields.get('srcvers') != expected['source_version'] or
                fields.get('pi') != expected['pairing_id']):
            continue
        if any(r['type'] == DNS_A and r['name'] == srv['target'] and
               r.get('address') == expected['address'] and r.get('ttl') for r in records):
            return True
    return False


def receive_mdns(expected, folder):
    # UDP connect chooses the Mac route/local address without sending a packet.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as route:
        route.connect((expected['address'], expected['port']))
        local = route.getsockname()[0]
    report = {'local_address': local, 'received': 0, 'receiver_packets': 0,
              'matching_advertisement': False}
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if hasattr(socket, 'SO_REUSEPORT'):
            listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
        listener.bind(('', MDNS_PORT))
        listener.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                            socket.inet_aton(MDNS_GROUP) + socket.inet_aton(local))
        deadline = time.monotonic() + MDNS_WAIT_SECONDS
        while report['received'] < MDNS_PACKET_LIMIT:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            listener.settimeout(remaining)
            try:
                data, source = listener.recvfrom(MDNS_PACKET_MAX_BYTES)
            except socket.timeout:
                break
            report['received'] += 1
            if source[0] != expected['address']:
                continue
            report['receiver_packets'] += 1
            (folder / ('mdns-%03d.bin' % report['receiver_packets'])).write_bytes(data)
            try:
                report['matching_advertisement'] |= matching_advertisement(dns(data), expected)
            except ValueError:
                pass
    return report


def read_info(connection):
    data = bytearray()
    deadline = time.monotonic() + TCP_TIMEOUT_SECONDS

    def receive():
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('Receiver response deadline')
        connection.settimeout(remaining)
        chunk = connection.recv(4096)
        if not chunk:
            raise ValueError('Receiver closed before complete /info response')
        data.extend(chunk)

    while HEADER_END not in data:
        receive()
        if len(data) > RTSP_HEADER_LIMIT_BYTES and HEADER_END not in data:
            raise ValueError('Response header too large')
    header, body = bytes(data).split(HEADER_END, 1)
    if len(header) > RTSP_HEADER_LIMIT_BYTES:
        raise ValueError('Response header too large')
    status = header.split(b'\r\n', 1)[0].split()
    if len(status) < 2 or status[0] != b'RTSP/1.0' or status[1] != b'200':
        raise ValueError('Receiver did not return RTSP 200')
    lengths = re.findall(rb'(?im)^Content-Length:[ \t]*(\d+)[ \t]*\r?$', header)
    if len(lengths) != 1:
        raise ValueError('Missing or repeated Content-Length')
    length = int(lengths[0])
    if not 0 < length <= INFO_LIMIT_BYTES:
        raise ValueError('Invalid /info length')
    offset = len(header) + len(HEADER_END)
    while len(data) - offset < length:
        receive()
    return bytes(data[offset:offset + length])


def check_info(expected, folder):
    with socket.create_connection((expected['address'], expected['port']), TCP_TIMEOUT_SECONDS) as c:
        c.settimeout(TCP_TIMEOUT_SECONDS)
        c.sendall(INFO_REQUEST)
        body = read_info(c)
    (folder / 'info.bin').write_bytes(body)
    info = plistlib.loads(body)
    return {'tcp_get_info': True, 'device_id_matches': info.get('deviceID') == expected['device_id'],
            'source_version_matches': info.get('sourceVersion') == expected['source_version']}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--session', type=Path, required=True)
    args = parser.parse_args()
    try:
        expected = session_expected(args.session)
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(1, 'STOP: ' + str(exc) + '\n')
    folder = Path(tempfile.mkdtemp(prefix='mac-endpoint-check.', dir=args.session))
    try:
        # One Mac request per experiment, including failed/partial checks.
        with (args.session / 'mac-endpoint-check.started').open('x') as out:
            out.write(folder.name + '\n')
    except FileExistsError:
        folder.rmdir()
        parser.exit(1, 'STOP: Mac endpoint check already claimed for this session\n')
    report = {'scope': 'Mac passive mDNS plus one GET /info; no phone or pairing success claim'}
    print('Проверка с Mac: 12 секунд mDNS, затем один GET /info. Не запускать повторно.', flush=True)
    print('Это создаст одно тестовое control-подключение от Mac; после него нужен collect.', flush=True)
    for name, operation in [('mdns', receive_mdns), ('info', check_info)]:
        try:
            report[name] = operation(expected, folder)
        except (OSError, ValueError) as exc:
            report[name] = {'error': str(exc)}
    (folder / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print('mDNS matching advertisement:', report['mdns'].get('matching_advertisement', False))
    print('GET /info:', report['info'].get('tcp_get_info', False))
    print('Device ID matches:', report['info'].get('device_id_matches', False))
    print('Сбор: ' + str(folder))
    return 0 if (report['mdns'].get('matching_advertisement') and
                 report['info'].get('device_id_matches') and
                 report['info'].get('source_version_matches')) else 1


if __name__ == '__main__':
    os.umask(0o077)
    raise SystemExit(main())
