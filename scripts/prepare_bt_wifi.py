#!/usr/bin/env python3
"""Pin stock Wi-Fi readers from the reviewed local app.img. No credentials or HU access."""
import hashlib
from pathlib import Path
import sys
import subprocess
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.native_wireless_recovery import IMAGE
from tools.firmware.inspect_audi_connect_image import Image

READERS = {
    'eso/bin/apps/pc': ('PC', '5373de0593a57aad1d3a07bac0ffe5e530f9c0d5d1fe4153dedeadb3285325bc'),
    'armle/sbin/uaputl': ('UAP', 'e0bf19668b3a300d2591462c94415fce9f7b82684d5fc8509d1ae4e380634d0e'),
}


def prepare(output):
    definitions = {}
    image = Image(IMAGE)
    try:
        for path, inode in image.walk():
            if path not in READERS:
                continue
            name, expected = READERS[path]
            data = image.data(inode)
            if hashlib.sha256(data).hexdigest() != expected:
                raise ValueError('Unsupported P5092 stock Wi-Fi reader: ' + path)
            definitions[name] = (len(data), zlib.crc32(data))
            check = 'pc.stock.cksum' if name == 'PC' else 'uaputl.stock.cksum'
            (output.parent / check).write_bytes(subprocess.check_output(['cksum'], input=data))
    finally:
        image.file.close()
    if len(definitions) != len(READERS):
        raise ValueError('Stock Wi-Fi readers missing from app.img')
    output.write_text('/* P5092 stock readers: full-file compatibility gate, not authentication. */\n' + ''.join(
        '#define BT_WIFI_%s_BYTES %du\n#define BT_WIFI_%s_CRC32 0x%08xu\n' % (name, size, name, crc)
        for name, (size, crc) in sorted(definitions.items())))


if __name__ == '__main__':
    prepare(ROOT / 'build/wireless-receiver/bt_wifi_fingerprint.h')
