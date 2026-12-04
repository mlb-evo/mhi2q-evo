#!/usr/bin/env python3
"""Pin unchanged saved stock configuration; never create a replacement JSON."""
import hashlib
import json
from pathlib import Path
import zlib

root = Path(__file__).resolve().parent.parent
source = root / 'deploy/wireless/handoff/framework.json.original'
data = source.read_bytes()
config = json.loads('\n'.join(line for line in data.decode().splitlines()
                              if not line.lstrip().startswith('#')))
agent, = [item for item in config['procs'] if item['name'] == 'dio_manager']
assert agent['id'] == 351 and agent['exec'] is None and agent['node'] == 'mmx'
assert agent['transport']['comm']['mmx']['resman']['path'] == 'dio_manager'
out = root / 'build/wireless-receiver'
out.mkdir(parents=True, exist_ok=True)
(out / 'dsicarplay_config.h').write_text(
    '#ifndef DSICARPLAY_CONFIG_H\n#define DSICARPLAY_CONFIG_H\n'
    f'#define WD_FRAMEWORK_BYTES {len(data)}u\n'
    f'#define WD_FRAMEWORK_CRC32 0x{zlib.crc32(data):08x}u\n#endif\n')
(out / 'stock-framework.sha256').write_text(hashlib.sha256(data).hexdigest() + '\n')
