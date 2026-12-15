#!/usr/bin/env python3
"""Full local rebuild of the sole native wireless SI installation package."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import native_wireless_recovery as recovery
import single_profile_bundle as single
import package_mib
from verify_native_wireless_bundle import verify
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
        ['sh', 'scripts/build_media_hook.sh'],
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
    # The M.I.B. SD package carries the same verified payload (deploy/mib).
    known = package_mib.package()
    report_path = ROOT / 'build/native-wireless-build-verification.json'
    report = json.loads(report_path.read_text())
    report['mib_package'] = {'folder': str(package_mib.OUTPUT), 'zip': str(package_mib.OUTPUT.with_suffix('.zip')),
                             'zip_sha256': digest(package_mib.OUTPUT.with_suffix('.zip')),
                             'update_bases': [entry['id'] for entry in known]}
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    print('M.I.B. SD package verification: PASS (%d earlier build(s) accepted as update base)' % len(known))


def defined_symbols(path):
    """Read our unstripped ELF32 build's symbol table without executing it."""
    raw = path.read_bytes()
    elf32_le = b'\x7fELF\x01\x01'
    symbol_table_type = 2
    section_format, symbol_format = '<10I', '<IIIBBH'
    if not raw.startswith(elf32_le):
        raise ValueError('Expected little-endian ELF32: ' + str(path))
    offset = struct.unpack_from('<I', raw, 32)[0]
    size, count = struct.unpack_from('<HH', raw, 46)
    if size != struct.calcsize(section_format) or offset + size * count > len(raw):
        raise ValueError('Invalid ELF section table: ' + str(path))
    sections = [struct.unpack_from(section_format, raw, offset + i * size) for i in range(count)]
    names = set()
    found = False
    for section in sections:
        if section[1] != symbol_table_type:
            continue
        found = True
        if section[6] >= count or section[9] != struct.calcsize(symbol_format):
            raise ValueError('Invalid build symbol table: ' + str(path))
        strings = sections[section[6]]
        table = raw[strings[4]:strings[4] + strings[5]]
        for at in range(section[4], section[4] + section[5], section[9]):
            name, _, _, _, _, owner = struct.unpack_from(symbol_format, raw, at)
            if owner and name < len(table):
                end = table.find(b'\0', name)
                if end >= 0:
                    names.add(table[name:end].decode('ascii', errors='replace'))
    if not found:
        raise ValueError('Build ownership check requires unstripped symbols: ' + str(path))
    return names


def verify_guidance_ownership(package):
    renderer = defined_symbols(package / 'maneuver_render')
    manager = defined_symbols(package / 'carplay_manager')
    forbidden = ('cr_stock_psf_open', 'cr_stock_psf_query', 'cr_stock_psf_provider_', 'cr_map_match',
                 'cr_stock_psf_lane_split', 'cr_stock_psf_scene_lane_split', 'cr_stock_psf_catalog_')
    if any(name.startswith(forbidden) for name in renderer):
        raise ValueError('Map acquisition/matching must not be linked into maneuver_render')
    required = {'cp_guidance_update', 'cp_exit_junction_from_lanes', 'cp_exit_identifiers_build',
                'cp_guidance_resolve_diagram',
                'cr_stock_psf_catalog_scan_stock', 'cr_stock_psf_catalog_open', 'cr_map_match_traced', 'cr_stock_psf_lane_split',
                'cr_stock_psf_scene_lane_split'}
    renderer_required = {'cp_scene_receive',
                         'cr_stock_exit_road_scene', 'cr_stock_exit_road_emit',
                         'cr_stock_exit_road_camera_center', 'cr_stock_exit_curve_arrow_cut',
                         'cr_stock_runtime_native_road_mesh', 'render_exitview'}
    if not required.issubset(manager) or not renderer_required.issubset(renderer):
        raise ValueError('Manager-owned guidance or ordinary ExitView renderer missing')
    return {'owner': 'carplay_manager', 'renderer_map_io_and_matching': 'absent',
            'renderer_scene_consumer': 'present',
            'psf_lane_split': 'manager-owned PSF reader and resolved lane publication',
            'ordinary_exitview': 'manager identifier admission and renderer scene generator present',
            'phone_diagram': 'manager schematic and independent HUD source',
            'exitview_geometry': 'stock model, axes, strips, markings, arrows and still camera present'}


