"""Real IPv6 TCP/event/UDP timing sockets, synthetic retained SAP, no HU."""
from pathlib import Path
import atexit
import plistlib
import socket
import subprocess
import sys

driver,helper=map(lambda p:str(Path(p).resolve()),sys.argv[1:])
processes=[]
def cleanup():
    for p in processes:
        if p.poll() is None:
            p.kill()
        p.communicate()
atexit.register(cleanup)
def start():
    p=subprocess.Popen([driver,helper],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    processes.append(p)
    port=int(p.stdout.readline());c=socket.create_connection(('::1',port),timeout=3)
    return p,c,port
def receive(c, status=200):
    data=b''
    while b'\r\n\r\n' not in data:
        part=c.recv(1);assert part,'unexpected EOF';data+=part
    head,body=data.split(b'\r\n\r\n',1)
    headers=dict(line.split(b':',1) for line in head.split(b'\r\n')[1:])
    n=int(headers[b'Content-Length'])
    while len(body)<n:
        more=c.recv(n-len(body));assert more,'unexpected EOF';body+=more
    assert head.split(b'\r\n', 1)[0].split()[1] == str(status).encode(),head
    return headers,body
def info(c, seq=7, method='GET', path='/info'):
    # Captured stock request shape: GET may carry altScreenURLs, before/after SAP.
    body = plistlib.dumps({'altScreenURLs': ['maps:/car/instrumentcluster/map']},
                          fmt=plistlib.FMT_BINARY)
    request = (method.encode() + b' ' + path.encode() + b' RTSP/1.0\r\nCSeq: ' + str(seq).encode() +
               b'\r\nContent-Length: ' + str(len(body)).encode() + b'\r\n\r\n' + body)
    c.sendall(request[:13])
    c.sendall(request[13:])
    h, body = receive(c)
    assert h[b'CSeq'].strip() == str(seq).encode()
    profile = plistlib.loads(body)
    identity = {key: profile[key] for key in (
        'deviceID', 'macAddress', 'name', 'model', 'sourceVersion', 'features')}
    assert identity == {'deviceID': '02:11:22:33:44:55',
                       'macAddress': '02:11:22:33:44:55',
                       'name': 'Wired host fixture', 'model': 'AUDI 7369',
                       'sourceVersion': '950.7.1', 'features': 0x144440b80}, profile
    assert len(profile['displays']) == 2
    cluster = profile['displays'][1]
    assert cluster['type'] == 111 and cluster['uuid'] == '5d91c446-7028-4ab8-a12b-9d9b771c0111'
    assert (cluster['widthPixels'], cluster['heightPixels']) == (1440, 455)
    assert cluster['initialURL'] == 'maps:/car/instrumentcluster/map'
    assert len(cluster['viewAreas']) == 3
    display = profile['displays'][0]
    assert display['type'] == 110 and display['widthPixels'] == 1024
    assert display['heightPixels'] == 480 and display['widthPhysical'] == 188
    assert display['heightPhysical'] == 88
    assert [hid['name'] for hid in profile['hidDevices']] == ['Eso_Playback', 'Eso_Knob']
    assert profile['hidDevices'][0]['displayUUID'] == display['uuid']
    assert [r['resourceID'] for r in profile['modes']['resources']] == [1, 2]
    assert len(profile['oemIcon']) == 19255
    assert profile['manufacturer'] == 'HARMAN'
    assert profile['audioLatencies'] == [
        {'type': 100, 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
        {'type': 100, 'audioType': 'default', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
        {'type': 100, 'audioType': 'media', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
        {'type': 100, 'audioType': 'telephony', 'inputLatencyMicros': 85000, 'outputLatencyMicros': 80000},
        {'type': 100, 'audioType': 'speechRecognition', 'inputLatencyMicros': 85000, 'outputLatencyMicros': 80000},
        {'type': 100, 'audioType': 'alert', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
        {'type': 101, 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
        {'type': 101, 'audioType': 'default', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000}]
    # Wired advertises type 103 for the profile capture; SETUP refuses it.
    assert 'bluetoothIDs' not in profile and profile['mainBufferedInfo'] == {}
    assert profile['audioFormats'][-1] == {'type': 103, 'audioType': 'media',
        'audioOutputFormats': 0x400000, 'audioOutputFormatsExtended': [23]}

def parameters(c):
    sequence = 500
    def request(method, body=b'', media=None, status=200, path='/session'):
        nonlocal sequence
        sequence += 1
        header = f'{method} {path} RTSP/1.0\r\nCSeq: {sequence}\r\nContent-Length: {len(body)}\r\n'
        if media:
            header += f'Content-Type: {media}\r\n'
        wire = header.encode() + b'\r\n' + body
        for at in range(0, len(wire), 11):
            c.sendall(wire[at:at + 11])
        h, result = receive(c, status)
        assert h[b'CSeq'].strip() == str(sequence).encode()
        return h, result
    h, body = request('OPTIONS')
    assert not body
    assert set(h[b'Public'].strip().decode().split(', ')) == {
        'GET', 'POST', 'OPTIONS', 'SETUP', 'RECORD', 'TEARDOWN', 'GET_PARAMETER', 'SET_PARAMETER'}
    assert request('GET_PARAMETER')[1] == b''
    h, body = request('GET_PARAMETER', b'name\r\n', 'Text/Parameters; charset=utf-8')
    assert h[b'Content-Type'].strip() == b'text/parameters'
    assert body == b'name: Wired host fixture\r\n'
    request('GET_PARAMETER', b'name\r\nvolume\r\n', 'text/parameters', 451)
    request('GET_PARAMETER', b'\r\n', 'text/parameters', 400)
    request('GET_PARAMETER', b'name\0\r\n', 'text/parameters', 400)
    request('GET_PARAMETER', b'name\r\n', 'application/octet-stream', 415)
    assert request('SET_PARAMETER')[1] == b''
    request('SET_PARAMETER', b'volume: NEVER_LOG_TEXT_VALUE\r\n', 'text/parameters', 451)
    for prop, value in (('volume', -6.5), ('timelineOffset', 12), ('futureProperty', {'status': 2})):
        payload = plistlib.dumps({'property': prop, 'qualifier': {'secret': 'NEVER_LOG_QUALIFIER'},
                                 'value': value}, fmt=plistlib.FMT_BINARY)
        request('SET_PARAMETER', payload, 'application/x-apple-binary-plist', 451)
    for payload in (b'invalid', plistlib.dumps([], fmt=plistlib.FMT_BINARY),
                    plistlib.dumps({'value': 1}, fmt=plistlib.FMT_BINARY)):
        request('SET_PARAMETER', payload, 'application/x-apple-binary-plist', 400)
    duplicate = plistlib.dumps({'property': 'volume', 'value': 1, 'zzzzzzzz': 2}, fmt=plistlib.FMT_BINARY)
    assert b'zzzzzzzz' in duplicate
    request('SET_PARAMETER', duplicate.replace(b'zzzzzzzz', b'property'), 'application/x-apple-binary-plist', 400)
    request('SET_PARAMETER', b'<plist><dict/></plist>', 'text/x-apple-plist+xml', 415)
    payload = plistlib.dumps({'params': {'audioFormat': 32768, 'opaque': b'NEVER_LOG_BYTES',
                              'ekey': b'NEVER_LOG_KEY', 'text': 'NEVER_LOG_STRING'}}, fmt=plistlib.FMT_BINARY)
    request('POST', payload, 'application/x-apple-binary-plist', path='/session/DIAG-INFO')
    request('POST', b'unparsed-NEVER_LOG_RAW', 'application/octet-stream', path='/diag-info')
    wide = {f'field{index}': index for index in range(60)}
    request('POST', plistlib.dumps(wide, fmt=plistlib.FMT_BINARY),
            'application/x-apple-binary-plist', path='/diag-info')
    cyclic = []
    cyclic.append(cyclic)
    request('POST', plistlib.dumps({'cycle': cyclic}, fmt=plistlib.FMT_BINARY),
            'application/x-apple-binary-plist', path='/diag-info')

def auth(c):
    request=b'POST /auth-setup RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 33\r\n\r\n'+b'\x01'+b'\0'*32
    for part in (request[:15],request[15:]):c.sendall(part)
    h,b=receive(c);assert b==b'R'*40 and h[b'CSeq'].strip()==b'1'
def finish(p,expected_decrypts,expected_create=1):
    _,err=p.communicate(timeout=4);assert p.returncode==0,err.decode(errors='replace')
    assert err.count(b'fake_sap=create')==expected_create,err
    assert err.count(b'fake_sap=delete')==expected_create,err
    assert err.count(b'fake_sap=decrypt')==expected_decrypts,err
    return err
# Current socket owner survives an extra connection. Real resources in SETUP.
p,c,port=start()
try:
    extra=socket.create_connection(('::1',port),timeout=3)
    try:
        assert extra.recv(1)==b''
    finally:
        extra.close()
except ConnectionResetError:
    pass  # Refusal can race the TCP handshake on macOS.
info(c)
info(c, 70, 'POST', '/session/INFO')
parameters(c)
# Shared admission table (WLAN): session requests before authentication are
# refused with 403 and the control session stays.
c.sendall(b'RECORD /session RTSP/1.0\r\nCSeq: 72\r\nContent-Length: 0\r\n\r\n')
receive(c, 403)
auth(c)
info(c, 8)
# After auth-setup and before the session SETUP: RECORD is refused with 455;
# /command is admitted (an unknown command is acknowledged).
c.sendall(b'RECORD /session RTSP/1.0\r\nCSeq: 73\r\nContent-Length: 0\r\n\r\n')
receive(c, 455)
body = plistlib.dumps({'type': 'futureCommand'}, fmt=plistlib.FMT_BINARY)
c.sendall(b'POST /command RTSP/1.0\r\nCSeq: 74\r\nContent-Length: ' +
          str(len(body)).encode() + b'\r\n\r\n' + body)
receive(c, 200)
u=socket.socket(socket.AF_INET6,socket.SOCK_DGRAM);u.bind(('::1',0));u.settimeout(3)
body=plistlib.dumps({'et':16,'ekey':bytes(range(16)),'eiv':b'3'*16,'timingPort':u.getsockname()[1]},fmt=plistlib.FMT_BINARY)
c.sendall(b'SETUP /session RTSP/1.0\r\nCSeq: 2\r\nContent-Length: '+str(len(body)).encode()+b'\r\n\r\n'+body)
h,b=receive(c);reply=plistlib.loads(b);assert h[b'CSeq'].strip()==b'2'
assert set(reply)=={'eventPort','timingPort','enabledFeatures'} and reply['enabledFeatures']==[]
assert 0<reply['eventPort']<=65535 and 0<reply['timingPort']<=65535
event=socket.create_connection(('::1',reply['eventPort']),timeout=3)
# The receiver is the NTP client toward the phone's SETUP timingPort
# (2026-12-03 USB capture: the phone never queried ours). Answer its requests
# with a peer clock 100 s ahead; replies to our own request below still work.
def timing_packet(expect):
    while True:
        packet,source=u.recvfrom(33)
        assert len(packet)==32 and packet[0]==0x80 and packet[2:4]==bytes.fromhex('0007')
        assert source[1]==reply['timingPort']
        if packet[1]==expect:
            return packet
        assert packet[1]==0xd2 and packet[24:32]!=b'\0'*8
ntp_offset=100<<32
for _ in range(3):
    ask=timing_packet(0xd2)
    assert ask[8:24]==b'\0'*16 and ask[24:32]!=b'\0'*8
    peer_time=(int.from_bytes(ask[24:32],'big')+ntp_offset).to_bytes(8,'big')
    u.sendto(bytes.fromhex('80d30007')+b'\0'*4+ask[24:32]+peer_time+peer_time,
             ('::1',reply['timingPort']))
# Independent literal AirPlay timing frame; originate must echo request transmit.
request=bytes.fromhex('80d2000700000000000000000000000000000000000000001112131415161718')
u.sendto(request,('::1',reply['timingPort']));response=timing_packet(0xd3)
assert response[8:16]==request[24:32] and response[16:24]!=b'\0'*8 and response[24:32]!=b'\0'*8
info(c, 3)
info(c, 4)
info(c, 71, 'POST')
parameters(c)
c.sendall(b'RECORD /session RTSP/1.0\r\nCSeq: 5\r\nContent-Length: 0\r\n\r\n')
h, b = receive(c); assert not b and h[b'CSeq'].strip() == b'5'
# Captured wired command: validate before calling the native adapter.
for command_name in ('disableBluetooth', 'disable-bluetooth'):
    for params, status in (({'deviceID': '02:11:22:33:44:55'}, 200),
                           ({'deviceID': '02:11:22:33:44:66'}, 200),
                           ({}, 200), ({'deviceID': 'xx:11:22:33:44:55'}, 200),
                           ({'deviceID': '02:11:22:33:44:5'}, 200),
                           ({'deviceID': '00:00:00:00:00:00'}, 200)):
        body = plistlib.dumps({'type': command_name, 'params': params}, fmt=plistlib.FMT_BINARY)
        c.sendall(b'POST /command RTSP/1.0\r\nCSeq: 81\r\nContent-Length: ' +
                  str(len(body)).encode() + b'\r\n\r\n' + body)
        receive(c, status)
body = plistlib.dumps({'type': 'disableBluetooth', 'params': {'deviceID': '02:11:22:33:44:55'}},
                      fmt=plistlib.FMT_BINARY)
event.sendall(b'POST /command RTSP/1.0\r\nCSeq: 82\r\nContent-Length: ' +
              str(len(body)).encode() + b'\r\n\r\n' + body)
receive(event, 200)
# As on WLAN, the event channel acknowledges requests other than /command.
event.sendall(b'GET_PARAMETER /session RTSP/1.0\r\nCSeq: 84\r\nContent-Length: 0\r\n\r\n')
receive(event, 200)
c.sendall(b'TEARDOWN /session RTSP/1.0\r\nCSeq: 6\r\nContent-Length: 0\r\n\r\n')
h, b = receive(c); assert not b and h[b'CSeq'].strip() == b'6'
assert c.recv(1) == b''
err=finish(p,1);assert b'initial_setup_queued media_ready=0' in err and b'request_order' not in err
for secret in (b'NEVER_LOG_TEXT_VALUE', b'NEVER_LOG_QUALIFIER', b'NEVER_LOG_BYTES',
               b'NEVER_LOG_KEY', b'NEVER_LOG_STRING', b'NEVER_LOG_RAW'):
    assert secret not in err
assert err.count(b'wired_fixture=bluetooth_handoff') == 3
assert b'02:11:22:33:44:55' not in err
assert b'session_property name=volume result=unsupported effect=none' in err
assert b'wired_plist source=diag_info' in err
assert b'field=audioFormat kind=1 size=2 value=32768' in err
assert b'field=ekey kind=4 size=13 redacted=1' in err
assert b'wired_plist source=diag_info truncated=1 node_limit=32' in err

c.close();event.close();u.close()
# EOF before auth and USB revocation while the SAP context is retained.
p,c,_=start();c.close();finish(p,0,0)
p,c,_=start();auth(c);p.stdin.write(b'U');p.stdin.flush();assert c.recv(1)==b''
assert b'usb_owner' in finish(p,0);c.close()
# Existing listener is never stolen.
occupied=socket.socket(socket.AF_INET6,socket.SOCK_STREAM);occupied.bind(('::1',0));occupied.listen(1)
r=subprocess.run([driver,helper,str(occupied.getsockname()[1])],input=b'',capture_output=True,timeout=4)
assert r.returncode==2 and b'stage=listen' in r.stderr and not r.stdout
occupied.close()

# Malformed GET bodies are rejected before spawning SAP; no body coercion or
# accidental authorization. Each failure must also close the owning socket.
for body in (b'not-a-plist', plistlib.dumps([], fmt=plistlib.FMT_BINARY),
             plistlib.dumps(True, fmt=plistlib.FMT_BINARY)):
    p, c, port = start()
    c.sendall(b'GET /info RTSP/1.0\r\nContent-Length: ' + str(len(body)).encode() +
              b'\r\n\r\n' + body)
    assert c.recv(1) == b''
    c.close()
    err = finish(p, 0, 0)
    assert b'stage=info_request' in err
print('Wired server: IPv6 sockets, GET plist bodies/rejections, SAP ordering, timing, owner/EOF cleanup and port conflict passed')
