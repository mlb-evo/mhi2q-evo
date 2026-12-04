"""Real IPC controller/child processes; no HU graphics."""
import os, signal, socket, subprocess, tempfile, threading, time
from pathlib import Path
root=Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix='map-service-') as temp:
    d=Path(temp)
    port_socket=socket.socket(); port_socket.bind(('127.0.0.1',0)); port=port_socket.getsockname()[1]; port_socket.close()
    subprocess.run(['cc','-std=c99','-D_GNU_SOURCE','-Wall','-Wextra','-Werror',f'-DVS_SESSION_CONTROL_PORT={port}',
        f'-DVS_SERVICE_PID="{d}/pid"',f'-DVS_STOP_FILE="{d}/stop"',f'-DVS_SERVICE_LOCK="{d}/lock"',f'-DVS_DECODER_LOG="{d}/decoder.log"',
        str(root/'tests/video_service_receiver_stub.c'),str(root/'src/carplay_video_service/service.c'),str(root/'src/carplay_video_service/renderer_child.c'),str(root/'src/common/async_log.c'),str(root/'src/carplay_video_service/readiness.c'),str(root/'src/common/carplay_video/receiver_ipc.c'),str(root/'src/carplay_video_service/session_control.c'),str(root/'src/common/carplay_video/intent.c'),'-o',str(d/'service')],check=True)
    for size in (0,1,255,65537):
        f=d/'crc'; f.write_bytes(bytes(i%251 for i in range(size)))
        assert subprocess.check_output([str(d/'service'),'--cksum',str(f)],text=True).split()==subprocess.check_output(['cksum',str(f)],text=True).split()[:2]
    disabled = subprocess.run([str(d/'service'), str(d)], capture_output=True, text=True, timeout=5)
    assert disabled.returncode == 0 and 'skip enable-access' in disabled.stderr
    assert not (d/'pid').exists(), 'Disabled service entered startup'
    (d/'carplay_video_auto.enabled').touch()
    (d/'stop').touch()
    stopped_start = subprocess.run([str(d/'service'), str(d)], capture_output=True, text=True, timeout=5)
    assert stopped_start.returncode == 0 and 'skip stop-marker' in stopped_start.stderr
    assert not (d/'pid').exists(), 'Stopped service entered startup'
    (d/'stop').unlink()
    (d/'inventory').write_text('displaymanager knows 2 displayables:\n99 background\n3 occupied\n')
    (d/'dmdt_capture').write_text('#!/bin/sh\ncat "'+str(d/'inventory')+'"\n')
    (d/'carplay_video_decoder').write_text('''#!/usr/bin/env python3
import os, socket, time
from pathlib import Path
p=Path(__file__).parent
s=socket.socket(fileno=3); s.setblocking(False)
with (p/'starts').open('a') as f: f.write(str(os.getpid())+'\\n')
while True:
    try:
        x=s.recv(20)
        if not x: break
        with (p/'views').open('a') as f: f.write(''.join(c for c in x.decode() if c in 'FSC'))
        with (p/'menus').open('a') as f: f.write(''.join(c for c in x.decode() if c in 'Hh'))
    except BlockingIOError: pass
    if not (p/'freeze').exists():
        try: s.send(b'P')
        except BlockingIOError: pass
    time.sleep(.05)
''')
    for n in ('dmdt_capture','carplay_video_decoder'): (d/n).chmod(0o755)
    log=(d/'service.log').open('w'); service=subprocess.Popen([str(d/'service'),str(d)],stdout=log,stderr=log)
    client=None; stopped=threading.Event(); state=[1,0,0]; errors=[]
    def wait_for(test,seconds=5):
        end=time.monotonic()+seconds
        while time.monotonic()<end:
            if test():return
            time.sleep(.05)
        raise AssertionError((d/'service.log').read_text())
    def connect():
        for _ in range(40):
            try:return socket.create_connection(('127.0.0.1',port),.5)
            except OSError:time.sleep(.05)
        raise AssertionError('No IPC listener')
    def pump():
        while not stopped.wait(.1):
            try:client.sendall(f'CPMAP3 100-1 {state[0]} {state[1]} {state[2]}\n'.encode())
            except OSError:return
    try:
        client=connect()
        duplicate = subprocess.run([str(d/'service'), str(d)], capture_output=True, text=True, timeout=5)
        assert duplicate.returncode == 1 and 'singleton lock' in duplicate.stderr
        assert service.poll() is None, 'Diagnostic duplicate attempt displaced existing service'
        assert 'stage=session-control' in (d/'service.log').read_text()
        assert 'stage=background' in (d/'service.log').read_text()
        assert 'stage=receiver' in (d/'service.log').read_text()
        client.sendall(b'CPMAP3 100-1 0 0\n')
        assert client.recv(1)==b'A', 'Missing state acknowledgement'
        # An idle service wakes on TCP input, without its old 250 ms sleep.
        client.settimeout(.18)
        for _ in range(4):
            client.sendall(b'CPMAP3 100-1 0 0\n')
            assert client.recv(1)==b'A'
        client.settimeout(.5)
        thread=threading.Thread(target=pump); thread.start()
        # Observe one rejected preflight, rather than depending on the old
        # service sleep to fit exactly one retry into an arbitrary .7 seconds.
        wait_for(lambda:'preflight=1 status=0 pass=0' in (d/'service.log').read_text())
        assert not (d/'starts').exists(), 'Occupied video ID accepted'
        (d/'inventory').write_text('displaymanager knows 1 displayables:\n99 background\n')
        wait_for(lambda:(d/'starts').exists(),5)
        first=int((d/'starts').read_text().splitlines()[0]); assert service.poll() is None
        state[1]=1; wait_for(lambda:(d/'views').exists() and 'S' in (d/'views').read_text())
        for mode in (0,1,2,0,2,1):
            state[1]=mode
            wait_for(lambda:(d/'views').read_text().endswith('C' if mode==2 else 'S' if mode else 'F'))
        assert len((d/'starts').read_text().splitlines())==1, 'View change restarted decoder'
        state[2]=1
        wait_for(lambda:(d/'menus').read_text().endswith('H'))
        state[2]=0
        wait_for(lambda:(d/'menus').read_text().endswith('h'))
        state[2]=1
        wait_for(lambda:(d/'menus').read_text().endswith('H'))
        assert len((d/'starts').read_text().splitlines())==1, 'Menu toggle restarted decoder'
        before=time.monotonic(); os.kill(first,signal.SIGKILL)
        wait_for(lambda:len((d/'starts').read_text().splitlines())>=2,5)
        assert time.monotonic()-before<4 and service.poll() is None, (d/'service.log').read_text()
        wait_for(lambda:(d/'menus').read_text().endswith('HH'))
        count=len((d/'starts').read_text().splitlines())
        (d/'freeze').touch()
        wait_for(lambda:'renderer-stalled' in (d/'service.log').read_text(),5)
        (d/'freeze').unlink()
        wait_for(lambda:len((d/'starts').read_text().splitlines())>count,7)
        assert service.poll() is None
        state[0]=0; wait_for(lambda:'phone-disconnected' in (d/'service.log').read_text())
        stopped.set(); thread.join(); client.close(); client=None
        # Malformed control must not activate a session.
        time.sleep(.4); client=connect(); client.sendall(b'CPMAP3 evil 1 0\n'); time.sleep(.4)
        assert service.poll() is None
    finally:
        stopped.set()
        if client:client.close()
        service.terminate()
        try: service.wait(timeout=6)
        except subprocess.TimeoutExpired:service.kill(); service.wait()
        log.close()
    assert service.returncode==0
print('Service IPC: CRC, occupied ID, persistent controller across SIGKILL, fast restart, view messages, disconnect and malformed state passed')
