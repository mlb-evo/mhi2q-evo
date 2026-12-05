"""Full-file unified SI/manager package contract; all inputs are local."""
import package_carplay_manager as manager
from package_carplay_manager_install import validate_baseline

PROFILE = b'unified-si-owner-v1\n'
MANAGED = (manager.CONFIG, *manager.EXECUTABLES)
MANAGER_MARKERS = (b'--si-session', b'carplay_manager=unified_runtime transport=%s shared_agent=1',
                   b'connection_diagnostics=bounded-channel-history-v1')


# The reviewed CarPlay child: SI launches the manager directly instead of the
# factory dio_manager. The rest of the file is the factory configuration.
CARPLAY_CHILD = {
    'exec': 'carplay_manager',
    'path': manager.HOOKS.rstrip('/'),
    'params': '--si-session /tmp/carplay-manager-session.sock',
    'stopTimeout': 8000,
    'restartDelay': 3000,
    'cleanupScript': '',
}


def validate_config(directory):
    child = manager.load_config(directory / manager.CONFIG)['children']['carplay']
    manager.require(all(child.get(key) == value for key, value in CARPLAY_CHILD.items()),
                    'Unified profile CarPlay child differs from the reviewed launch')
    manager.require(not any(value.startswith('LD_PRELOAD=') for value in child.get('envs', ())),
                    'Preload is forbidden')
    manager.require((directory / 'unified-manager.profile').read_bytes() == PROFILE,
                    'Unsupported unified installer profile')


def validate_binding(configuration, hook, executable):
    validate_config(configuration)
    manager.require((configuration / manager.CONFIG).read_bytes() in hook,
                    'SI hook does not embed the complete reviewed managed profile')
    manager.require(all(marker in executable for marker in MANAGER_MARKERS),
                    'Unified manager or embedded wireless core missing')


def sources(root, baseline, si_hook):
    manager.require(baseline is not None, 'Unified package requires full captured manager baseline')
    originals = validate_baseline(baseline)
    configuration = root / 'deploy/unified_manager'
    artifacts = manager.validate_artifacts(root)
    validate_binding(configuration, si_hook, (artifacts / 'carplay_manager').read_bytes())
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
