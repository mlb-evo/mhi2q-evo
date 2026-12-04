"""Exercise held inventory children and session handoffs through real Java IPC."""
import socket
import subprocess
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


with tempfile.TemporaryDirectory(prefix='cv-handoff-') as temp:
    directory = Path(temp)
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    definitions = {
        'VS_SESSION_CONTROL_PORT': str(port),
        'VS_SERVICE_PID': '"'+str(directory/'pid')+'"',
        'VS_STOP_FILE': '"'+str(directory/'stop')+'"',
        'VS_SERVICE_LOCK': '"'+str(directory/'lock')+'"',
        'VS_DECODER_LOG': '"'+str(directory/'decoder.log')+'"',
        'VS_TEST_RECEIVER_STATE': '"'+str(directory/'receiver')+'"',
    }
    sources = [
        'tests/video_service_receiver_stub.c', 'src/carplay_video_service/service.c',
        'src/carplay_video_service/renderer_child.c',
        'src/common/async_log.c', 'src/carplay_video_service/readiness.c',
        'src/common/carplay_video/receiver_ipc.c',
        'src/carplay_video_service/session_control.c', 'src/common/carplay_video/intent.c',
    ]
    subprocess.run(['cc', '-std=c99', '-D_GNU_SOURCE', '-Wall', '-Wextra', '-Werror',
                    '-pthread', '-fsanitize=address,undefined',
                    *['-D'+name+'='+value for name, value in definitions.items()],
                    *[str(ROOT/source) for source in sources],
                    '-o', str(directory/'service')], check=True)
    (directory/'carplay_video_auto.enabled').touch()
    (directory/'hold').touch()
    (directory/'receiver').write_text('1 0\n')
    (directory/'dmdt_capture').write_text('''#!/usr/bin/env python3
import os, time
from pathlib import Path
p = Path(__file__).parent
with (p/'checks').open('a') as f:
    f.write(str(os.getpid())+'\\n')
while (p/'hold').exists():
    time.sleep(.02)
print('displaymanager knows 1 displayables:')
print('99 background')
''')
    (directory/'carplay_video_decoder').write_text('''#!/usr/bin/env python3
import os, socket, sys, time
from pathlib import Path
p = Path(__file__).parent
s = socket.socket(fileno=3)
s.setblocking(False)
with (p/'starts').open('a') as f:
    f.write(str(os.getpid())+' '+next(x for x in sys.argv if x.startswith('--auto-session='))+'\\n')
while True:
    try:
        if not s.recv(64):
            break
    except BlockingIOError:
        pass
    try:
        s.send(b'P')
    except BlockingIOError:
        pass
    time.sleep(.03)
''')
    for name in ('dmdt_capture', 'carplay_video_decoder'):
        (directory/name).chmod(0o755)
    state = {'token': '100-1', 'connected': 1}
    stopped = threading.Event()
    client = None
    thread = None
    log = (directory/'service.log').open('w')
    service = subprocess.Popen([str(directory/'service'), str(directory)], stdout=log, stderr=log)

    def contents(name):
        path = directory/name
        return path.read_text() if path.exists() else ''

    def lines(name):
        return contents(name).splitlines()

    def until(predicate, timeout=6):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            assert service.poll() is None, contents('service.log')
            time.sleep(.03)
        raise AssertionError(contents('service.log'))

    def receiver(epoch, wireless):
        staging = directory/'receiver.new'
        staging.write_text(f'{epoch} {wireless}\n')
        staging.replace(directory/'receiver')

    def pump():
        while not stopped.is_set():
            try:
                client.sendall(f"CPMAP3 {state['token']} {state['connected']} 0 0\n".encode())
                client.recv(1)
            except OSError:
                return
            stopped.wait(.05)

    try:
        deadline = time.monotonic()+5
        while client is None and time.monotonic() < deadline:
            try:
                client = socket.create_connection(('127.0.0.1', port), .5)
            except OSError:
                time.sleep(.03)
        assert client is not None, contents('service.log')
        thread = threading.Thread(target=pump)
        thread.start()
        until(lambda: len(lines('checks')) == 1)
        # Valid wireless AVC appears during the already running Java preflight.
        receiver(1, 1)
        time.sleep(.4)
        assert len(lines('checks')) == 1 and 'child-stop' not in contents('service.log')
        (directory/'hold').unlink()
        until(lambda: len(lines('starts')) == 1)
        assert lines('starts')[0].endswith('--auto-session=0-1'), lines('starts')
        state['token'] = '100-2'
        time.sleep(.4)
        assert len(lines('checks')) == len(lines('starts')) == 1
        assert 'child-stop' not in contents('service.log'), contents('service.log')

        # A real owner loss must stop the running wireless decoder.
        receiver(0, 0)
        until(lambda: 'reason=phone-disconnected' in contents('service.log'))
        until(lambda: 'preflight=0' in contents('service.log'))
        (directory/'hold').touch()
        receiver(2, 0)
        until(lambda: len(lines('checks')) == 2)
        # New receiver generation must cancel held preflight, even if Java token matches.
        receiver(3, 0)
        until(lambda: len(lines('checks')) == 3)
        assert 'reason=receiver-epoch-changed' in contents('service.log')
        assert len(lines('starts')) == 1, 'Stale preflight launched a decoder'
        (directory/'hold').unlink()
        until(lambda: len(lines('starts')) == 2)
        assert lines('starts')[1].endswith('--auto-session=100-2')

        # A real Java session change still replaces a running USB decoder.
        (directory/'hold').touch()
        state['token'] = '100-3'
        until(lambda: len(lines('checks')) == 4)
        assert 'reason=session-token-changed' in contents('service.log')
        receiver(0, 0)
        until(lambda: contents('service.log').count('preflight=1') >= 4)
        time.sleep(.3)
        assert len(lines('starts')) == 2, 'Disconnected preflight launched a decoder'

        # Normal USB start uses the current token even if Java changed it during preflight.
        receiver(4, 0)
        until(lambda: len(lines('checks')) == 5)
        state['token'] = '100-4'
        time.sleep(.3)
        assert len(lines('checks')) == 5
        (directory/'hold').unlink()
        until(lambda: len(lines('starts')) == 3)
        assert lines('starts')[2].endswith('--auto-session=100-4')
        state['connected'] = 0
        until(lambda: contents('service.log').count('preflight=0') >= 3)
    finally:
        stopped.set()
        if client:
            client.close()
        if thread:
            thread.join(timeout=2)
        service.terminate()
        try:
            service.wait(timeout=6)
        except subprocess.TimeoutExpired:
            service.kill()
            service.wait()
        log.close()
    assert service.returncode == 0, contents('service.log')
    assert 'AddressSanitizer' not in contents('service.log')
    assert 'runtime error:' not in contents('service.log')
print('Service handoff: one preflight, current launch token, wireless Java refresh, '
      'owner loss, stale generation, USB token change and disconnect passed')
