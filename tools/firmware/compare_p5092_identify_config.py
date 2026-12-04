#!/usr/bin/env python3
"""Compare only message arrays in saved dio config against one APDIAG exchange."""
import argparse
import hashlib
import json
from pathlib import Path
import re
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.analyze_wireless_identify import analyze


def compare(config, log):
    text = config.read_text()
    # Saved production file permits full-line ## comments; do not edit the file.
    text = '\n'.join(line for line in text.splitlines() if not line.lstrip().startswith('#'))
    runtime = analyze(log.read_text())['before']['messages']
    result = {'config_sha256': hashlib.sha256(config.read_bytes()).hexdigest()}
    for direction, key, extra in [('sent', 'MessagesSentByAccessory', [0xea03]),
                                   ('received', 'MessagesReceivedFromDevice', [0xea00, 0xea01])]:
        matches = re.findall(r'"' + key + r'"\s*:\s*(\[[^\]]*\])', text)
        if len(matches) != 1:
            raise ValueError('Expected one array: ' + key)
        ids = [int(value, 16) for value in json.loads(matches[0])]
        expected = ids + [value for value in extra if value not in ids]
        actual = [int(value, 16) for value in runtime[direction]['ids']]
        result[direction] = {
            'config_count': len(ids), 'runtime_count': len(actual),
            'config_is_runtime_prefix': actual[:len(ids)] == ids,
            'runtime_matches_config_plus_dio_extras': actual == expected,
            'runtime_extra_ids': [hex(value) for value in actual if value not in ids],
            'wireless_config_ids': [hex(value) for value in ids
                                    if value in (0x4300, 0x4301, 0x4e0d, 0x4e0e, 0x5702, 0x5703)]}
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('config', type=Path)
    parser.add_argument('log', type=Path)
    args = parser.parse_args()
    print(json.dumps(compare(args.config, args.log), indent=2))
