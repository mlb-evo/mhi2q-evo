"""Real RFCOMM step: bootstrap owns transport; SI manager readiness owns START."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_rfcomm.c').read_text()
start = source.index('static void bt_rfcomm_step(void) {')
end = source.index('/* Worker only, outside SDK lock.', start)
constants = re.search(r'enum\s*\{\s*RF_CONTROL_FIRST_SLOT.*?\};', source, re.S)[0]
traces = '\n'.join(re.findall(r'^#define RF_(?:TX|RC)_TRACE .*$', source, re.M))
with tempfile.TemporaryDirectory(prefix='bt-transport-liveness-') as directory:
    work = Path(directory)
    (work / 'bt_transport_step_under_test.h').write_text(constants + '\n' + traces + '\n' + source[start:end])
    for unified in (1,):
        executable = work / ('test-' + str(unified))
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined',
                        '-I' + str(work), str(ROOT / 'tests/bt_transport_liveness_test.c'),
                        str(ROOT / 'src/common/iap2/iap2_carplay_control.c'),
                        str(ROOT / 'src/common/iap2/iap2_control_codec.c'),
                        str(ROOT / 'src/common/async_log.c'), '-pthread', '-o', str(executable)], check=True)
        subprocess.run([str(executable)], check=True)
print('RFCOMM transport: no-manager unified detection, missing bootstrap and auth failure PASS')
