"""Complete native SI installation and app.img-base rollback contract; no HU access."""

PROFILE = b'native-si-app-image-base-v1\n'
CONFIG_TARGET = '/mnt/system/etc/eso/production/'
HOOK_TARGET = '/mnt/app/root/hooks/'
# name, destination, installation mode. The installer commits the entry
# points (install_native_wireless.sh ENTRY) last and restores them first.
TARGETS = (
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
# Earlier contracts; an installed build may still carry one of them. They also
# listed the enable files and the retired DIO library libcarplay_hook.so.
ENABLE_FILES = (('si_wireless.enabled', HOOK_TARGET + 'si_wireless.enabled', '444'),
                ('bt_loader_probe.arm', HOOK_TARGET + 'bt_loader_probe.arm', '444'),
                ('carplay_video_auto.enabled', HOOK_TARGET + 'carplay_video_auto.enabled', '644'))
RETIRED_DIO = ('libcarplay_hook.so', HOOK_TARGET + 'libcarplay_hook.so', '755')
PRE_ENABLE_REMOVAL_TARGETS = (
    TARGETS[:TARGETS.index(('maneuver_render', HOOK_TARGET + 'maneuver_render', '755'))] + (RETIRED_DIO,) +
    TARGETS[TARGETS.index(('maneuver_render', HOOK_TARGET + 'maneuver_render', '755')):-4] + ENABLE_FILES +
    TARGETS[-4:])
PRE_AUDIO_TARGETS = tuple(row for row in PRE_ENABLE_REMOVAL_TARGETS if row[0] != 'carplay_audio_service')


def contract_bytes(targets):
    return ''.join('|'.join(row) + '\n' for row in targets).encode()


def retained_targets(bundle):
    """Keep frozen earlier installation proofs and recovery usable."""
    contract = (bundle / 'profile-targets.txt').read_bytes()
    for targets in (TARGETS, PRE_ENABLE_REMOVAL_TARGETS, PRE_AUDIO_TARGETS):
        if contract == contract_bytes(targets):
            return targets
    raise ValueError('Unsupported native SI target contract')


def validate_update_contract(previous, current):
    old_targets = retained_targets(previous)
    new_targets = retained_targets(current)
    if old_targets == new_targets:
        return
    # An update may only drop the enable files and retired DIO library and add
    # the reviewed audio target, which the app.img base lacks.
    if new_targets != TARGETS:
        raise ValueError('Previous installation contract differs: profile-targets.txt')
    for name, _, _ in set(new_targets) - set(old_targets):
        if not (current / (name + '.absent')).is_file() or (
                current / (name + '.absent')).read_bytes() != b'absent\n':
            raise ValueError('Added target baseline must be absent: ' + name)


def previous_cksum(old_bundle, name, crc):
    """Installed bytes an earlier build left at a current target; 'absent' if it had none."""
    if name not in {row[0] for row in retained_targets(old_bundle)}:
        return b'absent\n'
    return crc((old_bundle / name).read_bytes())


def is_single(bundle):
    marker = bundle / 'single-profile'
    return marker.is_file() and not marker.is_symlink() and marker.read_bytes() == PROFILE


def augment(sources, root):
    """Add all prerequisites and exact baseline/absence rollback bytes."""
    import native_wireless_recovery as recovery
    base = root / 'build/native-wireless-recovery'
    manifest = recovery.verify(base)
    # Full reviewed configuration sources/originals live with the native profile.
    base_targets = {target: base / name for target, name in manifest['targets'].items()}
    sources.update({
        'maneuver_render': root / 'build/maneuver_render',
        # Baseline renderer still needs this pinned artwork on restore. Keep
        # the frozen install/restore target contract; current renderer embeds PNG.
        'flag_atlas.rgba': base / 'flag_atlas.rgba',
        'carplay_video_supervisor.sh': root / 'deploy/servicemgr/carplay_video_supervisor.sh',
        'dsistartup.json': root / 'deploy/dsistartup.json',
        'dmdt_capture': root / 'build/native-si-video/dmdt_capture',
        'smartphone_integrator.stock': sources['smartphone_integrator.original'],
        'btstack': sources.get('btstack.hook-host', sources['btstack.original']),
        'single-profile': root / 'deploy/native_wireless/single-profile',
        'install_native_wireless.sh': root / 'deploy/native_wireless/install_native_wireless.sh',
    })
    sources.pop('btstack.hook-host', None)
    # Unused legacy scripts retain their exact image-base bytes solely for the
    # existing install/restore contract. SI launches the manager directly and
    # carplay_video_service launches maneuver_render.
    for name in ('carplay_startup.sh', 'carplay_processes.sh'):
        sources[name] = base / name
    sources['carplay_cleanup.sh'] = root / 'deploy/smartphone_integrator/carplay_cleanup.sh'
    absent = root / 'deploy/native_wireless/absent'
    for name, target, mode in TARGETS:
        # Clear legacy originals; restore always means the reviewed app.img base.
        sources.pop(name + '.original', None)
        sources.pop(name + '.absent', None)
        if target in base_targets:
            sources[name + '.original'] = base_targets[target]
        else:
            sources[name + '.absent'] = absent
    for name in list(sources):
        if name.startswith('dependency.') or name in (
                'carplay_hook.jar.alternate.original', 'smartphone_integrator.original',
                'smartphone_integrator.json.stock', 'usb-migration.json'):
            sources.pop(name)
    return sources


def write_contract(stage):
    (stage / 'profile-targets.txt').write_bytes(contract_bytes(TARGETS))
    for mode in ('install', 'restore'):
        rows = []
        for name, target, permissions in TARGETS:
            if mode == 'install':
                purpose = ('retain complete app.img artwork for baseline renderer recovery'
                           if name == 'flag_atlas.rgba' else 'complete native wireless SI replacement')
                rows.append((name, target, purpose))
            else:
                original = name + '.original'
                if (stage / original).is_file():
                    rows.append((original, target, 'restore complete reviewed app.img base file'))
                else:
                    rows.append((name + '.absent', target, 'remove native-SI file absent from app.img base'))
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
