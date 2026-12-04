#!/usr/bin/env python3
"""Validate retained P5092 baseline references for the native SI build."""

import package_carplay_manager as review

SI_SHA256 = 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239'
BT_SHA256 = 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255'
DEPENDENCIES = ('carplay_startup.sh', 'carplay_cleanup.sh', 'carplay_processes.sh')
FRAMEWORK_SHA256 = '5c503205aaea54cbc021b153f42266a8e5f5d496763fbee0fa16f87815bd9796'


def validate_baseline(directory):
    review.require(review.digest(directory / 'smartphone_integrator.json.original') ==
                   review.CAPTURE_SHA256, 'Current captured SI config differs from reviewed original')
    for name, expected in (('smartphone_integrator.stock', SI_SHA256), ('btstack.stock', BT_SHA256)):
        review.require(review.digest(directory / name) == expected, 'Expected stock executable: ' + name)
    review.require(review.digest(directory / 'framework.json.stock') == FRAMEWORK_SHA256,
                   'Expected unchanged stock framework configuration')
    selected = ['smartphone_integrator.stock', 'btstack.stock', 'framework.json.stock', 'smartphone_integrator.json.original']
    for name in review.EXECUTABLES:
        original = directory / (name + '.original')
        absent = directory / (name + '.absent')
        review.require(original.is_file() != absent.is_file(), 'One original or absence marker required: ' + name)
        chosen = original if original.is_file() else absent
        review.require(not chosen.is_symlink(), 'Baseline symlink forbidden: ' + chosen.name)
        if chosen == absent:
            review.require(chosen.read_bytes() == b'absent\n', 'Invalid absence marker: ' + name)
        selected.append(chosen.name)
    for name in DEPENDENCIES:
        path = directory / ('dependency.' + name)
        review.require(path.is_file() and not path.is_symlink(), 'Full recovery dependency required: ' + name)
        review.require(bool(path.stat().st_mode & 0o111), 'Recovery dependency must retain executable mode: ' + name)
        selected.append(path.name)
    for name in selected:
        review.require(not (directory / name).is_symlink(), 'Baseline symlink forbidden: ' + name)
    return selected



if __name__ == '__main__':
    raise SystemExit('Standalone USB packages are retired; use scripts/build_native_wireless.py')
