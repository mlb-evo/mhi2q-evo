"""Complete native SI installation and app.img-base rollback contract; no HU access."""

PROFILE = b'native-si-app-image-base-v1\n'
CONFIG_TARGET = '/mnt/system/etc/eso/production/'
HOOK_TARGET = '/mnt/app/root/hooks/'
# name, destination, installation mode. Enable tokens are committed last.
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
    ('libcarplay_hook.so', '755'), ('maneuver_render', '755'), ('flag_atlas.rgba', '644'),
    ('carplay_startup.sh', '755'), ('carplay_processes.sh', '755'), ('carplay_cleanup.sh', '755'),
    ('smartphone_integrator.stock', '755'), ('btstack', '755'),
    ('si_wireless.enabled', '444'), ('bt_loader_probe.arm', '444'),
    ('carplay_video_auto.enabled', '644'),
)) + tuple((name, '/mnt/system/etc/' + name, '644') for name in
          ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf'))


def contract_bytes(targets):
    return ''.join('|'.join(row) + '\n' for row in targets).encode()


def retained_targets(bundle):
    """Keep frozen pre-audio installation proofs and recovery usable."""
    contract = (bundle / 'profile-targets.txt').read_bytes()
    previous = tuple(row for row in TARGETS if row[0] != 'carplay_audio_service')
    if contract == contract_bytes(TARGETS):
        return TARGETS
    if contract == contract_bytes(previous):
        return previous
    raise ValueError('Unsupported native SI target contract')


def validate_update_contract(previous, current):
    old_targets = retained_targets(previous)
    new_targets = retained_targets(current)
    if old_targets == new_targets:
        return
    # Only the reviewed missing audio target may be added to an installed build.
    if new_targets != TARGETS or old_targets != tuple(
            row for row in TARGETS if row[0] != 'carplay_audio_service'):
        raise ValueError('Previous installation contract differs: profile-targets.txt')
    if (current / 'carplay_audio_service.absent').read_bytes() != b'absent\n':
        raise ValueError('Audio service baseline must be absent')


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
        'libcarplay_hook.so.retired': root / 'deploy/native_wireless/absent',
        'maneuver_render': root / 'build/maneuver_render',
        # Baseline renderer still needs this pinned artwork on restore. Keep
        # the frozen install/restore target contract; current renderer embeds PNG.
        'flag_atlas.rgba': base / 'flag_atlas.rgba',
        'carplay_video_supervisor.sh': root / 'deploy/servicemgr/carplay_video_supervisor.sh',
        'dsistartup.json': root / 'deploy/dsistartup.json',
        'dmdt_capture': root / 'build/native-si-video/dmdt_capture',
        'smartphone_integrator.stock': sources['smartphone_integrator.original'],
        'btstack': sources.get('btstack.hook-host', sources['btstack.original']),
        'carplay_video_auto.enabled': root / 'deploy/native_wireless/carplay_video_auto.enabled',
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
                if name == 'libcarplay_hook.so':
                    rows.append((name + '.retired', target, 'remove retired DIO preload library'))
                else:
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
