"""Full-file unified SI/manager package contract; all inputs are local."""
import json

import package_carplay_manager as manager
from package_carplay_manager_install import validate_baseline

PROFILE = b'unified-si-owner-v1\n'
MANAGED = (manager.CONFIG, *manager.EXECUTABLES)
MANAGER_MARKERS = (b'--si-session', b'carplay_manager=unified_runtime transport=%s shared_agent=1',
                   b'connection_diagnostics=bounded-channel-history-v1')


def validate_config(directory):
    original = directory / (manager.CONFIG + '.original')
    manager.require(manager.digest(original) == manager.CAPTURE_SHA256,
                    'Captured unified SI configuration changed')
    expected = manager.load_config(original)
    child = expected['children']['carplay']
    child['exec'] = 'carplay_manager'
    child['cleanupScript'] = ''
    child['params'] = '--si-session /tmp/carplay-manager-session.sock'
    manager.require(manager.load_config(directory / manager.CONFIG) == expected,
                    'Unified profile may only change CarPlay exec, cleanup and SI session params')
    manager.require((directory / 'unified-manager.profile').read_bytes() == PROFILE,
                    'Unsupported unified installer profile')


def validate_binding(configuration, hook, executable):
    validate_config(configuration)
    manager.require((configuration / manager.CONFIG).read_bytes() in hook,
                    'SI hook does not embed the complete reviewed managed profile')
    manager.require(all(marker in executable for marker in MANAGER_MARKERS),
                    'Unified manager or embedded wireless core missing')


def migration_sources(root, capture):
    configuration = root / 'deploy/unified_manager'
    pinned = json.loads((configuration / 'usb-migration.json').read_text())
    manager.require(pinned.get('profile') == 'p5092-usb-control-20261014' and
                    set(pinned.get('files', {})) == set(MANAGED),
                    'Unsupported USB migration baseline')
    result = {}
    for name in MANAGED:
        path = capture / ('migration.' + name)
        manager.require(path.is_file() and not path.is_symlink(), 'Full migration capture required: ' + name)
        manager.require(manager.digest(path) == pinned['files'][name],
                        'USB migration capture differs from reviewed bytes: ' + name)
        if name == manager.CONFIG:
            reviewed = configuration / (name + '.usb-original')
            manager.require(path.read_bytes() == reviewed.read_bytes(), 'USB configuration original differs')
            result[name + '.original'] = reviewed
        else:
            result[name + '.original'] = path
    result['usb-migration.json'] = configuration / 'usb-migration.json'
    result[manager.CONFIG + '.stock'] = configuration / (manager.CONFIG + '.original')
    return result


def sources(root, baseline, si_hook, migration_capture=None):
    manager.require(baseline is not None, 'Unified package requires full captured manager baseline')
    originals = validate_baseline(baseline)
    configuration = root / 'deploy/unified_manager'
    artifacts = manager.validate_artifacts(root)
    validate_binding(configuration, si_hook, (artifacts / 'carplay_manager').read_bytes())
    result = {name: artifacts / name for name in manager.EXECUTABLES}
    result.update({name: baseline / name for name in originals
                   if name not in ('smartphone_integrator.stock', 'btstack.stock')})
    # The full versioned original is authoritative; baseline validation pins identical bytes.
    result[manager.CONFIG + '.original'] = configuration / (manager.CONFIG + '.original')
    result.update({manager.CONFIG: configuration / manager.CONFIG,
                   'unified-manager.profile': configuration / 'unified-manager.profile',
                   'manager-manifest.json': artifacts / 'manifest.json',
                   'unified-manager.md': configuration / 'README.md'})
    if migration_capture is not None:
        recovery = migration_sources(root, migration_capture)
        for name in MANAGED:
            result.pop(name + '.absent', None)
        result.update(recovery)
    return result


def rows():
    return [(name, manager.CONFIG_TARGET if name == manager.CONFIG else manager.HOOKS + name,
             'complete managed SI configuration' if name == manager.CONFIG else
             'SI-owned unified runtime' if name == 'carplay_manager' else 'USB bootstrap helper')
            for name in MANAGED]


def restore_rows(bundle):
    result = []
    for name, target, _ in rows():
        original = bundle / (name + '.original')
        result.append((name + ('.original' if original.is_file() else '.absent'), target,
                       'restore full captured original' if original.is_file() else
                       'remove replacement; absence marker is not installed'))
    return result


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
