#!/usr/bin/env python3
"""Verify identity-source evidence in saved P5092 firmware; never execute it."""
import argparse
import json
import hashlib
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from scripts.identity_source_files import parse, IDENTITY_CONFIGS
from scripts import analyze_wireless_identify as identify


def inspect(path):
    elf = SavedELF(path, FILES['dio'][1])
    expect_words(elf, {
        0x1390f8: 0xe3a030ff,  # Read up to 255 bytes, not strlen or stripped text.
        0x139114: 0xe35600ff,
        0x139150: 0xe1a02006,  # Digest update length = actual read count.
        0x139154: 0xe28d1008,
        0x13915c: 0xe5933014,
        0x139160: 0xe12fff33,
        0x17c450: 0xe0851001,
        0x17c468: 0xe0851001,
        0x17c540: 0xe28600d4,  # Brand-state override, not an arbitrary name string.
        0x17c5f8: 0xe59600d4,
        0x178d18: 0xe58570d4,  # Copy the incoming brand state.
        0x17cd08: 0xe59fc71c,  # Literal "en" -> current language.
        0x17ce2c: 0xe59f3608,  # Literal "de" -> second supported language.
        0x17cd74: 0xe12fff34,
        0x17ce08: 0xe12fff3c,
        0x17ce7c: 0xe12fff34,
    })
    calls = {0x139108: 0x138e7c, 0x139148: 0x112c74,
             0x139168: 0x112eb4, 0x139174: 0x112800}
    for call, target in calls.items():
        if elf.arm_bl_target(call) != target:
            raise ValueError('Identity source call changed at %#x' % call)
    if elf.string(0x18fd14) != '/dev/nvsku/serial_num':
        raise ValueError('Serial source path changed')
    if elf.string(0x19ef14) != 'MIB2' or elf.string(0x19ef1c) != '1.0.0':
        raise ValueError('Stock model/hardware constants changed')
    # Pinned ELF imports establish the digest API, not an inferred 32-char shape.
    for symbol in (b'_ZN4util9MD5EngineC1Ev', b'_ZN4util9MD5Engine6digestEv',
                   b'digestToHex'):
        if symbol not in elf.raw:
            raise ValueError('Required digest symbol absent')
    for address, value in ((0x18e29c, 'en'), (0x18de4c, 'de'),
                           (0x18a2bc, 'dio_manager')):
        if elf.string(address) != value:
            raise ValueError('Identity language/config literal changed')
    if elf.arm_bl_target(0x17c5fc) != 0x1782c0:
        raise ValueError('Brand override mapping call changed')
    return {
        'firmware_sha256': elf.sha256,
        'serial': {'source': '/dev/nvsku/serial_num', 'read_limit': 255,
                   'transform': 'MD5 over exact read bytes -> util::DigestEngine::digestToHex',
                   'warning': 'Do not trim whitespace or transmit the raw NVSKU serial'},
        'model': {'stock_va': '0x19ef14', 'source': 'pinned dio_manager constant'},
        'hardware_version': {'stock_va': '0x19ef1c', 'source': 'pinned dio_manager constant'},
        'configuration_candidates': ['iap2.accessoryIdentification.manufacturer',
                                     'iap2.accessoryIdentification.firmwareVersion',
                                     'iap2.accessoryIdentification.displayName'],
        'name_source': {'fallback': 'iap2.accessoryIdentification.displayName',
                        'override': 'brand-state member +0xd4 -> mapping at 0x1782c0',
                        'live_override_state': 'not collected'},
        'languages': {'current': 'en', 'supported': ['en', 'de'],
                      'source': 'literals in pinned DIO identity builder 0x17cd00..0x17ce7c',
                      'scope': 'this stock builder; not inferred from HMI or phone PPS'},
        'unresolved': ['current effective configuration selection and overrides',
                       'current runtime brand-state override',
                       'live source-provider implementation and end-to-end validation'],
        'gap': 'WCP-ID-01 remains OPEN; source audit is not a live identity provider',
    }


