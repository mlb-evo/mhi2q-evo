#!/usr/bin/env python3
"""M.I.B. SD package of the verified native wireless SI bundle. No HU access.

  package_mib.py package        build/p5092-native-wireless -> build/p5092-native-wireless-mib(.zip)

One package: mod/custom.sh installs or updates; the GEM menu it installs
covers status, restore and log collection.
  package_mib.py record BUNDLE  accept an earlier installed bundle as an SD update base

The SD bundle is the verified bundle plus checksum sets of earlier builds
(build/mib-history), so the on-unit installer can update one of them without
a host session. Payload bytes are the same as for the SSH path.
"""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import single_profile_bundle as single
from verify_native_wireless_bundle import verify

SOURCE = ROOT / 'build/p5092-native-wireless'
OUTPUT = ROOT / 'build/p5092-native-wireless-mib'
HISTORY = ROOT / 'build/mib-history'
MIB = ROOT / 'deploy/mib'
# Policy: how many earlier builds one SD bundle accepts as an update base.
KNOWN_BUILD_LIMIT = 16
BUNDLE_DIR = 'mhi2q-evo'
LOG_DIR = 'mhi2q-evo-logs'
FAT_FORBIDDEN = set('<>:"\\|?*')


def crc(data):
    return subprocess.check_output(['cksum'], input=data).decode()


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def token_of(bundle):
    token = (bundle / 'transaction-token').read_text().strip()
    if len(token) != 32 or any(c not in '0123456789abcdef' for c in token):
        raise ValueError('Invalid transaction token: ' + str(bundle))
    return token


def record(bundle):
    """Keep the installed checksums of a verified bundle for later SD updates."""
    bundle = bundle.resolve()
    verify(bundle, expected=bundle)
    if not single.is_single(bundle):
        raise ValueError('Not a single native SI profile bundle: ' + str(bundle))
    token = token_of(bundle)
    entry = HISTORY / (token + '.json')
    if entry.exists():
        return entry
    build = bundle / single.BUILD_ID
    HISTORY.mkdir(parents=True, exist_ok=True)
    entry.write_text(json.dumps({
        'id': token, 'build': build.read_text().strip() if build.is_file() else None,
        'recorded': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        'cksums': single.expected_cksums(bundle, crc),
    }, indent=2) + '\n')
    return entry


def known_builds(current):
    entries = []
    if HISTORY.is_dir():
        for path in HISTORY.glob('*.json'):
            entry = json.loads(path.read_text())
            # Older entries may list targets the profile no longer touches.
            names = {name for name, _, _ in single.TARGETS}
            # The reviewed profile addition was untouched by every older build:
            # stock MediaLauncher plus an absent preload. Require the complete
            # previous target inventory, never fill arbitrary missing entries.
            import single_profile_history as history
            prior = {name for name, _, _ in history.PRE_MEDIA_TARGETS}
            added = names - prior
            if prior <= set(entry['cksums']) and added == {'medialauncher.json', 'libcarplay_media.so'}:
                from media_preload_bundle import STOCK_CKSUM
                entry['cksums'].setdefault('medialauncher.json', STOCK_CKSUM + '\n')
                entry['cksums'].setdefault('libcarplay_media.so', 'absent\n')
            if entry['id'] != current and names <= set(entry['cksums']):
                entry['cksums'] = {name: entry['cksums'][name] for name in sorted(names)}
                entries.append(entry)
    entries.sort(key=lambda entry: entry['recorded'], reverse=True)
    return entries[:KNOWN_BUILD_LIMIT]


def write_sd_bundle(source, destination, known):
    shutil.copytree(source, destination, symlinks=False)
    for path in destination.iterdir():
        if path.name.startswith('readback.'):
            raise ValueError('Source bundle contains readback files')
    if known:
        ids = ''.join(entry['id'] + '\n' for entry in known)
        (destination / 'known-builds').write_text(ids)
        (destination / 'known-builds.cksum').write_text(crc(ids.encode()))
        for entry in known:
            for name, value in entry['cksums'].items():
                (destination / ('%s.known.%s.cksum' % (name, entry['id']))).write_text(value)
    (destination / 'SHA256SUMS').write_text(''.join(
        sha(path) + '  ' + path.name + '\n'
        for path in sorted(destination.iterdir()) if path.name != 'SHA256SUMS'))
    verify(destination, expected=destination)


