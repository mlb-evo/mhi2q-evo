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
JAR_BACKUP = ('carplay_hook.jar.bak', '/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar.bak', '644')
TARGETS = PRE_FACTORY_TARGETS[:-4] + (RETIRED_DIO, JAR_BACKUP) + PRE_FACTORY_TARGETS[-4:]
# luka-dev files the profile does not use. Install and restore both remove them:
# the bundle carries NAME.retired instead of a payload, and NAME.absent.
RETIRED = ('carplay_hook.jar.bak', 'libcarplay_hook.so', 'carplay_startup.sh',
           'carplay_processes.sh', 'carplay_cleanup.sh', 'flag_atlas.rgba')
# NAME.luka-base.cksum: luka-dev app.img bytes accepted at a target before installation.
LUKA_BASE = '.luka-base.cksum'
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


def contract_bytes(targets):
    return ''.join('|'.join(row) + '\n' for row in targets).encode()


def retained_targets(bundle):
    """Keep frozen earlier installation proofs and recovery usable."""
    contract = (bundle / 'profile-targets.txt').read_bytes()
    for targets in (TARGETS, PRE_FACTORY_TARGETS, PRE_ENABLE_REMOVAL_TARGETS, PRE_AUDIO_TARGETS):
        if contract == contract_bytes(targets):
            return targets
    raise ValueError('Unsupported native SI target contract')


def validate_update_contract(previous, current):
    old_targets = retained_targets(previous)
    new_targets = retained_targets(current)
    if old_targets == new_targets:
        return
    # An update may only drop the enable files and add targets the factory
    # state lacks: the audio service and the luka-dev files it removes.
    if new_targets != TARGETS:
        raise ValueError('Previous installation contract differs: profile-targets.txt')
    for name, _, _ in set(new_targets) - set(old_targets):
        if not (current / (name + '.absent')).is_file() or (
                current / (name + '.absent')).read_bytes() != b'absent\n':
            raise ValueError('Added target baseline must be absent: ' + name)


def previous_cksum(old_bundle, name, crc):
    """Installed bytes an earlier build left at a current target; 'absent' if it had none."""
    if name not in {row[0] for row in retained_targets(old_bundle)} or (
            old_bundle / (name + '.retired')).is_file():
        return b'absent\n'
    return crc((old_bundle / name).read_bytes())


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
    })
    sources.pop('btstack.hook-host', None)
    absent = root / 'deploy/native_wireless/absent'
    for name, target, mode in TARGETS:
        for suffix in ('.original', '.absent', '.retired'):
            sources.pop(name + suffix, None)
        if name in RETIRED:
            # SI launches the manager directly and carplay_video_service launches
            # the embedded-artwork renderer: the luka-dev chain is never used.
            sources.pop(name, None)
            sources[name + '.retired'] = absent
        if target in factory:
            sources[name + '.original'] = factory[target]
        else:
            sources[name + '.absent'] = absent
    for name in list(sources):
        if name.startswith('dependency.') or name in (
                'carplay_hook.jar.alternate.original', 'smartphone_integrator.original',
                'smartphone_integrator.json.stock', 'usb-migration.json'):
            sources.pop(name)
    return sources


def write_luka_base(stage, root, crc):
    """Checksums of the luka-dev app.img files: accepted before installation, never restored."""
    import native_wireless_recovery as recovery
    base = root / 'build/native-wireless-recovery'
    luka = recovery.verify(base)['luka_base']
    for name, target, permissions in TARGETS:
        if target in luka:
            (stage / (name + LUKA_BASE)).write_bytes(crc((base / luka[target]).read_bytes()))


def write_contract(stage):
    (stage / 'profile-targets.txt').write_bytes(contract_bytes(TARGETS))
    for mode in ('install', 'restore'):
        rows = []
        for name, target, permissions in TARGETS:
            if mode == 'install':
                if name in RETIRED:
                    rows.append((name + '.retired', target, 'remove unused luka-dev file'))
                else:
                    rows.append((name, target, 'complete native wireless SI replacement'))
            else:
                original = name + '.original'
                if (stage / original).is_file():
                    rows.append((original, target, 'restore complete factory file'))
                else:
                    rows.append((name + '.absent', target, 'remove file absent from the factory state'))
        filename = 'replacement-files.tsv' if mode == 'install' else 'restore-files.tsv'
        (stage / filename).write_text('local_file\tdestination\tpurpose\n' + ''.join(
            '%s\t%s\t%s\n' % row for row in rows))


def verify_readback(folder, mode, expected, sha):
    for name, target, permissions in retained_targets(expected):
        if (mode == 'restore' and (expected / (name + '.absent')).is_file()) or (
                mode == 'install' and (expected / (name + '.retired')).is_file()):
            marker = folder / ('readback.' + name + '.absent')
            if marker.is_symlink() or marker.read_bytes() != b'absent\n':
                raise ValueError('Missing native SI absence readback: ' + name)
            if (folder / ('readback.' + name)).exists():
                raise ValueError('Conflicting native SI readback: ' + name)
        else:
            source = name + '.original' if mode == 'restore' else name
            if sha(folder / ('readback.' + name)) != sha(expected / source):
                raise ValueError('Single-profile installed readback differs: ' + name)
    # Frozen pre-migration sessions still require their original identity proof.
    if mode == 'install' and (expected / 'identity.bin').is_file() and (
            sha(folder / 'readback.identity.bin') != sha(expected / 'identity.bin')):
        raise ValueError('Persistent receiver identity differs')
