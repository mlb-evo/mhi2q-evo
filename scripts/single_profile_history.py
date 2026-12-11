"""Target contracts of earlier native SI builds; not used to build a bundle.

An installed earlier build is updated or restored with its retained bundle.
Pre-media builds use the frozen four-column contract below. Older bundles
have a three-column profile-targets.txt and mark targets with
files: NAME.original (the restore bytes), NAME.absent (the factory state
lacks it) and NAME.retired (install removed it).
"""
from single_profile_bundle import CONFIG_TARGET, HOOK_TARGET, MENU_TARGETS, FACTORY_ABSENT, cksum

PRE_MEDIA_TARGETS = (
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
PRE_MEDIA_FACTORY = {
    'si_loader_launcher': '811623154 802774',
    'bt_loader_launcher': '2520397868 1852334',
    'smartphone_integrator.json': '1109459851 7391',
    'dsistartup.json': '3691760770 19590',
    'pf.conf': '3215252280 10197',
    'pf.ecm0.conf': '646959160 10541',
    'pf.mlan0.conf': '1474385319 11183',
    'pf.ppp0.conf': '4220246665 10173',
}

def pre_media_contract():
    return ''.join('|'.join(row + (PRE_MEDIA_FACTORY.get(row[0], FACTORY_ABSENT),)) + '\n'
                   for row in PRE_MEDIA_TARGETS).encode()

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
DIO_LIBRARY = ('libcarplay_hook.so', HOOK_TARGET + 'libcarplay_hook.so', '755')
# Factory-restore build (main #4), and the same with the GEM menu.
FACTORY_TARGETS = PRE_FACTORY_TARGETS[:-4] + (DIO_LIBRARY,) + PRE_FACTORY_TARGETS[-4:]
MENU_V1_TARGETS = FACTORY_TARGETS + MENU_TARGETS
ENABLE_FILES = (('si_wireless.enabled', HOOK_TARGET + 'si_wireless.enabled', '444'),
                ('bt_loader_probe.arm', HOOK_TARGET + 'bt_loader_probe.arm', '444'),
                ('carplay_video_auto.enabled', HOOK_TARGET + 'carplay_video_auto.enabled', '644'))
_RENDERER = PRE_FACTORY_TARGETS.index(('maneuver_render', HOOK_TARGET + 'maneuver_render', '755'))
PRE_ENABLE_REMOVAL_TARGETS = (
    PRE_FACTORY_TARGETS[:_RENDERER] + (DIO_LIBRARY,) + PRE_FACTORY_TARGETS[_RENDERER:-4] + ENABLE_FILES +
    PRE_FACTORY_TARGETS[-4:])
PRE_AUDIO_TARGETS = tuple(row for row in PRE_ENABLE_REMOVAL_TARGETS if row[0] != 'carplay_audio_service')
CONTRACTS = (MENU_V1_TARGETS, FACTORY_TARGETS, PRE_FACTORY_TARGETS, PRE_ENABLE_REMOVAL_TARGETS,
             PRE_AUDIO_TARGETS)


def contract_bytes(targets):
    return ''.join('|'.join(row) + '\n' for row in targets).encode()


def targets(bundle):
    contract = (bundle / 'profile-targets.txt').read_bytes()
    if contract == pre_media_contract():
        return PRE_MEDIA_TARGETS
    for known in CONTRACTS:
        if contract == contract_bytes(known):
            return known
    raise ValueError('Unsupported native SI target contract')


def rows(bundle):
    """(name, target, permissions, factory cksum) from the bundle's NAME.original files."""
    if (bundle / 'profile-targets.txt').read_bytes() == pre_media_contract():
        return [row + (PRE_MEDIA_FACTORY.get(row[0], FACTORY_ABSENT),) for row in PRE_MEDIA_TARGETS]
    return [row + (FACTORY_ABSENT if (bundle / (row[0] + '.absent')).is_file()
                   else cksum((bundle / (row[0] + '.original')).read_bytes()),)
            for row in targets(bundle)]


def removed_on_install(bundle):
    if len((bundle / 'profile-targets.txt').read_text().splitlines()[0].split('|')) != 3:
        return set()
    return {name for name, _, _ in targets(bundle) if (bundle / (name + '.retired')).is_file()}
