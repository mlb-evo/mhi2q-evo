#!/usr/bin/env python3
"""Check saved ARM mode-encoder traces; never run a firmware transport."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.emulate_p5092_bt_handoff_proxy import PROXY_HASH, trace
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: p5092_bt_handoff_proxy_test.py PROXY')
    elf = SavedELF(Path(sys.argv[1]), PROXY_HASH)
    # Literal expectations keep mode values/method ID independent of the tool.
    cases = [
        (2, ['02:00:00:00:00:01'], None,
         [['mode', 2], ['null_flag', 0], ['count', 1], ['null_flag', 0],
          ['string', '02:00:00:00:00:01'], ['finish']], False),
        (0, [], None,
         [['mode', 0], ['null_flag', 0], ['count', 0], ['finish']], False),
        (2, None, None,
         [['mode', 2], ['null_flag', 1], ['finish']], False),
        (2, ['02:00:00:00:00:01', None], None,
         [['mode', 2], ['null_flag', 0], ['count', 2], ['null_flag', 0],
          ['string', '02:00:00:00:00:01'], ['null_flag', 1], ['finish']], False),
        (2, [], 1, [['mode', 2], ['finish']], True),
        (2, ['02:00:00:00:00:01'], 5,
         [['mode', 2], ['null_flag', 0], ['count', 1], ['null_flag', 0],
          ['string', '02:00:00:00:00:01'], ['finish']], True),
    ]
    for mode, addresses, fail_at, expected, failed in cases:
        result = trace(elf, mode, addresses, fail_at)
        assert result == {
            'method': 8, 'operations': expected, 'serializer_failed': failed,
            'wire_bytes_verified': False, 'transport_or_bluetooth_executed': False,
        }, result
    print('P5092 BT mode encoder: six bounded ARM traces passed')


if __name__ == '__main__':
    main()
