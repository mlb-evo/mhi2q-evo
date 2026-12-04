#!/usr/bin/env python3
"""Verify local/grouped readbacks against the retained LOCAL bundle. No transport."""
import argparse
import hashlib
import unified_manager_bundle as unified_bundle
import single_profile_bundle as single
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUNDLE = ROOT / 'build/p5092-native-wireless'
# Historical pre-single-profile readback contract. New bundles use single.TARGETS
# and contain no pairing key payload; frozen recovery sessions retain this list.
INSTALL = ('smartphone_integrator.hook-host', 'si_loader_launcher', 'bt_loader_launcher', 'carplay_hook.jar', 'libsi_wireless.so',
           'libbt_loader_probe.so', 'si_wireless.enabled', 'bt_loader_probe.arm', 'identity.bin',
           'pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf')
VIDEOS = ('carplay_video_service', 'carplay_video_decoder', 'wireless_video_decoder')
PFS = ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf')


def sha(path):
    if not path.is_file() or path.is_symlink():
        raise ValueError('Missing/nonregular file: ' + path.name)
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(folder, mode=None, expected=BUNDLE):
    if folder.is_symlink() or not folder.is_dir():
        raise ValueError('Invalid readback directory')
    if mode is not None:
        # The frozen local bundle is the authority. Remote readback contains
        # installed files only; downloading the upload again adds no evidence.
        verify(expected, expected=expected)
        verify_installed(folder, mode, expected)
        return
    lines = (expected / 'SHA256SUMS').read_text().splitlines()
    for line in lines:
        digest, name = line.split('  ', 1)
        if Path(name).name != name or sha(folder / name) != digest:
            raise ValueError('Bundle SHA-256 mismatch: ' + name)
    if (folder / 'SHA256SUMS').read_bytes() != (expected / 'SHA256SUMS').read_bytes():
        raise ValueError('Checksum index differs from retained local bundle')


def verify_installed(folder, mode, expected):
    if single.is_single(expected):
        if mode not in ('install', 'restore'):
            raise ValueError('Invalid verification mode')
        return single.verify_readback(folder, mode, expected, sha)
    if unified_bundle.is_unified(expected):
        unified_bundle.verify_readback(folder, mode, expected, sha)
    known_java = {sha(expected / ('carplay_hook.jar' + suffix))
                  for suffix in ('.original', '.alternate.original')}
    backup_sha = sha(folder / 'readback.carplay_hook.jar.before-native-si')
    if backup_sha not in known_java:
        raise ValueError('Unknown full pre-native Java backup')
    mapping = {'smartphone_integrator.stock': 'smartphone_integrator.original',
               'btstack.stock': 'btstack.original'}
    if mode == 'install':
        mapping.update({name: name for name in INSTALL})
    elif mode == 'restore':
        mapping.update({name: name for name in ('smartphone_integrator.original', 'btstack.original')})
        mapping.update({name + '.original': name + '.original' for name in PFS})
        if sha(folder / 'readback.carplay_hook.jar.restored') != backup_sha:
            raise ValueError('Restored Java differs from actual pre-native backup')
    else:
        raise ValueError('Invalid verification mode')
    # Older retained sessions did not replace video binaries.
    for name in VIDEOS:
        if (expected / name).is_file():
            suffix = '' if mode == 'install' else '.original'
            mapping[name + suffix] = name + suffix
    for name, original in mapping.items():
        if sha(folder / ('readback.' + name)) != sha(expected / original):
            raise ValueError('Installed full-file mismatch: ' + name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--mode', choices=('install', 'restore'))
    args = parser.parse_args()
    verify(args.folder, args.mode)
    print('Local SHA-256 and complete-file verification: PASS' + (' (' + args.mode + ')' if args.mode else ''))
