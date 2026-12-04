"""Actual BT worker publisher; file reader/channel/SDK snapshot boundaries mocked."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_wireless_runtime.h').read_text()
start = source.rindex('enum {', 0, source.index('static void bt_wireless_runtime_bootstrap_update('))
end = source.index('/* Worker only, outside SDK mutex:', start)
with tempfile.TemporaryDirectory(prefix='bt-publish-') as name:
    work = Path(name)
    (work / 'bt_bootstrap_publish_under_test.h').write_text(source[start:end])
    for extra in ([],):
        subprocess.run([os.environ.get('CC', 'cc'), *extra, '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-pthread', '-I' + str(work),
                    str(ROOT / 'tests/bt_bootstrap_publish_test.c'),
                    str(ROOT / 'src/common/carplay_bt_bootstrap.c'),
                    str(ROOT / 'src/common/async_log.c'), '-o', str(work / 'test')], check=True)
        subprocess.run([str(work / 'test')], check=True)
print('BT publisher: exact serial, phone/token/name association, local addresses, loss withdrawal PASS (boundaries mocked)')
