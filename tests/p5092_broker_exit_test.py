#!/usr/bin/env python3
"""Independent literal regression for saved brokerproxy exit/use instructions."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_broker_exit import BROKER_HASH, inspect, replay
from tools.firmware.inspect_p5092_wireless_path import SavedELF

if len(sys.argv) != 2:
    raise SystemExit('usage: p5092_broker_exit_test.py LIBBROKERPROXY')
elf = SavedELF(Path(sys.argv[1]), BROKER_HASH)
report = inspect(elf)
assert report['object'] == 'probes::CounterProbe'
assert report['static_destructor_va'] == '0x4adc'
assert report['cached_pointer_va'] == '0xc61c'
assert replay(elf, False) == {'events': ['probe_use'], 'faults': []}
assert replay(elf, True) == {'events': ['delete'], 'faults': [('0x5ec4', '0x7800004d')]}
print('P5092 broker exit: native static deletion/use interleaving reproduced; live probe passed')
