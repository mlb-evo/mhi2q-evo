"""Full-file unified SI/manager package contract; all inputs are local."""
import package_carplay_manager as manager
from package_carplay_manager_install import validate_baseline

PROFILE = b'unified-si-owner-v1\n'
MANAGED = (manager.CONFIG, *manager.EXECUTABLES)
MANAGER_MARKERS = (b'--si-session', b'carplay_manager=unified_runtime transport=%s shared_agent=1',
                   b'connection_diagnostics=bounded-channel-history-v1')


FACTORY_CONFIG = 'deploy/native_wireless/factory/' + manager.CONFIG
# The reviewed profile is the factory configuration with only these fields of
# the CarPlay child changed: SI launches the manager directly instead of dio_manager.
CARPLAY_CHILD = {
    'exec': 'carplay_manager',
    'path': manager.HOOKS.rstrip('/'),
    'params': '--si-session /tmp/carplay-manager-session.sock',
    'stopTimeout': 8000,
    'restartDelay': 3000,
    'cleanupScript': '',
}


def validate_config(directory, factory):
    """directory holds the reviewed profile; factory is the factory configuration file."""
    expected = manager.load_config(factory)
    expected['children']['carplay'].update(CARPLAY_CHILD)
    manager.require(manager.load_config(directory / manager.CONFIG) == expected,
                    'Unified profile may only change the reviewed CarPlay child fields')
    manager.require((directory / 'unified-manager.profile').read_bytes() == PROFILE,
                    'Unsupported unified installer profile')


def validate_binding(configuration, factory, hook, executable):
    validate_config(configuration, factory)
    manager.require((configuration / manager.CONFIG).read_bytes() in hook,
                    'SI hook does not embed the complete reviewed managed profile')
    manager.require(all(marker in executable for marker in MANAGER_MARKERS),
                    'Unified manager or embedded wireless core missing')


def sources(root, baseline, si_hook):
    manager.require(baseline is not None, 'Unified package requires full captured manager baseline')
    originals = validate_baseline(baseline)
    configuration = root / 'deploy/unified_manager'
    artifacts = manager.validate_artifacts(root)
    validate_binding(configuration, root / FACTORY_CONFIG, si_hook, (artifacts / 'carplay_manager').read_bytes())
    result = {name: artifacts / name for name in manager.EXECUTABLES}
    result.update({name: baseline / name for name in originals
                   if name not in ('smartphone_integrator.stock', 'btstack.stock')})
    result.update({manager.CONFIG: configuration / manager.CONFIG,
                   'unified-manager.profile': configuration / 'unified-manager.profile',
                   'manager-manifest.json': artifacts / 'manifest.json',
                   'unified-manager.md': configuration / 'README.md'})
    return result


def rows():
    return [(name, manager.CONFIG_TARGET if name == manager.CONFIG else manager.HOOKS + name,
             'complete managed SI configuration' if name == manager.CONFIG else
             'SI-owned unified runtime' if name == 'carplay_manager' else 'USB bootstrap helper')
            for name in MANAGED]


def is_unified(bundle):
    profile = bundle / 'unified-manager.profile'
    if not profile.exists() and not profile.is_symlink():
        return False
    manager.require(profile.is_file() and not profile.is_symlink() and profile.read_bytes() == PROFILE,
                    'Invalid retained unified profile')
    return True


def verify_readback(folder, mode, expected, digest):
    for name in MANAGED:
        absent = folder / ('readback.' + name + '.absent')
        readback = folder / ('readback.' + name)
        original = expected / (name + '.original')
        if mode == 'restore' and not original.is_file():
            manager.require((expected / (name + '.absent')).read_bytes() == b'absent\n' and
                            absent.is_file() and not absent.is_symlink() and
                            absent.read_bytes() == b'absent\n' and
                            not readback.exists() and not readback.is_symlink(),
                            'Managed absence readback differs: ' + name)
        else:
            manager.require(not absent.exists() and not absent.is_symlink(),
                            'Conflicting managed absence readback: ' + name)
            manager.require(digest(readback) == digest(original if mode == 'restore' else expected / name),
                            'Managed full-file readback differs: ' + name)
