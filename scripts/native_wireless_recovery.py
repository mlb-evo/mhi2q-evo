"""Offline rollback payload for the sole native-SI package; never HU transport.

Restore returns the factory P5092 state.
"""
import hashlib
import json
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_audi_connect_image import Image

FIRMWARE = ROOT.parent / 'carplay-nav/MU1329-MHI2Q_ER_AUG22_P5092-JTB-07407.02.17119309C5/advanced'
# The luka-dev app.img. Its smartphone_integrator and btstack are byte-identical
# to the factory MU1329 P5092 app.img (MMX2QC app/10), verified 2026-12-05.
IMAGE = FIRMWARE / 'MU1329-FW-images/MMX2/app/70/default/app.img'
PROFILE = 'native-si-factory-recovery-v1'
# Factory application files restored by restore.
FACTORY_APP_SOURCES = {
    'eso/bin/apps/smartphone_integrator': 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239',
    'eso/bin/apps/btstack': 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255',
}
# Complete factory configuration from the stock system.img (efs-sys/10).
FACTORY_CONFIG_SOURCES = {
    'eso/production/smartphone_integrator.json': 'a4a95d6f177165b5652702ebcecf20c85b8f529d45117be12c8ddcefd43ee2a2',
    'eso/production/dsistartup.json': '45eec54e44b65e89b2abdc400901af42324c3a896ef3314d7fb725f978e1ec0e',
    'pf.conf': 'd290998923a60d6862461a37008f75e54b7e9f9acf068271c90a723d20961a4b',
    'pf.ecm0.conf': 'de90305c6d92a4ab3f04f3c6e726e2f746cf90390681fb5edaf6d288de020f44',
    'pf.mlan0.conf': '16b2e57e53cbc4d86ccc17c69cbf2105f8d590f016042481a27276da1a9f2806',
    'pf.ppp0.conf': '71dcdab5df1321e312c08a540e8417b4e7b917059d26a60336ed7af2416fea5a',
}
FACTORY_DIR = 'deploy/native_wireless/factory'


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
    system = path.startswith(('eso/production/', 'pf.'))
    return ('/mnt/system/etc/' if system else '/mnt/app/') + path


def prepare(output, image_path=IMAGE):
    """Prepare complete factory originals for native install/restore packaging only."""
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
    configs = {}
    for path, digest in FACTORY_CONFIG_SOURCES.items():
        source = ROOT / FACTORY_DIR / Path(path).name
        require(sha(source) == digest, 'Reviewed factory config differs: ' + path)
        configs[path] = source
    output.mkdir(parents=True, mode=0o700)
    targets = {}
    for path in FACTORY_APP_SOURCES:
        name = Path(path).name
        (output / name).write_bytes(extracted[path])
        targets[target(path)] = name
    for path, source in configs.items():
        name = Path(path).name
        shutil.copyfile(source, output / name)
        targets[target(path)] = name
    manifest = {
        'profile': PROFILE, 'factory_stock': True, 'source_image': str(image_path),
        'targets': targets, 'files': {name: sha(output / name) for name in sorted(targets.values())},
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    verify(output)
    return output
