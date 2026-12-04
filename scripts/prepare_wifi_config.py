#!/usr/bin/env python3
"""Create a private iAP2 Wi-Fi response; does not connect to the head unit."""
import argparse
import getpass
import os
from pathlib import Path
import struct


def response(ssid, password, channel):
    ssid = ssid.encode('utf-8')
    password = password.encode('ascii')
    if not 1 <= len(ssid) <= 32 or b'\0' in ssid:
        raise ValueError('SSID must contain 1..32 UTF-8 bytes without NUL')
    if not 8 <= len(password) <= 63 or any(c < 32 or c > 126 for c in password):
        raise ValueError('WPA/WPA2 passphrase must contain 8..63 printable ASCII bytes')
    if not 1 <= channel <= 255:
        raise ValueError('Channel must be 1..255; supply the actual AP channel')
    values = [(1, ssid + b'\0'), (2, password + b'\0'),
              (3, bytes([2])), (4, bytes([channel]))]
    payload = b''.join(struct.pack('>HH', len(v) + 4, tag) + v for tag, v in values)
    return b'@@' + struct.pack('>HH', len(payload) + 6, 0x5703) + payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ssid', required=True)
    parser.add_argument('--channel', type=int, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    data = response(args.ssid, getpass.getpass('Пароль AP MMI (ввод скрыт): '), args.channel)
    fd = os.open(args.output, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(data)
    print('Приватный файл создан. На HU ничего не отправлено.')


if __name__ == '__main__':
    main()