def inspect_digest_format(path):
    from tools.firmware.inspect_p5092_loader import UTIL
    elf = SavedELF(path, UTIL)
    expect_words(elf, {0xd5a98: 0xe206600f, 0xd5aa4: 0xe7dab006,
                       0xd5b34: 0xe5d56000, 0xd5b3c: 0xe7dac226})
    # PIC base + hex-table offset used by the actual high/low-nibble lookups.
    base = 0xd5a44 + 8 + elf.word(0xd5d68)
    table = (base + elf.word(0xd5d74)) & 0xffffffff
    if elf.string(table) != '0123456789abcdef':
        raise ValueError('Stock digest alphabet changed')
    return {'util_sha256': elf.sha256, 'hex_table_va': hex(table),
            'format': 'two lowercase hexadecimal characters per digest byte'}


def compare_capture(capture, stock_log):
    """Report comparisons only: never emit raw serial, its digest or identity strings."""
    sources = parse((capture / 'files-stream.bin').read_bytes())
    for name, data in sources.items():
        if (capture / 'files' / name.lstrip('/')).read_bytes() != data:
            raise ValueError('Extracted source differs from framed capture: ' + name)
    serial = sources['/dev/nvsku/serial_num']
    configs = {name: json.loads('\n'.join(
        line for line in sources[name].decode('utf-8').splitlines()
        if not line.lstrip().startswith('#')))
        for name in IDENTITY_CONFIGS if name in sources}
    if not configs:
        raise ValueError("No captured identity configuration")
    # Compare the BEFORE stage, before any hook modifications.
    frame = identify.extracts(stock_log.read_text())[0]
    pairs = identify.tlvs(frame[identify.IAP2_IDENTIFICATION_HEADER_BYTES:])

    def singleton(tag):
        values = [value for key, value in pairs if key == tag]
        if len(values) != 1:
            raise ValueError('Missing/duplicate stock identity singleton')
        return values[0]

    digest = hashlib.md5(serial).hexdigest().encode('ascii') + b'\0'
    fields = ((identify.IAP2_IDENTIFICATION_NAME, 'displayName'),
              (identify.IAP2_IDENTIFICATION_MANUFACTURER, 'manufacturer'),
              (identify.IAP2_IDENTIFICATION_FIRMWARE_VERSION, 'firmwareVersion'))
    return {
        'capture_sources_match_extracted_files': True,
        'serial_bytes': len(serial),
        'exact_raw_md5_matches_stock_serial': singleton(identify.IAP2_IDENTIFICATION_SERIAL) == digest,
        'configuration_files_identical': len(configs) > 1 and len({sources[name] for name in configs}) == 1,
        'config_vs_historical_stock': {
            name: {key: singleton(tag) == config['iap2']['accessoryIdentification'][key].encode('utf-8') + b'\0'
                   for tag, key in fields} for name, config in configs.items()},
        'stock_model_matches_pinned_constant': singleton(identify.IAP2_IDENTIFICATION_MODEL) == b'MIB2\0',
        'stock_hardware_matches_pinned_constant': singleton(identify.IAP2_IDENTIFICATION_HARDWARE_VERSION) == b'1.0.0\0',
        'stock_current_language_matches_builder': singleton(identify.IAP2_IDENTIFICATION_CURRENT_LANGUAGE) == b'en\0',
        'stock_supported_languages_match_builder':
            [value for tag, value in pairs if tag == identify.IAP2_IDENTIFICATION_SUPPORTED_LANGUAGE] == [b'en\0', b'de\0'],
        'scope': 'new read-only sources versus historical stock BEFORE Identify; no current process state',
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dio', type=Path)
    parser.add_argument('--util', type=Path, help='saved P5092 libutil.so for digest-format checks')
    parser.add_argument('--capture', type=Path, help='private identity-source capture directory')
    parser.add_argument('--stock-log', type=Path, help='complete historical APDIAG Identify exchange')
    args = parser.parse_args()
    if bool(args.capture) != bool(args.stock_log):
        parser.error('--capture and --stock-log must be supplied together')
    result = inspect(args.dio)
    if args.util:
        result['digest_format'] = inspect_digest_format(args.util)
    if args.capture:
        result['capture_comparison'] = compare_capture(args.capture, args.stock_log)
    print(json.dumps(result, indent=2))