def check_fat(folder):
    seen = set()
    for path in sorted(folder.rglob('*')):
        relative = path.relative_to(folder)
        if path.is_symlink():
            raise ValueError('FAT cannot hold a symlink: ' + str(relative))
        for part in relative.parts:
            if part.startswith('._') or part == '.DS_Store' or FAT_FORBIDDEN & set(part) or part.endswith(('.', ' ')):
                raise ValueError('Not a FAT-safe name: ' + str(relative))
        key = str(relative).lower()
        if key in seen:
            raise ValueError('FAT case collision: ' + str(relative))
        seen.add(key)


def write_zip(folder, archive):
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as output:
        for path in sorted(folder.rglob('*')):
            name = path.relative_to(folder).as_posix()
            info = zipfile.ZipInfo(name + ('/' if path.is_dir() else ''), (2026, 1, 1, 0, 0, 0))
            mode = 0o755 if path.is_dir() or path.suffix == '.sh' or path.stat().st_mode & 0o111 else 0o644
            info.external_attr = ((0o040000 if path.is_dir() else 0o100000) | mode) << 16
            if path.is_dir():
                output.writestr(info, b'')
            else:
                info.compress_type = zipfile.ZIP_DEFLATED
                output.writestr(info, path.read_bytes())


def package(source=SOURCE, output=OUTPUT):
    verify(source, expected=source)
    if not single.is_single(source):
        raise ValueError('Full baseline rollback contract missing')
    token = token_of(source)
    known = known_builds(token)
    stage = output.parent / (output.name + '.stage')
    for path in (stage, output, output.with_suffix('.zip')):
        if path.is_symlink() or path.is_file():
            path.unlink()
        elif path.exists():
            shutil.rmtree(path)
    stage.mkdir(parents=True)
    try:
        mod = stage / 'mod'
        mod.mkdir()
        for name in ('custom.sh', 'command.sh'):
            shutil.copyfile(MIB / name, mod / name)
        (mod / LOG_DIR).mkdir()
        shutil.copyfile(MIB / 'logs-readme.txt', mod / LOG_DIR / 'README.txt')
        write_sd_bundle(source, mod / BUNDLE_DIR, known)
        for path in mod.rglob('*.sh'):
            path.chmod(0o755)
        check_fat(stage)
        stage.rename(output)
    finally:
        if stage.exists():
            shutil.rmtree(stage)
    write_zip(output, output.with_suffix('.zip'))
    verify_package(output, source)
    record(source)
    return known


def verify_package(output=OUTPUT, source=SOURCE):
    """The SD bundle carries the exact verified payload; the zip equals the folder."""
    check_fat(output)
    payload = {line.split('  ', 1)[1]: line.split('  ', 1)[0]
               for line in (source / 'SHA256SUMS').read_text().splitlines()}
    if {path.name for path in output.iterdir()} != {'mod'}:
        raise ValueError('SD package must hold only the mod folder')
    mod = output / 'mod'
    if {path.name for path in mod.iterdir()} != {'custom.sh', 'command.sh', LOG_DIR, BUNDLE_DIR}:
        raise ValueError('Unexpected SD mod folder contents')
    for name in ('custom.sh', 'command.sh'):
        if (mod / name).read_bytes() != (MIB / name).read_bytes():
            raise ValueError('SD entry script differs: ' + name)
    if not (mod / LOG_DIR).is_dir():
        raise ValueError('SD log folder missing')
    bundle = mod / BUNDLE_DIR
    verify(bundle, expected=bundle)
    for name, digest in payload.items():
        if sha(bundle / name) != digest:
            raise ValueError('SD bundle payload differs from the verified bundle: ' + name)
    extra = {path.name for path in bundle.iterdir()} - set(payload) - {'SHA256SUMS'}
    if any(not (name == 'known-builds' or name == 'known-builds.cksum' or '.known.' in name)
           for name in extra):
        raise ValueError('Unexpected SD bundle files: ' + ', '.join(sorted(extra)))
    with zipfile.ZipFile(output.with_suffix('.zip')) as archive:
        names = {name.rstrip('/') for name in archive.namelist()}
        files = {path.relative_to(output).as_posix() for path in output.rglob('*')}
        if names != files:
            raise ValueError('Zip contents differ from the SD package folder')
        for path in output.rglob('*'):
            if path.is_file() and archive.read(path.relative_to(output).as_posix()) != path.read_bytes():
                raise ValueError('Zip file differs: ' + str(path.relative_to(output)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('package')
    recorder = commands.add_parser('record')
    recorder.add_argument('bundle', type=Path)
    args = parser.parse_args()
    if args.command == 'record':
        print('Recorded SD update base: ' + str(record(args.bundle)))
        return
    known = package()
    print('M.I.B. SD package: %s (+ .zip); accepts %d earlier build(s) as update base'
          % (OUTPUT, len(known)))


if __name__ == '__main__':
    main()
