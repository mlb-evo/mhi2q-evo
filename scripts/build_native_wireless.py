#!/usr/bin/env python3
"""Full local rebuild of the sole native wireless SI installation package."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import native_wireless_recovery as recovery
import single_profile_bundle as single
import package_mib
from verify_native_wireless_readback import verify
from bt_bootstrap_bundle import validate_unified, validate_sources


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stock-jar', type=Path, default=ROOT / 'local_logs/p5092-analysis/P5092-lsd.jar')
    parser.add_argument('--baseline', type=Path,
                        default=ROOT / 'local_logs/carplay-manager-baseline/p5092-carplay-manager-capture',
                        help='Saved full P5092 build references; rollback is always the factory state')
    args = parser.parse_args()
    # All stages run locally. Imported installers are never invoked here.
    environment = dict(os.environ)
    environment['PYTHONPATH'] = str(ROOT / 'build/host-python-deps') + os.pathsep + environment.get('PYTHONPATH', '')
    subprocess.run([sys.executable, '-c', 'import unicorn'], env=environment, check=True)
    subprocess.run(['docker', 'info', '--format', '{{.ServerVersion}}'], cwd=ROOT, check=True)
    stages = [
        ['bash', 'scripts/build_java.sh', str(args.stock_jar.resolve())],
        ['bash', 'scripts/build_renderers.sh'],
        ['env', 'CARPLAY_VIDEO_MAIN=1', 'VIDEO_BUILD_DIR=' + str(ROOT / 'build/native-si-video'),
         'bash', 'scripts/build_airplay_video.sh'],
        ['sh', 'scripts/build_unified_manager_bootstrap.sh'],
        ['sh', 'scripts/build_carplay_manager.sh'],
        ['sh', 'scripts/build_si_hook.sh'],
    ]
    libraries = ROOT / 'local_logs/p5092-comm-libraries.hg55x9j0/files/lib'
    si = ROOT / 'local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator'
    for name, oracle in (('si-runtime-arm-verification.json', 'runtime-abi-oracle.so'),
                         ('si-runtime-optimized-arm-verification.json', 'runtime-optimized-abi-oracle.so')):
        stages.append([sys.executable, '-m', 'tools.firmware.emulate_p5092_runtime',
                       str(si), str(libraries / 'libutil.so'), str(libraries / 'libcomm.so'),
                       str(ROOT / 'build/si-wireless-check' / oracle), '--output', str(ROOT / 'build' / name)])
    stages.append([sys.executable, '-m', 'tools.firmware.emulate_p5092_unicode',
                   str(libraries / 'libutil.so'), str(ROOT / 'build/si-wireless-check/unicode-abi-oracle.so'),
                   '--output', str(ROOT / 'build/unicode-arm-verification.json')])
    for number, command in enumerate(stages, 1):
        print('Full rebuild stage %d/%d: %s' % (number, len(stages), ' '.join(command)), flush=True)
        subprocess.run(command, cwd=ROOT, env=environment, check=True)
    base = ROOT / 'build/native-wireless-recovery'
    if base.exists():
        if base.is_symlink() or not base.is_dir():
            raise ValueError('Invalid generated recovery output')
        shutil.rmtree(base)
    recovery.prepare(base)
    subprocess.run([sys.executable, 'scripts/package_native_wireless.py', '--baseline', str(args.baseline.resolve())],
                   cwd=ROOT, env=environment, check=True)
    verify_package(len(stages))
    # M.I.B. SD packages carry the same verified payload (deploy/mib).
    known = package_mib.package()
    report_path = ROOT / 'build/native-wireless-build-verification.json'
    report = json.loads(report_path.read_text())
    report['mib_package'] = {'folder': str(package_mib.OUTPUT), 'zip': str(package_mib.OUTPUT.with_suffix('.zip')),
                             'zip_sha256': digest(package_mib.OUTPUT.with_suffix('.zip')),
                             'update_bases': [entry['id'] for entry in known]}
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    print('M.I.B. SD package verification: PASS (%d earlier build(s) accepted as update base)' % len(known))


def verify_package(stage_count=9):
    package = ROOT / 'build/p5092-native-wireless'
    verify(package, expected=package)
    for name in tuple(row[0] for row in single.ENABLE_FILES):
        for suffix in ('', '.original', '.absent', '.retired'):
            if (package / (name + suffix)).exists():
                raise ValueError('Bundle carries a retired file: ' + name + suffix)
    if not single.is_single(package):
        raise ValueError('Full factory rollback contract missing')
    # The contract, not marker files, says what install and restore do.
    markers = sorted(p.name for p in package.iterdir()
                     if p.name.endswith(('.absent', '.retired', '.absent.cksum', '.retired.cksum')))
    if markers:
        raise ValueError('Bundle carries marker files: ' + ', '.join(markers))
    # Unused luka-dev files: install and restore remove them; the bundle never ships them.
    absent = single.factory_absent(package)
    if single.removed_on_install(package) != set(single.RETIRED):
        raise ValueError('Install must remove exactly the unused luka-dev files')
    for name in single.RETIRED:
        if (package / name).exists() or (package / (name + '.original')).exists() or name not in absent:
            raise ValueError('Unused luka-dev file must be removed on install and restore: ' + name)
    factory = recovery.verify(ROOT / 'build/native-wireless-recovery')
    restored = {target for name, target, _ in single.TARGETS if (package / (name + '.original')).is_file()}
    if restored != set(factory['targets']):
        raise ValueError('Restore differs from the factory state')
    if 'carplay_hook.jar' not in absent:
        raise ValueError('Factory state has no carplay_hook.jar')
    artifacts = {
        'carplay_hook.jar': ROOT / 'build/carplay_hook.jar',
        'maneuver_render': ROOT / 'build/maneuver_render',
        'libsi_wireless.so': ROOT / 'build/si-wireless/libsi_wireless.so',
        'si_loader_launcher': ROOT / 'build/si-wireless/si_loader_launcher',
        'smartphone_integrator.hook-host': ROOT / 'build/si-wireless/smartphone_integrator.hook-host',
        'libbt_loader_probe.so': ROOT / 'build/unified-manager-bootstrap/libbt_wireless.so',
        'bt_loader_launcher': ROOT / 'build/unified-manager-bootstrap/bt_loader_launcher',
        'btstack': ROOT / 'build/unified-manager-bootstrap/btstack.hook-host',
        'carplay_audio_service': ROOT / 'build/carplay-audio-service/carplay_audio_service',
    }
    artifacts.update({name: ROOT / 'build/carplay-manager' / name
                      for name in ('carplay_manager', 'identity_provider', 'mfi_auth_helper')})
    artifacts.update({name: ROOT / 'build/native-si-video' / name for name in
                      ('carplay_video_service', 'carplay_video_decoder', 'wireless_video_decoder', 'dmdt_capture')})
    installed = {name for name, _, _ in single.retained_targets(package)}
    missing = set(artifacts) - installed
    if missing:
        raise ValueError('Rebuilt runtime artifacts missing installation targets: ' + ', '.join(sorted(missing)))
    for name, path in artifacts.items():
        if digest(package / name) != digest(path):
            raise ValueError('Packaged artifact differs from full rebuild: ' + name)
    for name in single.MENU_SCRIPTS + ('mhi2q_evo.esd',):
        if digest(package / name) != digest(ROOT / 'deploy/mib' / name):
            raise ValueError('Packaged GEM menu differs from deploy/mib: ' + name)
    if not (package / single.BUILD_ID).read_text().startswith(
            subprocess.run(['git', 'rev-parse', '--short=10', 'HEAD'], cwd=ROOT,
                           capture_output=True, text=True, check=True).stdout.strip()):
        raise ValueError('Packaged build identity is not this commit')
    for name in ('framework.json.stock', 'si-manifest.json', 'receiver-manifest.json',
                 'replacement-files.tsv', 'restore-files.tsv'):
        if (package / name).exists():
            raise ValueError('Bundle carries a file the installation does not use: ' + name)
    import zipfile
    with zipfile.ZipFile(package / 'carplay_hook.jar') as jar:
        for name in ('com/luka/carplay/telephony/GatedPhoneService.class',
                     'com/luka/carplay/telephony/GatedPhoneListener.class',
                     'com/luka/carplay/telephony/GatedAddressBook.class',
                     'de/audi/app/combi/bap/app/phone/ServiceManagerPhone.class'):
            if name not in jar.namelist():
                raise ValueError('Packaged Java lacks the VC telephone bridge: ' + name)
        if 'com/luka/carplay/rgd/vc-text.bin' not in jar.namelist():
            raise ValueError('Packaged Java lacks the embedded VC text data (vc-text.bin)')
    wireless = ROOT / 'build/unified-manager-bootstrap'
    manifest = json.loads((wireless / 'bundle-manifest.json').read_text())
    validate_unified(wireless, manifest)
    validate_sources(ROOT, manifest)
    if (package / 'identity.bin').exists() or (wireless / 'identity.bin').exists() or 'identity.bin' in manifest:
        raise ValueError('Build must not contain persistent pairing keys')
    config = (wireless / 'bt_wireless_config.h').read_text()
    if any(name in config for name in ('bw_identity_image', 'bw_ssid', 'bw_password', 'bw_channel', 'bw_component')) or b'/mnt/persist/wcp-receiver.identity' in (wireless / 'libbt_wireless.so').read_bytes():
        raise ValueError('BT hook must not embed pairing keys or saved Wi-Fi configuration')
    hook = (wireless / 'libbt_wireless.so').read_bytes()
    if manifest.get('wifi_credentials_source') != 'live_persistence_uap0_psk_verified' or not all(
            marker in hook for marker in (b'live_persistence_uap0_psk_verified',
                                          b's:0x01b800e1:39', b'wireless_wifi stage=')):
        raise ValueError('BT hook lacks the current live Wi-Fi credential reader')
    from tools.firmware.embed_stock_renderer_resources import verify_binary
    renderer_resources = verify_binary(package / 'maneuver_render')
    report = {'renderer_resources': renderer_resources, 'status': 'PASS', 'hardware_validated': False, 'build_stages': stage_count,
              'profile': single.PROFILE.decode().strip(), 'package': str(package),
              'files': {name: digest(package / name) for name in artifacts},
              'receiver_owner': 'carplay_manager embedded wireless core',
              'bt_receiver_image': 'excluded; BT hook embeds all freshly built helpers',
              'restore': 'factory state: stock files and PF, absence of every other target'}
    (ROOT / 'build/native-wireless-build-verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Full native wireless SI rebuild and package verification: PASS')


if __name__ == '__main__':
    main()
