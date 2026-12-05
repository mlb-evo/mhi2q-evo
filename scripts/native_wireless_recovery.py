"""Stock SI and btstack from the firmware app.img for the native-SI build; never HU transport."""
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_audi_connect_image import Image

FIRMWARE = ROOT.parent / 'carplay-nav/MU1329-MHI2Q_ER_AUG22_P5092-JTB-07407.02.17119309C5/advanced'
# The luka-dev app.img. Its smartphone_integrator and btstack are byte-identical
# to the factory MU1329 P5092 app.img (MMX2QC app/10), verified 2026-12-05.
IMAGE = FIRMWARE / 'MU1329-FW-images/MMX2/app/70/default/app.img'
PROFILE = 'native-si-firmware-stock-v2'
# Stock executables the SI and BT hook hosts are prepared from.
FACTORY_APP_SOURCES = {
    'eso/bin/apps/smartphone_integrator': 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239',
    'eso/bin/apps/btstack': 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255',
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    require(path.is_file() and not path.is_symlink(), 'Expected recovery file: ' + str(path))
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(bundle):
    manifest = json.loads((bundle / 'manifest.json').read_text())
    require(manifest['profile'] == PROFILE, 'Wrong native-SI recovery profile')
    require(manifest['factory_stock'] is True, 'Recovery is not the factory state')
    for name, digest in manifest['files'].items():
        require(Path(name).name == name and sha(bundle / name) == digest,
                'Native-SI recovery file differs: ' + name)
    require(set(manifest['targets'].values()) == set(manifest['files']),
            'Native-SI recovery target inventory differs')
    return manifest


def target(path):
    return '/mnt/app/' + path


def prepare(output, image_path=IMAGE):
    """Extract the stock SI and btstack the hook hosts are prepared from."""
    require(not output.exists(), 'Recovery output exists: ' + str(output))
    wanted = FACTORY_APP_SOURCES
    extracted = {}
    image = Image(image_path)
    try:
        for path, inode in image.walk():
            if path in wanted:
                data = image.data(inode)
                require(hashlib.sha256(data).hexdigest() == wanted[path],
                        'Image recovery source changed: ' + path)
                extracted[path] = data
    finally:
        image.file.close()
    require(set(extracted) == set(wanted), 'Image recovery sources missing')
    output.mkdir(parents=True, mode=0o700)
    targets = {}
    for path in FACTORY_APP_SOURCES:
        name = Path(path).name
        (output / name).write_bytes(extracted[path])
        targets[target(path)] = name
    manifest = {
        'profile': PROFILE, 'factory_stock': True, 'source_image': str(image_path),
        'targets': targets, 'files': {name: sha(output / name) for name in sorted(targets.values())},
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    verify(output)
    return output
