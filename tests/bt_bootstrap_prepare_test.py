"""Execute actual BT bootstrap preparation, with file/identity/AP boundaries mocked.

No receiver image/spawn/readiness definitions are provided: bootstrap must compile
and succeed without them. No real files, helper processes, sockets or HU calls.
"""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_wireless_runtime.h').read_text()
start = source.index('static int bt_wireless_runtime_prepare_bootstrap(')
end = source.index('/* Worker preparation;', start)
with tempfile.TemporaryDirectory(prefix='bt-bootstrap-', dir='/private/tmp') as directory:
    work = Path(directory)
    wrapper_start = source.index('static int bt_wireless_runtime_prepare(const char *token)')
    wrapper_end = source.index('\nenum {', wrapper_start)
    (work / 'bt_bootstrap_under_test.h').write_text(source[start:end] + '\n' + source[wrapper_start:wrapper_end])
    for extra in ([],):
        subprocess.run([os.environ.get('CC', 'cc'), *extra, '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_bootstrap_prepare_test.c'),
                    str(ROOT / 'src/common/carplay_bootstrap_paths.c'),
                    str(ROOT / 'src/common/iap2/iap2_control_codec.c'),
                    '-o', str(work / 'test')], check=True)
        subprocess.run([str(work / 'test')], check=True)
print('BT bootstrap preparation: no receiver image/spawn/readiness dependency PASS (boundaries mocked)')
