"""Offline rollback payload for the sole native-SI package; never HU transport."""
import hashlib
import json
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_audi_connect_image import Image

FIRMWARE = ROOT.parent / 'carplay-nav/MU1329-MHI2Q_ER_AUG22_P5092-JTB-07407.02.17119309C5/advanced'
IMAGE = FIRMWARE / 'MU1329-FW-images/MMX2/app/70/default/app.img'
PROFILE = 'native-si-image-base-recovery-v1'
APP_SOURCES = {
    'eso/bin/apps/smartphone_integrator': 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239',
    'eso/bin/apps/btstack': 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255',
    'eso/hmi/lsd/jars/carplay_hook.jar': '8cec6088c9c6cf3a18259869716a65c30a81596f8a39d0fc67c37a3bebd59250',
    'root/hooks/carplay_startup.sh': '775cbaf7cacb4666b8c4b4de0f3af2ef603c16bcc8c91efc482b63ec3388f347',
    'root/hooks/carplay_cleanup.sh': 'eee3291f448b7ee99c4c52f1d65d4e3151c725fa5b8704345a1451399dd9a887',
    'root/hooks/carplay_processes.sh': 'c606b088d86425dd7b8a83155c30363a38934e064b670ea2f46fc77f659873ad',
    'root/hooks/flag_atlas.rgba': 'b1985705eabcb0379bed9a5c0055694a4b3db7ac28cef29c57a9d7f2e619dd11',
    'root/hooks/libcarplay_hook.so': '34dabdcfda933be6bbc8085414f31fe052dded4c0c4a1075e2ac1793dd0f162a',
    'root/hooks/maneuver_render': '1004dc594a9f408793b91f69f75200ea71088e408caa3a9ed43bde4f6b517b30',
}
CONFIG_SOURCES = {
    'smartphone_integrator.json': '9b6a1c6ba99e8bc9fd01ed01b1141c75772f1544f0f9a01c2e58d93a23a09855',
    'dsistartup.json': '45eec54e44b65e89b2abdc400901af42324c3a896ef3314d7fb725f978e1ec0e',
}
PFS = ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    require(path.is_file() and not path.is_symlink(), 'Expected recovery file: ' + str(path))
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(bundle):
    manifest = json.loads((bundle / 'manifest.json').read_text())
    require(manifest['profile'] == PROFILE, 'Wrong native-SI recovery profile')
    for name, digest in manifest['files'].items():
        require(Path(name).name == name and sha(bundle / name) == digest,
                'Native-SI recovery file differs: ' + name)
    require(set(manifest['targets'].values()) == set(manifest['files']),
            'Native-SI recovery target inventory differs')
    return manifest


def prepare(output, image_path=IMAGE):
    """Prepare complete pinned originals for native install/restore packaging only."""
    require(not output.exists(), 'Recovery output exists: ' + str(output))
    extracted = {}
    image = Image(image_path)
    try:
        for path, inode in image.walk():
            if path in APP_SOURCES:
                data = image.data(inode)
                require(hashlib.sha256(data).hexdigest() == APP_SOURCES[path],
                        'Image recovery source changed: ' + path)
                extracted[path] = data
    finally:
        image.file.close()
    require(set(extracted) == set(APP_SOURCES), 'Image recovery sources missing')
    output.mkdir(parents=True, mode=0o700)
    targets = {}
    for path, data in extracted.items():
        name = Path(path).name
        (output / name).write_bytes(data)
        targets['/mnt/app/' + path] = name
    for name, digest in CONFIG_SOURCES.items():
        source = ROOT / 'deploy/native_wireless/recovery' / name
        require(sha(source) == digest, 'Reviewed recovery config differs: ' + name)
        shutil.copy2(source, output / name)
        targets['/mnt/system/etc/eso/production/' + name] = name
    for name in PFS:
        shutil.copy2(ROOT / 'deploy/wireless/firewall' / (name + '.original'), output / name)
        targets['/mnt/system/etc/' + name] = name
    manifest = {
        'profile': PROFILE, 'factory_stock': False, 'source_image': str(image_path),
        'targets': targets, 'files': {name: sha(output / name) for name in sorted(targets.values())},
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    verify(output)
    return output
