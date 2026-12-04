"""Production event observer/lifecycle, with borrowed remote memory mapped by fixture."""
import os
from pathlib import Path
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_phone_events.c').read_text()
start = source.index('static void observe_event(')
end = source.index('\nvoid bt_phone_callback(', start)
body = source[start:end]
# Only native address dereferencing is mapped to host fixture storage. The real
# ARM slot enumerator and callback ABI are checked by the saved-firmware oracle.
body = body.replace('(const void *)(uintptr_t)(BT_PHONE_REMOTE_TABLE + i * BT_PHONE_REMOTE_BYTES)', 'test_remote_at(BT_PHONE_REMOTE_TABLE + i * BT_PHONE_REMOTE_BYTES)')
body = body.replace('(const void *)(uintptr_t)pointer', 'test_remote_at(pointer)')
assert '(uintptr_t)' not in body
with tempfile.TemporaryDirectory(prefix='bt-phone-events-') as directory:
    work = Path(directory)
    (work / 'observer.h').write_text(body)
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-pthread', '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_phone_events_test.c'),
                    str(ROOT / 'src/hook_btstack/bt_phone_lifecycle.c'),
                    str(ROOT / 'src/common/async_log.c'), '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True)
print('BT production event observer: connected, duplicate, disconnect/reconnect, invalid pointer, reconciliation and SDK restart PASS (remote memory/spawn mocked)')
