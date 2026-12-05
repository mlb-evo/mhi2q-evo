#!/usr/bin/env python3
"""Pin the unchanged stock framework.json; never create a replacement JSON."""
import json
from pathlib import Path

import stock_framework

root = Path(__file__).resolve().parent.parent
# The private handoff copy keeps the stock dio_manager agent the manager serves.
private = root / 'deploy/wireless/handoff/framework.json'
config = json.loads('\n'.join(line for line in private.read_text().splitlines()
                              if not line.lstrip().startswith('#')))
agent, = [item for item in config['procs'] if item['name'] == 'dio_manager']
assert agent['id'] == 351 and agent['exec'] is None and agent['node'] == 'mmx'
assert agent['transport']['comm']['mmx']['resman']['path'] == 'dio_manager'
out = root / 'build/wireless-receiver'
out.mkdir(parents=True, exist_ok=True)
(out / 'dsicarplay_config.h').write_text(
    '#ifndef DSICARPLAY_CONFIG_H\n#define DSICARPLAY_CONFIG_H\n'
    f'#define WD_FRAMEWORK_BYTES {stock_framework.SIZE}u\n'
    f'#define WD_FRAMEWORK_CRC32 0x{stock_framework.CRC32:08x}u\n#endif\n')
(out / 'stock-framework.sha256').write_text(stock_framework.SHA256 + '\n')
