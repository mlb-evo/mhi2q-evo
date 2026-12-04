"""Service readiness CLI: independent IPC vectors, no launch or lifecycle side effects."""
import concurrent.futures
import os
from pathlib import Path
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='vr-', dir='/tmp') as tmp:
    d = Path(tmp)
    install = d/'hooks'
    install.mkdir()
    service = install/'carplay_video_service'
    fake = install/'fake_service'
    stop = d/'stop'
    subprocess.run(['sh', str(ROOT/'scripts/build_video_service_host.sh'), str(service),
                    '-DVS_READY_TIMEOUT_MS=1200', '-DVS_SESSION_CONTROL_PORT=0', f'-DCV_CONTROL_PATH="{d}/ipc"',
                    f'-DVS_SERVICE_LOCK="{d}/lock"', f'-DVS_SERVICE_PID="{d}/pid"',
                    f'-DVS_STOP_FILE="{stop}"'], check=True)
    fake.write_text("""#!/usr/bin/env python3
import fcntl,os,selectors,signal,socket,sys
from pathlib import Path
d=Path(sys.argv[1]).parent
lock=(d/'service-lock').open('w')
try: fcntl.lockf(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
except BlockingIOError: sys.exit(1)
with (d/'starts').open('a') as f:f.write(str(os.getpid())+'\\n')
sel=selectors.DefaultSelector()
for suffix in ('', '.main', '.splash'):
    if suffix=='.main' and (d/'no-main').exists():continue
    if suffix=='.splash' and (d/'no-splash').exists():continue
    path=str(d/'ipc')+suffix
    try:os.unlink(path)
    except FileNotFoundError:pass
    s=socket.socket(socket.AF_UNIX);s.bind(path);s.listen(8)
    sel.register(s,selectors.EVENT_READ)
while True:
    for key,_ in sel.select():
        c,_=key.fileobj.accept()
        with c:
            c.settimeout(2)
            if (d/'busy').exists():
                c.sendall(b'CVR2\\x01\\0\\0\\0')
            else:
                data=b''
                while len(data)<112:
                    chunk=c.recv(112-len(data))
                    if not chunk:break
                    data+=chunk
                # Independent CVR2 readiness vector, no media ownership.
                if data==b'CVR2\\x03'+bytes(107):
                    c.sendall(b'CVR2'+bytes(4))
                else:c.sendall(b'CVR2\\x02'+bytes(3))
""")
    fake.chmod(0o755)
    for name in ('carplay_video_decoder', 'wireless_video_decoder'):
        path=install/name;path.write_text('#!/bin/sh\nexit 0\n');path.chmod(0o755)
    def ready(main=True):
        return subprocess.run([str(service), '--wait-ready', str(install)]+(['--main'] if main else []),
                              capture_output=True, timeout=7).returncode
    child = None
    try:
        assert ready() == 1
        (install/'carplay_video_auto.enabled').touch()
        install.chmod(0o555)
        assert ready() == 1
        assert not (d/'starts').exists()
        assert not (d/'lock').exists() and not (d/'pid').exists()
        for args in (['--run', str(install)], ['--ensure', str(install)],
                     ['--wait-ready'], ['--wait-ready', str(install), '--bad']):
            assert subprocess.run([str(service), *args], capture_output=True).returncode == 2
        child = subprocess.Popen([str(fake), str(install)])
        with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
            assert list(pool.map(lambda _: ready(), range(6))) == [0]*6
        (d/'busy').touch()
        assert ready() == 0
        (d/'busy').unlink()
        assert not (d/'lock').exists() and not (d/'pid').exists()
        child.terminate(); child.wait(timeout=3)
        (d/'no-main').touch()
        child = subprocess.Popen([str(fake), str(install)])
        assert ready() == 1
        assert ready(False) == 0
        stop.touch()
        assert ready() == 1
        assert child.poll() is None
        stop.unlink()
        install.chmod(0o755)
        (install/'wireless_video_decoder').unlink()
        assert ready() == 1
        assert ready(False) == 0
        (install/'carplay_video_auto.enabled').unlink()
        assert ready(False) == 1
        assert child.poll() is None
        child.terminate(); child.wait(timeout=3)
        # Now start the real service. Readiness must bypass its singleton and
        # leave its PID untouched. Explicit stop and disable prevent relaunch.
        (install/'carplay_video_auto.enabled').touch()
        child = subprocess.Popen([str(service), str(install)], stderr=subprocess.DEVNULL)
        assert ready(False) == 0
        assert (d/'pid').read_text().strip() == str(child.pid)
        assert subprocess.run([str(service), str(install)], capture_output=True).returncode != 0
        assert (d/'pid').read_text().strip() == str(child.pid)
        stop.touch()
        assert child.wait(timeout=4) == 0
        assert subprocess.run([str(service), str(install)], capture_output=True).returncode == 0
        assert ready(False) == 1
        stop.unlink()
        child = subprocess.Popen([str(service), str(install)], stderr=subprocess.DEVNULL)
        assert ready(False) == 0
        (install/'carplay_video_auto.enabled').unlink()
        assert child.wait(timeout=4) == 0
        assert subprocess.run([str(service), str(install)], capture_output=True).returncode == 0
    finally:
        install.chmod(0o755)
        if child is not None and child.poll() is None:
            child.terminate(); child.wait(timeout=3)
print('Readiness CLI: no launch, concurrent/busy IPC, main gate, readonly install, disable/stop PASS')
