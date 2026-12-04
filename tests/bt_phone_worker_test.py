"""Run the production connection worker; SDK/radio/helper IO are explicit fixtures."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_phone_events.c').read_text()
start = source.index('static void *run_connection(')
end = source.index('\nstatic int spawn_connection(', start)
body = source[start:end].replace('sdk = (pthread_mutex_t *)(uintptr_t)pointer;', 'sdk = &test_sdk;')
with tempfile.TemporaryDirectory(prefix='bt-phone-worker-') as directory:
    work = Path(directory)
    (work / 'worker.h').write_text(body)
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-pthread', '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_phone_worker_test.c'),
                    str(ROOT / 'src/hook_btstack/bt_phone_lifecycle.c'),
                    str(ROOT / 'src/common/async_log.c'), '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True)
print('BT production worker: open rejection -> cleanup -> fresh SDP, bounded retries and cancellation PASS (SDK/radio/helper IO mocked)')
