"""Complete native SI installation and factory-state rollback contract; no HU access."""

# Historical identifier of this single profile; restore now means factory state.
PROFILE = b'native-si-app-image-base-v1\n'
CONFIG_TARGET = '/mnt/system/etc/eso/production/'
HOOK_TARGET = '/mnt/app/root/hooks/'
# name, destination, installation mode. The installer commits the entry
# points (install_native_wireless.sh ENTRY) last and restores them first.
# Contract of the enable-file removal build, before restore became factory state.
PRE_FACTORY_TARGETS = (
    ('si_loader_launcher', '/mnt/app/eso/bin/apps/smartphone_integrator', '755'),
    ('bt_loader_launcher', '/mnt/app/eso/bin/apps/btstack', '755'),
    ('carplay_hook.jar', '/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar', '644'),
    ('smartphone_integrator.json', CONFIG_TARGET + 'smartphone_integrator.json', '644'),
    ('dsistartup.json', CONFIG_TARGET + 'dsistartup.json', '644'),
) + tuple((name, HOOK_TARGET + name, mode) for name, mode in (
    ('smartphone_integrator.hook-host', '755'), ('libsi_wireless.so', '600'),
    ('libbt_loader_probe.so', '600'), ('carplay_manager', '755'),
    ('identity_provider', '755'), ('mfi_auth_helper', '755'), ('carplay_audio_service', '755'),
    ('carplay_video_service', '755'), ('carplay_video_decoder', '755'),
    ('wireless_video_decoder', '755'), ('dmdt_capture', '755'), ('carplay_video_supervisor.sh', '755'),
    ('maneuver_render', '755'), ('flag_atlas.rgba', '644'),
    ('carplay_startup.sh', '755'), ('carplay_processes.sh', '755'), ('carplay_cleanup.sh', '755'),
    ('smartphone_integrator.stock', '755'), ('btstack', '755'),
)) + tuple((name, '/mnt/system/etc/' + name, '644') for name in
          ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf'))
RETIRED_DIO = ('libcarplay_hook.so', HOOK_TARGET + 'libcarplay_hook.so', '755')
FACTORY_TARGETS = PRE_FACTORY_TARGETS[:-4] + (RETIRED_DIO,) + PRE_FACTORY_TARGETS[-4:]
# luka-dev files the profile does not use. Install and restore both remove them:
# the bundle carries no payload or original for them.
RETIRED = ('libcarplay_hook.so', 'carplay_startup.sh', 'carplay_processes.sh',
           'carplay_cleanup.sh', 'flag_atlas.rgba')
# Earlier contracts; an installed build may still carry one of them. They also
# listed the enable files and the retired DIO library libcarplay_hook.so.
ENABLE_FILES = (('si_wireless.enabled', HOOK_TARGET + 'si_wireless.enabled', '444'),
                ('bt_loader_probe.arm', HOOK_TARGET + 'bt_loader_probe.arm', '444'),
                ('carplay_video_auto.enabled', HOOK_TARGET + 'carplay_video_auto.enabled', '644'))
_RENDERER = PRE_FACTORY_TARGETS.index(('maneuver_render', HOOK_TARGET + 'maneuver_render', '755'))
PRE_ENABLE_REMOVAL_TARGETS = (
    PRE_FACTORY_TARGETS[:_RENDERER] + (RETIRED_DIO,) + PRE_FACTORY_TARGETS[_RENDERER:-4] + ENABLE_FILES +
    PRE_FACTORY_TARGETS[-4:])
PRE_AUDIO_TARGETS = tuple(row for row in PRE_ENABLE_REMOVAL_TARGETS if row[0] != 'carplay_audio_service')
# GEM menu (deploy/mib). GEM loads engdefs/*.esd; the entries run the hook scripts.
ENGDEFS_TARGET = '/mnt/app/eso/hmi/engdefs/'
MENU_SCRIPTS = ('mhi2q_evo_gem.sh', 'mhi2q_evo_status.sh', 'mhi2q_evo_install.sh',
                'mhi2q_evo_restore.sh', 'mhi2q_evo_collect.sh')
BUILD_ID = 'mhi2q_evo.build'
MENU_TARGETS = (('mhi2q_evo.esd', ENGDEFS_TARGET + 'mhi2q_evo.esd', '644'),) + tuple(
    (name, HOOK_TARGET + name, '755') for name in MENU_SCRIPTS) + (
    (BUILD_ID, HOOK_TARGET + BUILD_ID, '644'),)
# Factory-restore contract before the GEM menu; an installed build may still carry it.
PRE_MENU_TARGETS = FACTORY_TARGETS
TARGETS = FACTORY_TARGETS + MENU_TARGETS
REPORT = 'readback.report'
REPORT_FORMAT = 'mhi2q-evo-report-v1'


# profile-targets.txt columns 4 and 5: what install does with the target and
# what restore returns it to. Earlier builds had three columns and carried
# NAME.retired and NAME.absent marker files instead.
INSTALL_PAYLOAD = 'install'
INSTALL_REMOVE = 'remove'
FACTORY_ORIGINAL = 'original'
FACTORY_ABSENT = 'absent'


def contract_bytes(targets, factory_absent=None):
    """Three-column contract of earlier builds, or the current one when the
    names absent from the factory state are given."""
    if factory_absent is None:
        return ''.join('|'.join(row) + '\n' for row in targets).encode()
    return ''.join('|'.join(row + (
        INSTALL_REMOVE if row[0] in RETIRED else INSTALL_PAYLOAD,
        FACTORY_ABSENT if row[0] in factory_absent else FACTORY_ORIGINAL)) + '\n'
        for row in targets).encode()


def contract_rows(bundle):
    """(name, target, permissions, install, factory) of a current or frozen bundle."""
    contract = (bundle / 'profile-targets.txt').read_bytes()
    rows = [tuple(line.split('|')) for line in contract.decode().splitlines()]
    if rows and all(len(row) == 5 for row in rows):
        absent = {row[0] for row in rows if row[4] == FACTORY_ABSENT}
        if (tuple(row[:3] for row in rows) != TARGETS or
                contract != contract_bytes(TARGETS, absent)):
            raise ValueError('Unsupported native SI target contract')
        return rows
    for targets in (TARGETS, PRE_MENU_TARGETS, PRE_FACTORY_TARGETS, PRE_ENABLE_REMOVAL_TARGETS,
                    PRE_AUDIO_TARGETS):
        if contract == contract_bytes(targets):
            return [row + (
                INSTALL_REMOVE if (bundle / (row[0] + '.retired')).is_file() else INSTALL_PAYLOAD,
                FACTORY_ABSENT if (bundle / (row[0] + '.absent')).is_file() else FACTORY_ORIGINAL)
                for row in targets]
    raise ValueError('Unsupported native SI target contract')


def retained_targets(bundle):
    """Keep frozen earlier installation proofs and recovery usable."""
    return tuple(row[:3] for row in contract_rows(bundle))


def removed_on_install(bundle):
    return {row[0] for row in contract_rows(bundle) if row[3] == INSTALL_REMOVE}


def factory_absent(bundle):
    """Names the factory state lacks: restore removes them."""
    return {row[0] for row in contract_rows(bundle) if row[4] == FACTORY_ABSENT}


def validate_update_contract(previous, current):
    old_targets = retained_targets(previous)
    new_targets = retained_targets(current)
    if old_targets == new_targets:
        return
    # An update may only drop the enable files and add targets the factory
    # state lacks: the audio service, the retired DIO library it removes and
    # the GEM menu.
    if new_targets != TARGETS:
        raise ValueError('Previous installation contract differs: profile-targets.txt')
    absent = factory_absent(current)
    for name, _, _ in set(new_targets) - set(old_targets):
        if name not in absent:
            raise ValueError('Added target baseline must be absent: ' + name)


def left_absent(old_bundle, name):
    """True when an earlier build had no current target NAME or removed it."""
    return name not in {row[0] for row in retained_targets(old_bundle)} or (
        name in removed_on_install(old_bundle))


def previous_cksum(old_bundle, name, crc):
    """Installed bytes an earlier build left at a current target; 'absent' if it had none."""
    return b'absent\n' if left_absent(old_bundle, name) else crc((old_bundle / name).read_bytes())


def expected_cksums(bundle, crc):
    """Installed cksum text per current target name; 'absent' for files a build removes or lacks."""
    return {name: 'absent\n' if left_absent(bundle, name) else crc((bundle / name).read_bytes())
            for name, _, _ in TARGETS}


def verify_report(path, mode, expected, crc):
    """Compare the installer's on-unit readback.report with the retained bundle."""
    lines = path.read_text().splitlines()
    token = (expected / 'transaction-token').read_text().strip()
    if lines[:3] != [REPORT_FORMAT, 'mode|' + mode, 'token|' + token]:
        raise ValueError('Report header differs from this bundle and mode')
    targets = retained_targets(expected)
    removed = removed_on_install(expected) if mode == 'install' else factory_absent(expected)
    if len(lines) != 3 + len(targets):
        raise ValueError('Report target count differs')
    for line, (name, target, _) in zip(lines[3:], targets):
        value, _, reported_target = line.rpartition('|')
        if reported_target != target:
            raise ValueError('Report target differs: ' + target)
        if name in removed:
            wanted = 'absent'
        else:
            wanted = crc((expected / (name + ('.original' if mode == 'restore' else ''))).read_bytes()).strip()
        if value != wanted:
            raise ValueError('Reported installed file differs: ' + name)


def is_single(bundle):
    marker = bundle / 'single-profile'
    return marker.is_file() and not marker.is_symlink() and marker.read_bytes() == PROFILE


def augment(sources, root):
    """Add all prerequisites and exact factory/absence rollback bytes."""
    import native_wireless_recovery as recovery
    base = root / 'build/native-wireless-recovery'
    manifest = recovery.verify(base)
    # Restore returns the factory state: its files, or the absence of every other target.
    factory = {target: base / name for target, name in manifest['targets'].items()}
    sources.update({
        'maneuver_render': root / 'build/maneuver_render',
        'carplay_video_supervisor.sh': root / 'deploy/servicemgr/carplay_video_supervisor.sh',
        'dsistartup.json': root / 'deploy/dsistartup.json',
        'dmdt_capture': root / 'build/native-si-video/dmdt_capture',
        'smartphone_integrator.stock': sources['smartphone_integrator.original'],
        'btstack': sources.get('btstack.hook-host', sources['btstack.original']),
        'single-profile': root / 'deploy/native_wireless/single-profile',
        'install_native_wireless.sh': root / 'deploy/native_wireless/install_native_wireless.sh',
        'mhi2q_evo.esd': root / 'deploy/mib/mhi2q_evo.esd',
    })
    sources.update({name: root / 'deploy/mib' / name for name in MENU_SCRIPTS})
    sources.pop('btstack.hook-host', None)
    for name, target, mode in TARGETS:
        for suffix in ('.original', '.absent', '.retired'):
            sources.pop(name + suffix, None)
        if name in RETIRED:
            # SI launches the manager directly and carplay_video_service launches
            # the embedded-artwork renderer: the luka-dev chain is never used.
            sources.pop(name, None)
        if target in factory:
            sources[name + '.original'] = factory[target]
    for name in list(sources):
        if name.startswith('dependency.') or name in (
                'carplay_hook.jar.alternate.original', 'smartphone_integrator.original',
                'smartphone_integrator.json.stock', 'usb-migration.json'):
            sources.pop(name)
    return sources


def write_contract(stage):
    (stage / 'profile-targets.txt').write_bytes(contract_bytes(TARGETS, {
        name for name, _, _ in TARGETS if not (stage / (name + '.original')).is_file()}))


def listing(bundle, mode):
    """Local file, destination and purpose of every target, from the contract.

    Shown to the user before an upload; the bundle carries no separate list."""
    menu = {row[0] for row in MENU_TARGETS}
    rows = []
    for name, target, _, install, factory in contract_rows(bundle):
        if mode == 'install':
            if install == INSTALL_REMOVE:
                rows.append(('-', target, 'remove unused luka-dev file'))
            elif name in menu:
                rows.append((name, target, 'GEM menu MHI2Q-EVO (status, install, restore, logs)'))
            else:
                rows.append((name, target, 'complete native wireless SI replacement'))
        elif factory == FACTORY_ORIGINAL:
            rows.append((name + '.original', target, 'restore complete factory file'))
        else:
            rows.append(('-', target, 'remove file absent from the factory state'))
    return 'local_file\tdestination\tpurpose\n' + ''.join('%s\t%s\t%s\n' % row for row in rows)


def verify_readback(folder, mode, expected, sha):
    removed = removed_on_install(expected) if mode == 'install' else factory_absent(expected)
    for name, target, permissions in retained_targets(expected):
        if name in removed:
            marker = folder / ('readback.' + name + '.absent')
            if marker.is_symlink() or marker.read_bytes() != b'absent\n':
                raise ValueError('Missing native SI absence readback: ' + name)
            if (folder / ('readback.' + name)).exists():
                raise ValueError('Conflicting native SI readback: ' + name)
        else:
            source = name + '.original' if mode == 'restore' else name
            if sha(folder / ('readback.' + name)) != sha(expected / source):
                raise ValueError('Single-profile installed readback differs: ' + name)
    report = folder / REPORT
    if report.is_file() and not report.is_symlink():
        import subprocess
        verify_report(report, mode, expected,
                      lambda data: subprocess.check_output(['cksum'], input=data).decode())
    # Frozen pre-migration sessions still require their original identity proof.
    if mode == 'install' and (expected / 'identity.bin').is_file() and (
            sha(folder / 'readback.identity.bin') != sha(expected / 'identity.bin')):
        raise ValueError('Persistent receiver identity differs')


if __name__ == '__main__':
    import argparse
    from pathlib import Path
    parser = argparse.ArgumentParser(description='List the files a native SI bundle installs or restores.')
    parser.add_argument('bundle', type=Path)
    parser.add_argument('mode', choices=('install', 'restore'))
    args = parser.parse_args()
    print(listing(args.bundle, args.mode), end='')
