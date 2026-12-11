"""One reviewed P5092 MediaLauncher preload; no runtime configuration edits."""
import hashlib
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_audi_connect_image import Image
from tools.firmware.inspect_p5092_fileplayer_seek import MEDIA_SHA256

STOCK_CKSUM = '3281381861 7209'
STOCK_SHA256 = '2eeb4d274f1f0737f15536e9f429b1292c5a4a14d51ea7b6593103af7a60f4d3'
PRELOAD = b', "LD_PRELOAD=/mnt/app/root/hooks/libcarplay_media.so"'
ENV_END = b'"ICU_DATA=/eso/lib", "GRAPHICS_ROOT=/proc/boot"]'


def validate(path=ROOT / 'deploy/media/medialauncher.json'):
    data = path.read_bytes()
    if data.count(PRELOAD) != 1 or data.count(b'LD_PRELOAD') != 1:
        raise ValueError('Media preload must occur exactly once')
    original = data.replace(PRELOAD, b'')
    if (hashlib.sha256(original).hexdigest() != STOCK_SHA256
            or original.count(ENV_END) != 1
            or data != original.replace(ENV_END, ENV_END[:-1] + PRELOAD + b']')):
        raise ValueError('MediaLauncher differs beyond the reviewed media_app environment')
    return data


def prepare_source():
    # This generated input is used only for fingerprinting and ARM verification.
    from native_wireless_recovery import IMAGE
    output = ROOT / 'build/p5092-media-hook/media.input'
    image = Image(IMAGE)
    found = None
    try:
        for path, inode in image.walk():
            if path == 'eso/bin/apps/media':
                found = image.data(inode)
                break
    finally:
        image.file.close()
    if found is None or hashlib.sha256(found).hexdigest() != MEDIA_SHA256:
        raise ValueError('Firmware Media image differs from pinned P5092')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(found)
    validate()


if __name__ == '__main__':
    prepare_source()
