"""Offline rollback payload for the sole native-SI package; never HU transport.

Restore returns the factory P5092 state. The units this profile is installed on
carry the luka-dev app.img: its files are accepted before installation and
removed by restore, but never restored.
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
# luka-dev package files of that app.img: accepted pre-installation state only.
LUKA_APP_SOURCES = {
    'eso/hmi/lsd/jars/carplay_hook.jar': '8cec6088c9c6cf3a18259869716a65c30a81596f8a39d0fc67c37a3bebd59250',
    'eso/hmi/lsd/jars/carplay_hook.jar.bak': '8031eb73009a8b09fb9c8663b6b08c64ed51cb966ee374cb74845c8090ab8d37',
    'root/hooks/carplay_startup.sh': '775cbaf7cacb4666b8c4b4de0f3af2ef603c16bcc8c91efc482b63ec3388f347',
    'root/hooks/carplay_cleanup.sh': 'eee3291f448b7ee99c4c52f1d65d4e3151c725fa5b8704345a1451399dd9a887',
    'root/hooks/carplay_processes.sh': 'c606b088d86425dd7b8a83155c30363a38934e064b670ea2f46fc77f659873ad',
    'root/hooks/flag_atlas.rgba': 'b1985705eabcb0379bed9a5c0055694a4b3db7ac28cef29c57a9d7f2e619dd11',
    'root/hooks/libcarplay_hook.so': '34dabdcfda933be6bbc8085414f31fe052dded4c0c4a1075e2ac1793dd0f162a',
    'root/hooks/maneuver_render': '1004dc594a9f408793b91f69f75200ea71088e408caa3a9ed43bde4f6b517b30',
}
# luka-dev system configuration; dsistartup.json equals the factory file.
LUKA_CONFIG_SOURCES = {
    'eso/production/smartphone_integrator.json': (
        'deploy/native_wireless/luka-base/smartphone_integrator.json',
        '9b6a1c6ba99e8bc9fd01ed01b1141c75772f1544f0f9a01c2e58d93a23a09855'),
    'pf.conf': ('deploy/wireless/firewall/pf.conf.original',
                '458118519fcb1880b24ffb6fcd777203f5d750ba77fdfb6cccdce80cc3401581'),
    'pf.ecm0.conf': ('deploy/wireless/firewall/pf.ecm0.conf.original',
                     '0ab7f6621c2a2fa77c6060c6245f4c64b76b0396d80b634bcd6ca93b7bd780ff'),
    'pf.mlan0.conf': ('deploy/wireless/firewall/pf.mlan0.conf.original',
                      '318ac6727b9de6c61f1ec70e7360f52b21d4ec41b2c82a34ebb8993874b35bb8'),
    'pf.ppp0.conf': ('deploy/wireless/firewall/pf.ppp0.conf.original',
                     'c539296e8c3853065dd6b0c71b32d3149860252d51c1ac66e13591031f5a5c9a'),
}
FACTORY_DIR = 'deploy/native_wireless/factory'
# Stored names of luka-dev files carry this suffix next to the factory files.
LUKA_SUFFIX = '.luka-base'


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
    names = list(manifest['targets'].values()) + list(manifest['luka_base'].values())
    require(len(names) == len(set(names)) and set(names) == set(manifest['files']),
            'Native-SI recovery target inventory differs')
    return manifest


def target(path):
    system = path.startswith(('eso/production/', 'pf.'))
    return ('/mnt/system/etc/' if system else '/mnt/app/') + path


def prepare(output, image_path=IMAGE):
    """Prepare factory originals and the accepted luka-dev state for packaging only."""
    require(not output.exists(), 'Recovery output exists: ' + str(output))
    wanted = dict(FACTORY_APP_SOURCES, **LUKA_APP_SOURCES)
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
    luka_configs = {}
    for path, (source, digest) in LUKA_CONFIG_SOURCES.items():
        require(sha(ROOT / source) == digest, 'Reviewed luka-dev config differs: ' + path)
        luka_configs[path] = ROOT / source
    output.mkdir(parents=True, mode=0o700)
    targets = {}
    luka = {}
    for path in FACTORY_APP_SOURCES:
        name = Path(path).name
        (output / name).write_bytes(extracted[path])
        targets[target(path)] = name
    for path, source in configs.items():
        name = Path(path).name
        shutil.copyfile(source, output / name)
        targets[target(path)] = name
    for path in LUKA_APP_SOURCES:
        name = Path(path).name + LUKA_SUFFIX
        (output / name).write_bytes(extracted[path])
        luka[target(path)] = name
    for path, source in luka_configs.items():
        name = Path(path).name + LUKA_SUFFIX
        shutil.copyfile(source, output / name)
        luka[target(path)] = name
    manifest = {
        'profile': PROFILE, 'factory_stock': True, 'source_image': str(image_path),
        'targets': targets, 'luka_base': luka,
        'files': {name: sha(output / name) for name in sorted(list(targets.values()) + list(luka.values()))},
    }
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    verify(output)
    return output