def verify_package(stage_count=10):
    package = ROOT / 'build/p5092-native-wireless'
    verify(package, expected=package)
    if not single.is_single(package):
        raise ValueError('Full factory rollback contract missing')
    absent = single.factory_absent(package)
    # The bundle carries factory checksums only; install keeps TARGET.original on the unit.
    if single.factory_cksums(package) != single.factory(ROOT):
        raise ValueError('Restore differs from the factory state')
    carried = sorted(path.name for path in package.iterdir()
                     if path.name.endswith((single.ORIGINAL_SUFFIX, '.absent', '.retired')))
    if carried:
        raise ValueError('Bundle carries factory files or markers: ' + ', '.join(carried))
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
        'libcarplay_media.so': ROOT / 'build/p5092-media-hook/libcarplay_media.so',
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
    import media_preload_bundle
    media_preload_bundle.validate(package / 'medialauncher.json')
    if not {'fp_lookup_ticket', 'fp_p5092_query'} <= defined_symbols(package / 'libcarplay_media.so'):
        raise ValueError('Packaged Media preload lacks the native entry bridge')
    for name in single.MENU_SCRIPTS + ('mhi2q_evo.esd',):
        if digest(package / name) != digest(ROOT / 'deploy/mib' / name):
            raise ValueError('Packaged GEM menu differs from deploy/mib: ' + name)
    if not (package / single.BUILD_ID).read_text().startswith(
            subprocess.run(['git', 'rev-parse', '--short=10', 'HEAD'], cwd=ROOT,
                           capture_output=True, text=True, check=True).stdout.strip()):
        raise ValueError('Packaged build identity is not this commit')
    for name in ('framework.json.stock', 'si-manifest.json', 'receiver-manifest.json', 'unified-manager.md',
                 'replacement-files.tsv', 'restore-files.tsv'):
        if (package / name).exists():
            raise ValueError('Bundle carries a file the installation does not use: ' + name)
    import zipfile
    with zipfile.ZipFile(package / 'carplay_hook.jar') as jar:
        for name in ('com/luka/carplay/telephony/GatedPhoneService.class',
                     'com/luka/carplay/telephony/GatedPhoneListener.class',
                     'com/luka/carplay/telephony/GatedAddressBook.class',
                     'de/audi/app/combi/bap/app/phone/ServiceManagerPhone.class',
                     'com/luka/carplay/rgd/GuidanceScene.class',
                     'com/luka/carplay/playback/P5092FilePlayer.class',
                     'com/luka/carplay/playback/P5092PlaybackAudio.class',
                     'com/luka/carplay/playback/P5092PlaybackAudio$Replay.class',
                     'de/audi/app/media/content/media/fileplayer/JobSessionOpen.class',
                     'de/audi/app/media/content/media/fileplayer/FilePlayerSession.class',
                     'de/audi/app/media/content/media/fileplayer/content/JobAttachSession.class',
                     'de/audi/app/media/content/media/fileplayer/content/JobDettachSession.class',
                     'de/audi/app/media/content/media/fileplayer/content/AbstractFilePlayerJob.class',
                     'de/audi/app/media/content/media/fileplayer/content/FilePlayerContent$SessionPlayer$1.class',
                     'de/audi/app/terminalmode/audio/AudioManager$AudioFocusClient$1.class',
                     'com/luka/carplay/playback/P5092VideoDisplay.class',
                     'com/luka/carplay/playback/PlaybackEndpoint.class',
                     'com/luka/carplay/playback/PlaybackWire.class',
                     'com/luka/carplay/playback/PlaybackTrace.class',
                     'de/audi/app/media/content/media/fileplayer/content/JobPlayURL.class',
                     'de/audi/app/media/content/media/fileplayer/JobSessionClose.class',
                     'de/audi/app/terminalmode/ExternalEventsListener.class',
                     'com/luka/carplay/core/PlaybackModule.class',
                     'com/luka/carplay/playback/NativeEntrySource$MediaOwner.class',
                     'de/audi/app/media/content/media/fileplayer/FilePlayerController.class',
                     'com/luka/carplay/playback/NativeEntrySource.class',
                     'com/luka/carplay/playback/NativeEntrySource$Handle.class',
                     'com/luka/carplay/playback/NativeEntrySource$Target.class',
                     'de/audi/app/media/content/media/fileplayer/content/FilePlayerContent.class',
                     'de/audi/app/media/content/media/fileplayer/content/FilePlayerContent$SessionPlayer.class',
                     'de/audi/app/media/dsi/media/MediaDSIPlayerControllerImpl.class',
                     'de/audi/app/media/dsi/media/MediaDSIPlayerListener.class'):
            if name not in jar.namelist():
                raise ValueError('Packaged Java lacks a required bridge: ' + name)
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
    guidance_ownership = verify_guidance_ownership(package)
    report = {'guidance_ownership': guidance_ownership,
              'renderer_resources': renderer_resources, 'status': 'PASS', 'hardware_validated': False, 'build_stages': stage_count,
              'profile': single.PROFILE.decode().strip(), 'package': str(package),
              'files': {name: digest(package / name) for name in artifacts},
              'receiver_owner': 'carplay_manager embedded wireless core',
              'bt_receiver_image': 'excluded; BT hook embeds all freshly built helpers',
              'restore': 'factory state: stock files and PF, absence of every other target'}
    (ROOT / 'build/native-wireless-build-verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Full native wireless SI rebuild and package verification: PASS')


if __name__ == '__main__':
    main()
