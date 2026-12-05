"""Complete native SI installation and factory-state rollback contract; no HU access."""

# Historical identifier of this single profile; restore now means factory state.
PROFILE = b'native-si-app-image-base-v1\n'
CONFIG_TARGET = '/mnt/system/etc/eso/production/'
HOOK_TARGET = '/mnt/app/root/hooks/'
# GEM menu (deploy/mib). GEM loads engdefs/*.esd; the entries run the hook scripts.
ENGDEFS_TARGET = '/mnt/app/eso/hmi/engdefs/'
MENU_SCRIPTS = ('mhi2q_evo_gem.sh', 'mhi2q_evo_status.sh', 'mhi2q_evo_install.sh',
                'mhi2q_evo_restore.sh', 'mhi2q_evo_collect.sh')
BUILD_ID = 'mhi2q_evo.build'
MENU_TARGETS = (('mhi2q_evo.esd', ENGDEFS_TARGET + 'mhi2q_evo.esd', '644'),) + tuple(
    (name, HOOK_TARGET + name, '755') for name in MENU_SCRIPTS) + (
    (BUILD_ID, HOOK_TARGET + BUILD_ID, '644'),)
# name, destination, installation mode: every file the profile installs. The
# installer commits the entry points (install_native_wireless.sh ENTRY) last
# and restores them first.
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
    ('maneuver_render', '755'), ('smartphone_integrator.stock', '755'), ('btstack', '755'),
)) + tuple((name, '/mnt/system/etc/' + name, '644') for name in
          ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf')) + MENU_TARGETS
REPORT = 'readback.report'
REPORT_FORMAT = 'mhi2q-evo-report-v1'
# profile-targets.txt column 4: the factory file's cksum output ('CRC SIZE'),
# or FACTORY_ABSENT when the factory state has no file there. The bundle
# carries no factory files: install keeps TARGET.original on the unit.
FACTORY_ABSENT = 'absent'
ORIGINAL_SUFFIX = '.original'
# cksum output ('CRC SIZE') of every target the factory P5092 state has: stock
# SI and btstack from the MU1329 app.img (app/10), configuration from its
# system.img (efs-sys/10). Every other target is absent in the factory state.
FACTORY_CKSUMS = {
    'si_loader_launcher': '811623154 802774',
    'bt_loader_launcher': '2520397868 1852334',
    'smartphone_integrator.json': '1109459851 7391',
    'dsistartup.json': '3691760770 19590',
    'pf.conf': '3215252280 10197',
    'pf.ecm0.conf': '646959160 10541',
    'pf.mlan0.conf': '1474385319 11183',
    'pf.ppp0.conf': '4220246665 10173',
}


def cksum(data):
    import subprocess
    return subprocess.check_output(['cksum'], input=data).decode().strip()


def contract_bytes(factory):
    """profile-targets.txt for TARGETS; factory maps a name to its factory cksum."""
    return ''.join('|'.join(row + (factory.get(row[0], FACTORY_ABSENT),)) + '\n' for row in TARGETS).encode()


def valid_factory(value):
    crc, _, size = value.partition(' ')
    return value == FACTORY_ABSENT or (crc.isdigit() and size.isdigit())


def current_rows(bundle):
    """(name, target, permissions, factory) of a current bundle; None for an earlier build."""
    contract = (bundle / 'profile-targets.txt').read_bytes()
    rows = [tuple(line.split('|')) for line in contract.decode().splitlines()]
    if not rows or any(len(row) != 4 for row in rows):
        return None
    if tuple(row[:3] for row in rows) != TARGETS or not all(valid_factory(row[3]) for row in rows):
        raise ValueError('Unsupported native SI target contract')
    return rows


def contract_rows(bundle):
    """(name, target, permissions, factory) of this bundle or of an earlier build."""
    rows = current_rows(bundle)
    if rows is not None:
        return rows
    import single_profile_history as history
    return history.rows(bundle)


def factory_cksums(bundle):
    """Factory cksum per name the factory state has."""
    return {row[0]: row[3] for row in contract_rows(bundle) if row[3] != FACTORY_ABSENT}


def retained_targets(bundle):
    """Targets of this bundle, or of an installed earlier build for updates and recovery."""
    rows = current_rows(bundle)
    if rows is not None:
        return tuple(row[:3] for row in rows)
    import single_profile_history as history
    return history.targets(bundle)


def factory_absent(bundle):
    """Names the factory state lacks: restore removes them."""
    rows = current_rows(bundle)
    if rows is None:
        import single_profile_history as history
        return {name for name, _, _ in history.targets(bundle) if (bundle / (name + '.absent')).is_file()}
    return {row[0] for row in rows if row[3] == FACTORY_ABSENT}


def removed_on_install(bundle):
    """Targets install removes: none in this profile; earlier builds removed luka-dev files."""
    import single_profile_history as history
    return history.removed_on_install(bundle)


def validate_update_contract(previous, current):
    old_targets = retained_targets(previous)
    new_targets = retained_targets(current)
    if old_targets == new_targets:
        return
    # Targets an earlier build lacked must be absent from the factory state;
    # targets it had and this profile no longer lists are left untouched.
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
        elif mode == 'restore':
            wanted = factory_cksums(expected)[name]
        else:
            wanted = crc((expected / name).read_bytes()).strip()
        if value != wanted:
            raise ValueError('Reported installed file differs: ' + name)


def is_single(bundle):
    marker = bundle / 'single-profile'
    return marker.is_file() and not marker.is_symlink() and marker.read_bytes() == PROFILE


def factory(root):
    """FACTORY_CKSUMS; the stock files the build extracts from app.img must match them."""
    import native_wireless_recovery as recovery
    base = root / 'build/native-wireless-recovery'
    extracted = recovery.verify(base)['targets']
    for name, target, _ in TARGETS:
        if target in extracted and cksum((base / extracted[target]).read_bytes()) != FACTORY_CKSUMS[name]:
            raise ValueError('Firmware stock file differs from its factory checksum: ' + name)
    return dict(FACTORY_CKSUMS)


def augment(sources, root):
    """Add all prerequisites; the bundle carries no factory files."""
    sources.update({
        'maneuver_render': root / 'build/maneuver_render',
        'carplay_video_supervisor.sh': root / 'deploy/servicemgr/carplay_video_supervisor.sh',
        'dsistartup.json': root / 'deploy/servicemgr/dsistartup.json',
        'dmdt_capture': root / 'build/native-si-video/dmdt_capture',
        'smartphone_integrator.stock': sources['smartphone_integrator.original'],
        'btstack': sources.get('btstack.hook-host', sources['btstack.original']),
        'single-profile': root / 'deploy/native_wireless/single-profile',
        'install_native_wireless.sh': root / 'deploy/native_wireless/install_native_wireless.sh',
        'mhi2q_evo.esd': root / 'deploy/mib/mhi2q_evo.esd',
    })
    sources.update({name: root / 'deploy/mib' / name for name in MENU_SCRIPTS})
    sources.pop('btstack.hook-host', None)
    for name in list(sources):
        if name.endswith((ORIGINAL_SUFFIX, '.absent')) or name.startswith('dependency.'):
            sources.pop(name)
    return sources


def write_contract(stage, factory):
    (stage / 'profile-targets.txt').write_bytes(contract_bytes(factory))


def verify_readback(folder, mode, expected, sha):
    removed = removed_on_install(expected) if mode == 'install' else factory_absent(expected)
    for name, target, permissions in retained_targets(expected):
        if name in removed:
            marker = folder / ('readback.' + name + '.absent')
            if marker.is_symlink() or marker.read_bytes() != b'absent\n':
                raise ValueError('Missing native SI absence readback: ' + name)
            if (folder / ('readback.' + name)).exists():
                raise ValueError('Conflicting native SI readback: ' + name)
        elif mode == 'restore':
            proof = folder / ('readback.' + name)
            sha(proof)  # regular file, not a link
            if cksum(proof.read_bytes()) != factory_cksums(expected)[name]:
                raise ValueError('Single-profile installed readback differs: ' + name)
        elif sha(folder / ('readback.' + name)) != sha(expected / name):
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

