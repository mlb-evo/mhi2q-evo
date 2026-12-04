#!/usr/bin/env python3
"""Verify saved P5092 external-process startup evidence; no HU execution."""
import argparse
import json
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_loader import UTIL, plt_import
from scripts.video_servicemgr import load

SHA256 = 'a913def041e7a7b014f2107e8755112692431381cbbee042ce6e7daea76d7fe6'


def inspect_framework_override(path):
    elf = SavedELF(path, UTIL)
    # FrameworkProvider::getInstance passes "framework" to Provider's ctor.
    base = 0x2a988 + elf.word(0x2ab00)
    namespace = elf.string((base + elf.word(0x2ab14)) & 0xffffffff)
    if namespace != 'framework' or plt_import(elf, elf.arm_bl_target(0x2a9fc)) != \
            '_ZN4util6config8ProviderC1EPKcS3_jNS1_12LoadStrategyE':
        raise ValueError('Unexpected FrameworkProvider namespace/constructor')
    provider_base = 0x2bec4 + elf.word(0x2c624)
    if elf.string((provider_base + elf.word(0x2c62c)) & 0xffffffff) != 'IPL_CONFIG_FILE_' or \
            elf.string((provider_base + elf.word(0x2c640)) & 0xffffffff) != '.json':
        raise ValueError('Unexpected provider filename override or JSON suffix')
    # Namespace characters are translated through libc's uppercase table before
    # appending to IPL_CONFIG_FILE_; the env result selects the direct file path.
    from tools.firmware.inspect_p5092_wireless_integration import expect_words
    expect_words(elf, {0x2bef0: 0xe6af3073, 0x2bef8: 0xe1a03083,
                       0x2befc: 0xe19230f3, 0x2bf00: 0xe5453001,
                       0x2bfec: 0xe1a05000, 0x2bff8: 0x1a000062,
                       0x2c1ac: 0xe1a01005})
    if plt_import(elf, elf.arm_bl_target(0x2bfe8)) != '_ZN4osal11Environment11getVariableEPKc':
        raise ValueError('Provider no longer reads the override environment')
    # The FILE override is discarded unless strstr finds a supported format.
    # Without .json/.bcf, the zero format selector branches to DIR/default.
    expect_words(elf, {0x2c19c: 0x13a03001, 0x2c1a0: 0x15873018,
                       0x2c1a4: 0x0a0000a0, 0x2c440: 0x13a03002,
                       0x2c448: 0x1affff56, 0x2c450: 0xe3530000,
                       0x2c454: 0x0afffee8})
    if elf.string((provider_base + elf.word(0x2c674)) & 0xffffffff) != '.bcf' or \
            plt_import(elf, elf.arm_bl_target(0x2c194)) != 'strstr' or \
            plt_import(elf, elf.arm_bl_target(0x2c438)) != 'strstr':
        raise ValueError('Unexpected FILE override format selection')
    return {'libutil_sha256': elf.sha256, 'namespace': namespace,
            'file_override': 'IPL_CONFIG_FILE_FRAMEWORK',
            'file_override_formats': ['.json', '.bcf'],
            'extensionless_file_override': 'ignored; DIR/default fallback',
            'scope': 'Hash-pinned static filename override path; cold boot requires HU validation'}


def inspect(binary, config):
    elf = SavedELF(binary, SHA256)
    for address, text in {
        0x17dcd8: 'procstart',
        0x18149c: "[StartExecJob::start]: '%s' is not an external process.",
        0x18127c: "[StartExecJob::start]: start executable '%s'",
    }.items():
        if elf.string(address) != text:
            raise ValueError('Unexpected firmware string at %#x' % address)
    if elf.arm_bl_target(0x163b80) != 0x162bbc:
        raise ValueError('External startup no longer reaches StartExecJob')
    target = elf.arm_bl_target(0x162c38)
    if 'getProcessConfig' not in plt_import(elf, target):
        raise ValueError('StartExecJob no longer reads framework process config')
    broker = [p for p in load(config/'framework.json')['procs'] if p.get('name') == 'broker']
    if len(broker) != 1 or broker[0].get('servicemgr') != {'external': True}:
        raise ValueError('Stock external-process example changed')
    commands = load(config/'servicemgr_restart.json')['broker']['default']['commands']
    if not any(c.get('cmd') == 'procstart' and c.get('app') == 'broker' for c in commands):
        raise ValueError('Stock procstart example changed')
    if not isinstance(load(config/'dsistartup.json')['on_startup_normal'], list):
        raise ValueError('Normal startup command list missing')
    return {'sha256': SHA256, 'process_type': 'framework servicemgr.external',
            'command': 'procstart', 'startup_list': 'dsistartup.on_startup_normal',
            'scope': 'Static firmware/config evidence; cold-boot launch, exit tracking and restart require HU validation'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('config', type=Path)
    parser.add_argument('--util', type=Path, help='Saved P5092 libutil.so for framework filename override proof')
    args = parser.parse_args()
    result = inspect(args.binary, args.config)
    if args.util:
        result['framework_override'] = inspect_framework_override(args.util)
    print(json.dumps(result, indent=2))
