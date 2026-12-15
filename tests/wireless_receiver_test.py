"""Real loopback HTTP/encrypted control/event/type130 against native receiver.
Uses independent Python/cryptography controller; no car or real phone data.
"""
import hashlib
import os
from pathlib import Path
import plistlib
import re
import signal
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
# Mirrors the C harness FIXTURE_HMI_CONFIG_ENV: HMI configuration revision file.
HMI_CONFIG_ENV = 'WCP_TEST_HMI_CONFIG_FILE'
from cryptography.hazmat.primitives.asymmetric import ed25519,x25519,rsa,padding
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes,serialization
from cryptography.hazmat.primitives.ciphers import Cipher,algorithms,modes
ROOT=Path(__file__).resolve().parents[1]
N=int(''.join(re.findall(r'"([A-F0-9]+)"',(ROOT/'src/carplay_manager/airplay/pairing/pair_srp_group.h').read_text())),16)
H=lambda *p:hashlib.sha512(b''.join(p)).digest()
pad=lambda x:x.to_bytes(384,'big')
raw=lambda x:x.to_bytes(max(1,(x.bit_length()+7)//8),'big')
num=lambda b:int.from_bytes(b,'big')
derive=lambda k,s,i:HKDF(algorithm=hashes.SHA512(),length=32,salt=s.encode(),info=i.encode()).derive(k)
nonce=lambda x:bytes(4)+(x.encode() if isinstance(x,str) else x.to_bytes(8,'little'))

def audio_integration(c, shared, log, fixed, base=41, mdns_break=None):
    def setup(streams, status=200):
        body = c.request('SETUP', 'rtsp://receiver', plistlib.dumps({'streams': streams}, fmt=plistlib.FMT_BINARY), status)
        return plistlib.loads(body) if status == 200 else None
    def close(types):
        c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps({'streams': [{'type': t} for t in types]}, fmt=plistlib.FMT_BINARY))
    streams = [{'type': 100, 'audioType': 'telephony', 'audioFormat': 16, 'streamConnectionID': base},
               {'type': 101, 'audioType': 'default', 'audioFormat': 32768, 'streamConnectionID': base+1}]
    setup([dict(streams[0], streamConnectionID=2**64-1)], 400)  # type130 key epoch
    setup([dict(streams[0], audioFormat=0x800000)], 461)
    setup([dict(streams[0], dataPort=1234)], 461)
    assert [x['type'] for x in setup([dict(streams[0], streamConnectionID=base+100), {'type':130}])['streams']] == [100]
    close([100])
    assert [x['type'] for x in setup([dict(streams[0], streamConnectionID=base+101), dict(streams[1], streamConnectionID=base+101)])['streams']] == [100]
    close([100])
    assert c.request('POST', '/feedback') == b''
    response = setup(streams)['streams']
    expected_metadata = [{'type': 100, 'sampleRate': 16000}, {'type': 101, 'sampleRate': 48000}]
    assert plistlib.loads(c.request('POST', '/feedback')) == {'streams': expected_metadata}
    c.request('GET', '/feedback', status=404)
    assert {x['type'] for x in response} == {100, 101}
    assert len({x[k] for x in response for k in ('dataPort', 'controlPort')}) == 4
    if fixed:
        assert [(x['dataPort'], x['controlPort']) for x in response] == [(42106, 42107), (42108, 42109)]
    setup([streams[0]], 400)  # Exposed key-epoch identity cannot be reused.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        for stream, answer in zip(streams, response):
            # Literal wire structure independent of the C encoder/constants.
            header = bytes.fromhex('806400000000000000000007')
            tail = bytes(8)
            pcm = bytes.fromhex('01020304') * (80 if stream['type'] == 100 else 480)
            key = derive(shared, 'DataStream-Salt' + str(stream['streamConnectionID']), 'DataStream-Output-Encryption-Key')
            wire = header + ChaCha20Poly1305(key).encrypt(bytes(12), pcm, header[4:12]) + tail
            udp.sendto(wire[:-9] + bytes([wire[-9] ^ 1]) + wire[-8:], ('127.0.0.1', answer['dataPort']))
            udp.sendto(wire, ('127.0.0.1', answer['dataPort']))
            udp.sendto(wire, ('127.0.0.1', answer['dataPort']))
            udp.sendto(b'control fixture', ('127.0.0.1', answer['controlPort']))
        time.sleep(.08)
    feedback = plistlib.loads(c.request('POST', '/feedback'))['streams']
    assert [x['type'] for x in feedback] == [100, 101], feedback
    for stream, entry, rate in zip(streams, feedback, (16000, 48000)):
        assert set(entry) == {'type', 'sampleRate', 'streamConnectionID', 'timestamp', 'timestampRawNs', 'sampleTime'}, entry
        assert entry['streamConnectionID'] == stream['streamConnectionID'], entry
        assert entry['sampleRate'] == rate and 0 <= entry['sampleTime'] < rate * 5, entry
        assert entry['timestampRawNs'] > 0 and 2**63 <= entry['timestamp'] < 2**64, entry
    if mdns_break:
        before = log.read_text().count('mdns_advertising=started')
        assert before >= 1, log.read_text()  # Fresh HMI gates reopen advertisement on reconnect.
        mdns_break.write_text('inject DNS-SD IPC loss\n')
        deadline = time.monotonic() + 6
        while log.read_text().count('mdns_advertising=started') == before:
            current = plistlib.loads(c.request('POST', '/feedback'))['streams']
            assert [x['streamConnectionID'] for x in current] == [x['streamConnectionID'] for x in streams]
            assert time.monotonic() < deadline, log.read_text()
            time.sleep(.02)
        assert 'mdns_registration=retry error=-65563' in log.read_text()
        # Same encrypted control connection and same audio stream identities.
        assert plistlib.loads(c.request('GET', '/info'))['deviceID'] == '02:00:00:00:00:01'
    close([100])
    remaining = plistlib.loads(c.request('POST', '/feedback'))['streams']
    assert len(remaining) == 1 and remaining[0]['type'] == 101, remaining
    c.request('GET', '/info')
    setup([streams[0]], 400)  # teardown cannot permit nonce restart
    replacement_id = 2**63 + base
    replacement = dict(streams[0], streamConnectionID=replacement_id)
    replacement_answer = setup([replacement])['streams'][0]
    assert replacement_answer['streamConnectionID'] == replacement_id
    assert plistlib.loads(c.request('POST', '/feedback'))['streams'][0] == expected_metadata[0]
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        header = bytes.fromhex('80640000fffffff000000007')
        pcm = bytes.fromhex('01020304') * 80
        key = derive(shared, 'DataStream-Salt' + str(replacement_id), 'DataStream-Output-Encryption-Key')
        wire = header + ChaCha20Poly1305(key).encrypt(bytes(12), pcm, header[4:12]) + bytes(8)
        udp.sendto(wire, ('127.0.0.1', replacement_answer['dataPort']))
        time.sleep(.08)
    replacement_feedback = plistlib.loads(c.request('POST', '/feedback'))['streams'][0]
    assert replacement_feedback['streamConnectionID'] == replacement_id, replacement_feedback
    assert (replacement_feedback['sampleTime'] - 0xfffffff0) % 2**32 < 16000 * 5, replacement_feedback
    close([100, 101])
    assert c.request('POST', '/feedback') == b''
    # Protocol replies can precede the async log writer. Keep the diagnostic
    # assertions, but await the complete records rather than assuming disk IO
    # has finished on the receiver's network thread.
    patterns = [
        r'audio_state lane=\d+ type=' + str(t) + r' .*authenticated_packets=1 authenticated_bytes=' + str(n)
        + r' pcm_delivered=1 pcm_discarded_bytes=' + str(n) + r' auth_failures=1 replays=1'
        for t, n in ((100, 320), (101, 1920))
    ]
    deadline = time.monotonic() + 2
    text = log.read_text()
    while not all(re.search(pattern, text) for pattern in patterns) and time.monotonic() < deadline:
        time.sleep(.01)
        text = log.read_text()
    for pattern in patterns:
        assert re.search(pattern, text), text


def tlv(fields):
    out=b''
    for t,b in fields:
        for at in range(0,max(1,len(b)),255):
            c=b[at:at+255];out+=bytes([t,len(c)])+c
    return out

def untlv(b):
    out={};i=0
    while i<len(b):
        t,n=b[i:i+2];assert i+n+2<=len(b);out[t]=out.get(t,b'')+b[i+2:i+2+n];i+=n+2
    return out

class Client:
    def __init__(self,port):
        deadline=time.monotonic()+5
        while True:
            self.sock=socket.create_connection(('127.0.0.1',port),timeout=5)
            readable,_,_=select.select([self.sock],[],[],.03)
            if not readable or self.sock.recv(1,socket.MSG_PEEK):break
            self.sock.close()
            assert time.monotonic()<deadline,'service gate did not reopen'
            time.sleep(.02)
        self.buf=b'';self.seq=0;self.keys=None;self.rx=self.tx=0
    def exactly(self,n):
        b=b''
        while len(b)<n:
            p=self.sock.recv(n-len(b));assert p,'unexpected EOF';b+=p
        return b
    def send(self,b):
        if self.keys:
            wire=b''
            for at in range(0,len(b),997):
                part=b[at:at+997];head=len(part).to_bytes(2,'little');wire+=head+ChaCha20Poly1305(self.keys[1]).encrypt(nonce(self.tx),part,head);self.tx+=1
        else:wire=b
        # Exercise splits across headers/TLVs/cipher tags.
        for at in range(0,len(wire),37):self.sock.sendall(wire[at:at+37])
    def wire(self):
        while b'\r\n\r\n' not in self.buf:self.more()
        head,rest=self.buf.split(b'\r\n\r\n',1);length=int(re.search(br'Content-Length: (\d+)',head,re.I)[1]);need=len(head)+4+length
        while len(self.buf)<need:self.more()
        body=self.buf[len(head)+4:need];self.buf=self.buf[need:];return head,body
    def read(self):
        while True:
            head,body=self.wire()
            if not head.startswith(b'POST /command '):
                return int(head.split()[1]),body
            # Main refresh may interleave with a phone request on the duplex
            # event channel. Accept only the independently expected main UUID.
            command=plistlib.loads(body)
            assert command == {'type':'forceKeyFrame','params':{
                'uuid':self.main_refresh_uuid}},command
            self.main_refresh_count=getattr(self,'main_refresh_count',0)+1
            assert self.main_refresh_count<=4
            seq=re.search(br'CSeq: (\d+)',head,re.I)[1]
            self.send(b'RTSP/1.0 200 OK\r\nCSeq: '+seq+b'\r\nContent-Length: 0\r\n\r\n')
    def iap_event(self):
        head,body=self.wire();assert head.startswith(b'POST /command ')
        obj=plistlib.loads(body);assert obj['type']=='iAPSendMessage'
        seq=re.search(br'CSeq: (\d+)',head,re.I)[1]
        cseq=b'' if '--iap-no-cseq' in sys.argv else b'CSeq: '+seq+b'\r\n'
        if '--iap-no-response' not in sys.argv:
            self.send(b'RTSP/1.0 200 OK\r\n'+cseq+b'Content-Length: 0\r\n\r\n')
        elif '--iap-late-response' in sys.argv:
            # The previous command's late failure must not finish/fail the next
            # send. Also inject an unnumbered reply: it has no safe owner.
            previous=getattr(self,'iap_previous_seq',None)
            if previous is not None:
                self.send(b'RTSP/1.0 500 Late\r\nCSeq: '+previous+b'\r\nContent-Length: 0\r\n\r\n')
                self.send(b'RTSP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n')
            self.iap_previous_seq=seq
        return obj['params']['data']
    def more(self):
        if self.keys:
            h=self.exactly(2);n=int.from_bytes(h,'little');ct=self.exactly(n+16)
            self.buf+=ChaCha20Poly1305(self.keys[0]).decrypt(nonce(self.rx),ct,h);self.rx+=1
        else:
            p=self.sock.recv(65536);assert p,'unexpected EOF';self.buf+=p
    def request(self,method,path,body=b'',status=200):
        self.seq+=1
        self.send(f'{method} {path} RTSP/1.0\r\nCSeq: {self.seq}\r\nContent-Length: {len(body)}\r\n\r\n'.encode()+body)
        code,b=self.read();assert code==status,(code,b);return b
    def close(self):self.sock.close()

controller=ed25519.Ed25519PrivateKey.from_private_bytes(bytes(range(64,96)))
cpk=controller.public_key().public_bytes_raw();cid=b'independent-controller';aid=b'12345678-1234-1234-1234-123456789abc'
seed=bytes(range(32));apk=ed25519.Ed25519PrivateKey.from_private_bytes(seed).public_key().public_bytes_raw()

def pair_setup(c, peer_key=controller, peer_id=cid, status=200):
    peer_pk=peer_key.public_key().public_bytes_raw()
    m2=untlv(c.request('POST','/pair-setup',tlv([(6,b'\1'),(0,b'\0')])))
    salt=m2[2];B=num(m2[3]);a=num(H(b'client'));A=pow(5,a,N);x=num(H(salt,H(b'Pair-Setup:3939')))
    k=num(H(pad(N),pad(5)));u=num(H(pad(A),pad(B)));K=H(raw(pow((B-k*pow(5,x,N))%N,a+u*x,N)))
    proof=H(bytes(x^y for x,y in zip(H(pad(N)),H(raw(5)))),H(b'Pair-Setup'),salt,pad(A),pad(B),K)
    m4=untlv(c.request('POST','/pair-setup',tlv([(6,b'\3'),(3,pad(A)),(4,proof)])))
    assert m4[4]==H(pad(A),proof,K)
    enc=derive(K,'Pair-Setup-Encrypt-Salt','Pair-Setup-Encrypt-Info')
    sign=derive(K,'Pair-Setup-Controller-Sign-Salt','Pair-Setup-Controller-Sign-Info')
    sub=tlv([(1,peer_id),(3,peer_pk),(10,peer_key.sign(sign+peer_id+peer_pk))])
    reply=c.request('POST','/pair-setup',tlv([(6,b'\5'),(5,ChaCha20Poly1305(enc).encrypt(nonce('PS-Msg05'),sub,None))]),status)
    if status!=200:return
    m6=untlv(reply)
    data=untlv(ChaCha20Poly1305(enc).decrypt(nonce('PS-Msg06'),m6[5],None))
    assert data[1]==aid and data[3]==apk
    sign=derive(K,'Pair-Setup-Accessory-Sign-Salt','Pair-Setup-Accessory-Sign-Info')
    ed25519.Ed25519PublicKey.from_public_bytes(apk).verify(data[10],sign+aid+apk)

def pair_verify(c):
    secret=x25519.X25519PrivateKey.generate();pub=secret.public_key().public_bytes_raw()
    m2=untlv(c.request('POST','/pair-verify',tlv([(6,b'\1'),(3,pub)])))
    shared=secret.exchange(x25519.X25519PublicKey.from_public_bytes(m2[3]));enc=derive(shared,'Pair-Verify-Encrypt-Salt','Pair-Verify-Encrypt-Info')
    sub=untlv(ChaCha20Poly1305(enc).decrypt(nonce('PV-Msg02'),m2[5],None));assert sub[1]==aid
    ed25519.Ed25519PublicKey.from_public_bytes(apk).verify(sub[10],m2[3]+aid+pub)
    sealed=ChaCha20Poly1305(enc).encrypt(nonce('PV-Msg03'),tlv([(1,cid),(10,controller.sign(pub+cid+m2[3]))]),None)
    m4=untlv(c.request('POST','/pair-verify',tlv([(6,b'\3'),(5,sealed)])));assert m4[6]==b'\4'
    c.keys=(derive(shared,'Control-Salt','Control-Read-Encryption-Key'),derive(shared,'Control-Salt','Control-Write-Encryption-Key'))
    return shared

def verify_session_end(process, log):
    # Managed host: a whole TEARDOWN ends the session and the receiver run.
    assert process.wait(timeout=10) == 0, log.read_text()
    deadline = time.monotonic() + 2
    while 'receiver_host event=ended' not in log.read_text() and time.monotonic() < deadline:
        time.sleep(.01)
    assert 'receiver_host event=ended' in log.read_text(), log.read_text()

LISTENING_PORT = re.compile(r'receiver_host listening port=(\d+)')

def wait_port(process, log, timeout=10):
    # The managed host receives the bound port; the CLI logs it for tests.
    deadline = time.monotonic() + timeout
    while process.poll() is None and time.monotonic() < deadline:
        match = LISTENING_PORT.search(log.read_text())
        if match:
            return int(match.group(1))
        time.sleep(.02)
    match = LISTENING_PORT.search(log.read_text())
    assert match, log.read_text()
    return int(match.group(1))

def wait_log(log, needle, timeout=2):
    deadline = time.monotonic() + timeout
    text = log.read_text()
    while needle not in text and time.monotonic() < deadline:
        time.sleep(.01)
        text = log.read_text()
    assert needle in text, text
    return text

def network_mfi(c):
    sk=x25519.X25519PrivateKey.generate();pub=sk.public_key().public_bytes_raw()
    body=c.request('POST','/auth-setup',b'\1'+pub)
    accessory=body[:32];n=int.from_bytes(body[32:36],'big');cert=body[36:36+n]
    sig_n=int.from_bytes(body[36+n:40+n],'big');sealed=body[40+n:];assert len(sealed)==sig_n
    shared=sk.exchange(x25519.X25519PublicKey.from_public_bytes(accessory))
    key=hashlib.sha1(b'AES-KEY'+shared).digest()[:16];iv=hashlib.sha1(b'AES-IV'+shared).digest()[:16]
    decrypt=Cipher(algorithms.AES(key),modes.CTR(iv)).decryptor();signature=decrypt.update(sealed)+decrypt.finalize()
    serialization.load_der_public_key(cert).verify(signature,accessory+pub,padding.PKCS1v15(),hashes.SHA1())

def network_video_settings(c, shared, setup, fixed):
    # Independent peer implementation of the DiPlay settings exchange.
    stream = {'type': 130, 'clientTypeUUID': 'BB493F61-A6B8-4769-8D74-80C23A9F71C4',
              'clientUUID': '01234567-89AB-CDEF-0123-456789ABCDEF',
              'channelID': 'CarPlayVideo Settings App', 'wantsDedicatedSocket': True,
              'seed': 1000, 'streamConnectionID': 1001}
    setup([dict(stream, seed=True)], 400)
    setup([dict(stream, seed=2**64-1)], 400)  # Cannot restart the iAP key epoch.
    reply = setup([stream])['streams'][0]
    assert reply == {'type': 130, 'streamID': 2, 'dataPort': reply['dataPort'],
                     'streamConnectionID': 1001}, reply
    if fixed: assert reply['dataPort'] == 42113
    setup([dict(stream, seed=1002)], 455)
    with socket.create_connection(('127.0.0.1', reply['dataPort']), timeout=5) as channel:
        write = derive(shared, 'DataStream-Salt1000', 'DataStream-Output-Encryption-Key')
        read = derive(shared, 'DataStream-Salt1000', 'DataStream-Input-Encryption-Key')
        counter = 0
        def sync(seq, response_counter):
            nonlocal counter
            body = b'PRIVATE-VIDEO-SETTINGS-BODY'
            packet = ((32+len(body)).to_bytes(4, 'big') + b'sync' + bytes(8) +
                      bytes.fromhex('11223344') + seq + bytes(4) + body)
            wire = b''
            for part in (packet[:17], packet[17:]):
                aad = len(part).to_bytes(2, 'little')
                wire += aad + ChaCha20Poly1305(write).encrypt(nonce(counter), part, aad)
                counter += 1
            for at in range(0, len(wire), 7): channel.sendall(wire[at:at+7])
            answer = b''
            while len(answer) < 50:
                part = channel.recv(50-len(answer))
                assert part, answer
                answer += part
            assert answer[:2] == b'\x20\x00'
            plain = ChaCha20Poly1305(read).decrypt(nonce(response_counter), answer[2:], answer[:2])
            assert plain == b'\x00\x00\x00\x20rply' + bytes(12) + seq + bytes(4), plain
        sync(bytes.fromhex('fedcba9876543210'), 0)
        # Batch validation must not close settings on a later invalid selector.
        selectors = [{'type':130, 'streamID':2}, {'type':130, 'streamID':9999}]
        c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps({'streams':selectors}, fmt=plistlib.FMT_BINARY), 400)
        sync(bytes.fromhex('0123456789abcdef'), 1)
        c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps({'streams':[{'type':130, 'streamID':2}]}, fmt=plistlib.FMT_BINARY))
        assert channel.recv(1) == b''
    # Closed stream ID is idempotent and its exposed key cannot restart.
    c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps({'streams':[{'type':130, 'streamID':2}]}, fmt=plistlib.FMT_BINARY))
    setup([stream], 400)
    reply = setup([dict(stream, seed=1002)])['streams'][0]
    with socket.create_connection(('127.0.0.1', reply['dataPort']), timeout=5) as channel:
        channel.sendall(b'\x20\x00' + bytes(48))  # Authentication failure is isolated.
        assert channel.recv(1) == b''
    c.request('OPTIONS', '*')
    print('Video settings: dedicated socket, encrypted sync/rply, selective teardown and iAP isolation PASS')

def network_application(c,event,data,shared,seed_number,identity,private,attempt):
    key=derive(shared,'DataStream-Salt'+str(seed_number),'DataStream-Output-Encryption-Key')
    counter=0;phone_seq=254;accessory_seq=99
    def send_payload(payload):
        nonlocal counter
        package=bytearray(32+len(payload));package[:4]=struct.pack('>I',len(package));package[16:20]=b'comm';package[32:]=payload
        head=len(package).to_bytes(2,'little');record=head+ChaCha20Poly1305(key).encrypt(nonce(counter),bytes(package),head);counter+=1
        for offset in range(0,len(record),13):data.sendall(record[offset:offset+13])
    def packet(ctl,payload=b'',session=0,advance=False):
        nonlocal phone_seq
        if advance:phone_seq=(phone_seq+1)&255
        size=10+len(payload) if payload else 9
        out=bytearray(b'\xff\x5a'+size.to_bytes(2,'big')+bytes([ctl,phone_seq,accessory_seq,session,0])+payload)
        out[8]=(-sum(out[:8]))&255
        if payload:out.append((-sum(payload))&255)
        return bytes(out)
    marker=bytes.fromhex('ff550200ee10');assert event.iap_event()==marker;send_payload(marker)
    syn=event.iap_event();assert syn[4]==0x80 and syn[19:22]==bytes([10,0,2])
    # Small peer packet size forces independent certificate/identity fragmentation.
    peer_retx=attempt%2
    sync=bytes([1,1,0,64,0,0,0,0,peer_retx,peer_retx,10,0,1 if attempt==2 else 2])
    send_payload(packet(0xc0,sync));assert len(event.iap_event())==9
    pending=b''
    def recv_csm(expected):
        nonlocal accessory_seq,pending
        while True:
            if len(pending)>=6 and len(pending)>=int.from_bytes(pending[2:4],'big'):
                n=int.from_bytes(pending[2:4],'big');m=pending[:n];pending=pending[n:]
                assert int.from_bytes(m[4:6],'big')==expected,(m[:6],expected)
                return m
            wire=event.iap_event()
            assert wire[:2]==b'\xff\x5a' and sum(wire[:9])%256==0
            if len(wire)==9:continue
            assert wire[7]==10 and sum(wire[9:])%256==0
            assert wire[5]==(accessory_seq+1)&255
            accessory_seq=wire[5];pending+=wire[9:-1]
            if peer_retx:send_payload(packet(0x40))
    def request(mid,body=b''):
        m=b'@@'+(len(body)+6).to_bytes(2,'big')+mid.to_bytes(2,'big')+body
        wire=packet(0x40,m,10,True)
        send_payload(wire)
        if mid==0x1d00:send_payload(wire)  # duplicate must not duplicate identification
    def identify():
        request(0x1d00);assert recv_csm(0x1d01)==identity;request(0x1d02)
    def authenticate():
        request(0xaa00);cert=recv_csm(0xaa01)[10:]
        pub=serialization.load_der_public_key(cert)
        challenge=os.urandom(20);request(0xaa02,b'\0\x18\0\0'+challenge)
        signature=recv_csm(0xaa03)[10:]
        pub.verify(signature,challenge,padding.PKCS1v15(),hashes.SHA1())
        assert cert==private.public_key().public_bytes(serialization.Encoding.DER,serialization.PublicFormat.SubjectPublicKeyInfo)
        request(0xaa05)
    command=plistlib.dumps({'type':'disableBluetooth','params':{}},fmt=plistlib.FMT_BINARY)
    c.request('POST','/command',command)  # early handoff cannot release Bluetooth
    if attempt%2:identify();authenticate()
    else:authenticate();identify()
    for mid in (0x5000,0xae00,0x4157,0x4154):recv_csm(mid)
    assert recv_csm(0x5200)==bytes.fromhex('404000185200000600000010000400010004000200040003')
    assert recv_csm(0x4170)==bytes.fromhex('4040005f4170002c0001000400000004000100040002000400030004000400040005000400060004000700040008000400090006000300140005000401001c0006000400000004000100040002000400030004000400040005000600080014')
    # ACK-only event may remain after last peer input. Drain it before client requests.
    event.sock.settimeout(.3)
    try:
        while True:assert len(event.iap_event())==9
    except socket.timeout:pass
    finally:event.sock.settimeout(5)
    if '--iap-no-response' in sys.argv:
        # Survive beyond the old command-response deadline after full writes.
        time.sleep(5.2)
    c.request('POST','/command',command)
    def finish():
        # Same Stop batch as USB; recv_csm retains fragments and sends each
        # negotiated link ACK. Keep sockets alive until the owner confirms end.
        for mid in (0x5002,0xae02,0x4159,0x4156,0x5203,0x4172):
            message = recv_csm(mid)
            assert message == (bytes.fromhex('4040000c5203000600000010') if mid == 0x5203
                               else b'@@\x00\x06' + mid.to_bytes(2, 'big')), message.hex()
        assert not pending
    return finish

def video_fixture(shared, stream_id, cluster=False, counter=0):
    def ue(v):
        word=bin(v+1)[2:]
        return '0'*(len(word)-1)+word
    bits=f'{66:08b}{0:08b}{30:08b}'+ue(0)*4+ue(1)+'0'+ue(63 if not cluster else 89)+ue(29 if not cluster else 28)+'111'+ue(0)*3+ue(0 if not cluster else 4)+'0'+'1'
    bits+='0'*((-len(bits))%8)
    sps=b'\x67'+int(bits,2).to_bytes(len(bits)//8,'big')
    pps=bytes.fromhex('68ce3c80')
    config=bytes([1,66,0,30,255,225])+len(sps).to_bytes(2,'big')+sps+b'\1'+len(pps).to_bytes(2,'big')+pps
    frame=bytes.fromhex('00000003650102000000024103')
    header=struct.pack('<I',len(frame)+16)+bytes(124)
    key=derive(shared,'DataStream-Salt'+str(stream_id),'DataStream-Output-Encryption-Key')
    wire=struct.pack('<I',len(config))+b'\1'+bytes(123)+config+header+ChaCha20Poly1305(key).encrypt(nonce(counter),frame,header)
    expected=b'APV1'+bytes(4)+b'\1'+bytes(3)+struct.pack('<I',len(config))+config+bytes(4)+struct.pack('<I',len(frame))+frame
    if counter:
        wire=wire[128+len(config):]
        expected=expected[16+len(config):]
    return wire,expected

def run(binary):
    with tempfile.TemporaryDirectory() as temp:
        root=Path(temp);token='a'*32
        private=rsa.generate_private_key(public_exponent=65537,key_size=1024)
        (root/'rsa.pem').write_bytes(private.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,serialization.NoEncryption()))
        helper=root/'sap-helper'
        helper.write_text('#!'+sys.executable+'\n'+'''import sys,hashlib
from pathlib import Path
from cryptography.hazmat.primitives import serialization,hashes
from cryptography.hazmat.primitives.asymmetric import x25519,padding
from cryptography.hazmat.primitives.ciphers import Cipher,algorithms,modes
request=bytes.fromhex(sys.argv[1]);assert len(request)==33 and request[0]==1
sk=x25519.X25519PrivateKey.generate();pub=sk.public_key().public_bytes_raw()
shared=sk.exchange(x25519.X25519PublicKey.from_public_bytes(request[1:]))
private=serialization.load_pem_private_key((Path(__file__).parent/'rsa.pem').read_bytes(),None)
cert=private.public_key().public_bytes(serialization.Encoding.DER,serialization.PublicFormat.SubjectPublicKeyInfo)
sig=private.sign(pub+request[1:],padding.PKCS1v15(),hashes.SHA1())
enc=Cipher(algorithms.AES(hashlib.sha1(b'AES-KEY'+shared).digest()[:16]),modes.CTR(hashlib.sha1(b'AES-IV'+shared).digest()[:16])).encryptor()
sig=enc.update(sig)+enc.finalize();body=pub+len(cert).to_bytes(4,'big')+cert+len(sig).to_bytes(4,'big')+sig
sys.stdout.buffer.write(b'SAP1'+bytes(2)+len(body).to_bytes(2,'big')+body)
''');helper.chmod(0o700)
        (root/'identity').write_bytes(b'WCPID1\0\0'+aid+seed);(root/'identity').chmod(0o600)
        handoff = '--handoff' in sys.argv
        handoff_helper = root/'handoff-helper'
        handoff_config = root/'handoff-config'
        handoff_config.write_text('fixture configuration')
        handoff_helper.write_text('#!'+sys.executable+'\n'+"""import sys
from pathlib import Path
assert sys.argv[2] == '02:00:00:00:00:03'
trace = Path(sys.argv[1]+'.trace')
with trace.open('a') as f: f.write('start\\n')
sys.stdin.buffer.read()
with trace.open('a') as f: f.write('restore\\n')
""")
        handoff_helper.chmod(0o700)
        auth_helper=root/'auth-helper'
        auth_helper.write_text('#!'+sys.executable+'\n'+"""import sys
from pathlib import Path
from cryptography.hazmat.primitives import serialization,hashes
from cryptography.hazmat.primitives.asymmetric import padding
private=serialization.load_pem_private_key((Path(__file__).parent/'rsa.pem').read_bytes(),None)
if sys.argv[1]=='certificate':out=private.public_key().public_bytes(serialization.Encoding.DER,serialization.PublicFormat.SubjectPublicKeyInfo)
else:out=private.sign(bytes.fromhex(sys.argv[1]),padding.PKCS1v15(),hashes.SHA1())
sys.stdout.buffer.write(b'MFI1'+bytes(2)+len(out).to_bytes(2,'big')+out)
""")
        auth_helper.chmod(0o700)
        identity=b'@@\0\x10\x1d\1\0\x0a\0\0probe\0'
        (root/'iap-identity').write_bytes(identity)
        invalid_result=subprocess.run([str(binary),str(root/'identity'),str(root/'mac-peer'),'invalid-device',
                                   '127.0.0.1','b'*32,str(root/'mac-gate'),
                                   '10','diagnostic',str(helper),'--dsicarplay','active',str(root/'iap-identity'),str(auth_helper)],capture_output=True,text=True,timeout=15,
                                   env=dict(os.environ, **{HMI_CONFIG_ENV: str(root/'hmi.configuration')}))
        assert invalid_result.returncode==1,invalid_result.stdout+invalid_result.stderr
        assert 'stop=config_or_store' in invalid_result.stdout
        assert 'receiver_host listening' not in invalid_result.stdout
        video = '--video' in sys.argv
        cluster = '--cluster' in sys.argv
        assert not cluster or video
        decoder=root/'decoder-fixture'
        decoder.write_text('#!'+sys.executable+'\n'+"""import os,sys
from pathlib import Path
assert sys.argv[1:]==['--live','--stream-fd=3','--seconds=0','--display','--no-overlay']
os.write(3,b'R');out=bytearray()
while True:
    chunk=os.read(3,65536)
    if not chunk:break
    out.extend(chunk)
Path(__file__).with_suffix('.apv').write_bytes(out)
""")
        decoder.chmod(0o700)
        cluster_decoder=root/'cluster-decoder-fixture'
        cluster_decoder.write_bytes(decoder.read_bytes());cluster_decoder.chmod(0o700)
        symbols = subprocess.check_output(['nm', str(binary)], text=True)
        for name in ('_wvs_start', '_wss_init', '_vs_screen_aead_init', '_wdc_launch'):
            assert name not in symbols, name+' must not be linked into wireless_receiver'
        cli_base = [str(binary), str(root/'identity'), str(root/'peer'), '02:00:00:00:00:01',
                    '127.0.0.1', token, str(root/'cli-gate'),
                    '60', 'diagnostic', str(helper), str(root/'iap-identity'), str(auth_helper)]
        for duration in ('', '5', '-1', '601', '60junk', '18446744073709551616'):
            invalid = cli_base[:]
            invalid[7] = duration
            rejected = subprocess.run(invalid, capture_output=True, timeout=5)
            assert rejected.returncode == 2, (duration, rejected.returncode)
        # Missing/partial application configuration must never start link-only.
        for args in (cli_base[:-2], cli_base[:-1]):
            result = subprocess.run(args, capture_output=True, timeout=5)
            assert result.returncode == 2, (args, result.returncode)
        result = subprocess.run(cli_base[:-2] + ['--video=invalid'] + cli_base[-2:],
                                capture_output=True, timeout=5)
        assert result.returncode == 2, result.stderr
        receive_service = None
        receive_log = None
        if video:
            sources = (ROOT/'src/carplay_video_service/sources.list').read_text().splitlines()
            sources += (ROOT/'src/carplay_video_service/main_sources.list').read_text().splitlines()
            sources = [str(ROOT/p) for p in sources if not p.endswith(('/service.c','/session_control.c','/intent.c'))]
            subprocess.run(['cc','-std=c99','-D_GNU_SOURCE','-Wall','-Wextra','-Werror','-pthread','-fsanitize=address,undefined',
                            '-DCARPLAY_VIDEO_MAIN=1',f'-DVS_MAIN_DECODER_PATH="{decoder}"',str(ROOT/'tests/video_receiver_harness.c'),*sources,'-o',str(root/'receive-service')],check=True)
            receive_log = (root/'receive-service.log').open('w')
            receive_service = subprocess.Popen([str(root/'receive-service'),str(cluster_decoder.with_suffix('.apv'))],stdout=receive_log,stderr=receive_log)
            deadline=time.monotonic()+5
            while not Path('/tmp/carplay-video-control.sock').exists() and time.monotonic()<deadline:time.sleep(.02)
            assert receive_service.poll() is None
        try:
            fixed = '--fixed-ports' in sys.argv
            for attempt in range(1 if fixed or '--mixed-all' in sys.argv else (3 if video else 2)):
                service_offset = (root/'receive-service.log').stat().st_size if video else 0
                gate=root/'gate'
                mdns_break = root/f'dnssd-break{attempt}' if '--mdns-loss' in sys.argv else None
                hmi_configuration = root/'hmi.configuration'
                hmi_configuration.write_text('1')
                receiver_env = os.environ.copy()
                receiver_env['CARPLAY_AUDIO_HELPER'] = str(ROOT / 'build/wireless-media-test/helper-MOCK-DRIVER')
                receiver_env[HMI_CONFIG_ENV] = str(hmi_configuration)
                receiver_command = lambda: [str(binary),str(root/'identity'),str(root/'peer'),'02:00:00:00:00:01','127.0.0.1',token,str(gate),'0' if attempt == 1 else '60','diagnostic',str(helper)]+(['--video=both' if cluster else '--video=main'] if video else [])+['--bluetooth-id=02:00:00:00:00:03']+(['--bluetooth-handoff',str(handoff_helper),str(handoff_config)] if handoff else [])+['--dsicarplay','active']+[str(root/'iap-identity'),str(auth_helper)]
                if mdns_break:
                    receiver_env['WCP_TEST_DNSSD_BREAK_FILE'] = str(mdns_break)
                # The managed owner authorizes the attempt before the receiver starts.
                gate.write_text(token+'\n')
                # Real BT publishes this file after receiver listener-ready.
                # An earlier existence check creates a startup dependency cycle.
                (root/'iap-identity').unlink(missing_ok=True)
                with (root/f'run{attempt}.log').open('wb') as log:
                    p=subprocess.Popen(receiver_command(),stdout=log,stderr=log,env=receiver_env)
                    try:
                        port=wait_port(p, root/f'run{attempt}.log')
                        assert not (root/'iap-identity').exists()
                        if fixed:assert port==42100,port
                        wait_log(root/f'run{attempt}.log', 'wireless_startup stage=handshake_permitted', 5)
                        c=Client(port)
                        c.request('POST','/feedback',status=403)
                        c.request('RECORD','rtsp://receiver',b'',403)
                        c.request('POST','/command',plistlib.dumps({'type':'disableBluetooth'},fmt=plistlib.FMT_BINARY),403)
                        if not attempt:
                            pair_setup(c);c.close();time.sleep(.05);c=Client(port)
                        else:
                            saved=(root/'peer').read_bytes()
                            pair_setup(c,peer_key=ed25519.Ed25519PrivateKey.generate(),status=403)
                            assert (root/'peer').read_bytes()==saved
                            c.close();time.sleep(.05);c=Client(port)
                            pair_setup(c,peer_id=b'other-controller',status=403)
                            assert (root/'peer').read_bytes()==saved
                            c.close();time.sleep(.05);c=Client(port)
                            pair_setup(c)
                            assert (root/'peer').read_bytes()==saved
                        shared=pair_verify(c)
                        assert c.request('POST', '/feedback') == b''
                        c.request('POST','/pair-setup',tlv([(6,b'\1'),(0,b'\0')]),403)
                        c.request('RECORD','rtsp://receiver',b'',455)
                        network_mfi(c)
                        info=plistlib.loads(c.request('GET','/info'));assert info['sourceVersion']=='950.7.1'
                        assert info['deviceID']=='02:00:00:00:00:01'
                        assert info['bluetoothIDs']==['02:00:00:00:00:03']
                        assert len(info['displays'])==(1 if video and not cluster else 2)
                        if '--audio-roles' in sys.argv:
                            # Metadata must be logged even before a session SETUP exists.
                            c.request('SETUP', 'rtsp://receiver', plistlib.dumps(
                                {'streams': [{'type': 103, 'audioType': 'media',
                                              'audioFormat': 0x800000, 'dataPort': 12345,
                                              'controlPort': 12346}]}, fmt=plistlib.FMT_BINARY), 400)
                        setup=plistlib.loads(c.request('SETUP','rtsp://receiver',plistlib.dumps({'name':'PRIVATE-SESSION-NAME', 'features':(['iAPChannel', 'altScreen', 'viewAreas', 'mainBuffered', 'videoPlayback'] if attempt == 1 else (['videoPlayback'] if fixed else 7)), 'requestedFeatures':['iAPChannel','PRIVATE-UNKNOWN-FEATURE','mainBuffered',{'private':'PRIVATE-FEATURE-OBJECT'}], 'ekey':b'PRIVATE-SETUP-KEY'},fmt=plistlib.FMT_BINARY)))
                        assert ('altScreen' in setup['enabledFeatures'])==cluster
                        assert ('viewAreas' in setup['enabledFeatures']) == (cluster and attempt == 1)
                        assert setup['enabledFeatures'].count('mainBuffered') == (1 if attempt == 1 else 0)
                        if fixed:assert (setup['eventPort'],setup['timingPort'])==(42101,42103),setup
                        event=Client(setup['eventPort']);event.keys=(derive(shared,'Events-Salt','Events-Write-Encryption-Key'),derive(shared,'Events-Salt','Events-Read-Encryption-Key'))
                        if 'videoPlayback' in setup['enabledFeatures']:
                            head, body = event.wire()
                            assert head.startswith(b'POST /command ')
                            assert plistlib.loads(body) == {'type': 'setVideoPlaybackAllowed',
                                                            'params': {'videoPlaybackAllowed': False}}
                            seq = re.search(br'CSeq: (\d+)', head, re.I)[1]
                            event.send(b'RTSP/1.0 200 OK\r\nCSeq: '+seq+b'\r\nContent-Length: 0\r\n\r\n')
                        if 'videoPlayback' in setup['enabledFeatures']:
                            descriptor = {'type': 130, 'controlType': 1,
                                'clientTypeUUID': 'A6B27562-B43A-4F2D-B75F-82391E250194',
                                'channelID': 'synthetic-opaque-channel'}
                            playback = plistlib.loads(c.request('SETUP', 'rtsp://receiver',
                                plistlib.dumps({'streams': [descriptor, descriptor]}, fmt=plistlib.FMT_BINARY)))
                            assert playback == {'streams': [{'type': 130, 'streamID': 3}, {'type': 130, 'streamID': 4}]}
                            # Actual encrypted WLAN requestUI must not acknowledge an unavailable native owner.
                            ui = plistlib.dumps({'type': 'requestUI', 'params': {'url': 'videoplayback:'}}, fmt=plistlib.FMT_BINARY)
                            c.request('POST', '/command', ui, 503)
                            event.request('POST', '/command', ui, 503)
                            c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps(
                                {'streams': [{'type':130,'streamID':3}, {'type':130,'streamID':4}]}, fmt=plistlib.FMT_BINARY))
                        event.request('POST','/command',plistlib.dumps({'type':'fixture'},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',plistlib.dumps({'type':'futureCommandFixture','params':{'private':'PRIVATE-COMMAND-PARAMS'}},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',plistlib.dumps({'type':'future\ncommand'},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',plistlib.dumps({'type':'x'*65},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',b'not a plist')
                        c.request('POST','/command',plistlib.dumps({'type':'modesChanged','params':{'resources':[
                            {'resourceID':1,'entity':2,'permanentEntity':2,'private':'PRIVATE-MODES'},
                            {'resourceID':2,'entity':1,'permanentEntity':1}]}},fmt=plistlib.FMT_BINARY))
                        event.request('POST','/command',plistlib.dumps({'type':'modesChanged','params':{'resources':[{'resourceID':1,'entity':'PRIVATE-MODES'}]}},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',plistlib.dumps({'type':'modesChanged','params':{'resources':'PRIVATE-MODES'}},fmt=plistlib.FMT_BINARY))
                        c.request('POST','/command',plistlib.dumps({'type':'modesChanged','params':{'resources':[{'resourceID':1}]*17}},fmt=plistlib.FMT_BINARY))
                        c.request('RECORD','rtsp://receiver',b'invalid',400)
                        assert c.request('RECORD','rtsp://receiver')==b''
                        # STARTED may precede the asynchronous logger's file write.
                        wait_log(root/f'run{attempt}.log', 'receiver_host event=started')
                        started = wait_log(root/f'run{attempt}.log', 'stage=wifi_ownership_transferred')
                        assert 'network_identified=0 network_authenticated=0' in started, started
                        if '--audio-roles' in sys.argv:
                            # Literal protocol vectors, independent of the C profile constants.
                            expected={(100,'compatibility',16),(100,'compatibility',32768),
                                      (101,'compatibility',16),(101,'compatibility',32768),(100,'default',16),
                                      (100,'default',32768),(100,'alert',16),
                                      (100,'alert',32768),(100,'media',16),(100,'media',32768),
                                      (100,'telephony',16),(100,'speechRecognition',16),
                                      (101,'default',16),(101,'default',32768)}
                            declared={(row['type'],row['audioType'],bit)
                                      for row in info['audioFormats'] for bit in (16,32768)
                                      if row['audioOutputFormats'] & bit}
                            assert declared==expected,declared
                            assert [(row['type'], row['audioType'], row['audioInputFormats'])
                                    for row in info['audioFormats'] if 'audioInputFormats' in row] == [
                                        (100, 'compatibility', 0x4154), (100, 'default', 0x70004154),
                                        (100, 'telephony', 0x70004154), (100, 'speechRecognition', 0x70004154)]
                            # Implemented AAC/Opus reach the helper/HMI gate (503
                            # in this fixture); unsupported formats fail with 461.
                            for row_index, row in enumerate(info['audioFormats']):
                                for bit in (1 << shift for shift in range(32)):
                                    if row['audioOutputFormats'] & bit and bit not in (16,32768):
                                        c.request('SETUP','rtsp://receiver',plistlib.dumps(
                                            {'streams':[{'type':row['type'],'audioType':row['audioType'],
                                                         'audioFormat':bit,'streamConnectionID':10000 + row_index * 32 + bit.bit_length() - 1}]},
                                            fmt=plistlib.FMT_BINARY),
                                            503 if ((row['type'] == 102 and row['audioType'] == 'media' and bit == 8388608) or
                                                    (row['type'] == 100 and row['audioType'] in ('alert', 'telephony')
                                                     and bit in (0x10000000, 0x20000000, 0x40000000))) else 461)
                            # Malformed buffered SETUP and unsupported input roles remain refused.
                            for stream_type in (100, 103):
                                c.request('SETUP', 'rtsp://receiver', plistlib.dumps(
                                    {'streams': [{'type': stream_type, 'audioType': 'media',
                                                  'audioFormat': 0x800000, 'dataPort': 12345,
                                                  'controlPort': 12346, 'ekey': b'PRIVATE-TYPE103-KEY'}]},
                                    fmt=plistlib.FMT_BINARY), 461)
                            if attempt == 1:
                                buffered_stream = {
                                    'type': 103, 'audioType': 'media', 'audioFormat': 0x800000,
                                    'audioFormatIndex': True, 'packetFormatAPAP': False,
                                    'spf': 1024, 'sampleRate': 44100,
                                    'shk': b'PRIVATE-BUFFERED-KEY'.ljust(32, b'X'),
                                    'audioMode': 'PRIVATE-BUFFERED-MODE\n', 'isMedia': True,
                                }
                                c.request('SETUP', 'rtsp://receiver', plistlib.dumps(
                                    {'streams': [buffered_stream]}, fmt=plistlib.FMT_BINARY), 461)
                            for method in ('SETRATE', 'SETRATEANCHORTIME', 'GETANCHOR', 'FLUSHBUFFERED'):
                                c.request(method, 'rtsp://receiver', status=455)
                            for index,(stream_type,role,format_bit) in enumerate(sorted(expected)):
                                body={'streams':[{'type':stream_type,'audioType':role,
                                                  'audioFormat':format_bit,
                                                  'streamConnectionID':1000+index}]}
                                answer=plistlib.loads(c.request('SETUP','rtsp://receiver',
                                    plistlib.dumps(body,fmt=plistlib.FMT_BINARY)))['streams']
                                assert len(answer)==1 and answer[0]['type']==stream_type,answer
                                assert answer[0]['dataPort']>0 and answer[0]['controlPort']>0,answer
                                c.request('TEARDOWN','rtsp://receiver',plistlib.dumps(
                                    {'streams':[{'type':stream_type}]},fmt=plistlib.FMT_BINARY))
                            c.request('TEARDOWN','rtsp://receiver')
                            c.close();event.close()
                            verify_session_end(p, root/f'run{attempt}.log')
                            p.terminate()
                            assert p.wait(timeout=5) == 0
                            audio_log=(root/f'run{attempt}.log').read_text()
                            assert 'audio_setup_field audioFormat=268435456' in audio_log,audio_log
                            assert 'audio_setup type=102 audio_sink=qnx_media_helper' in audio_log,audio_log
                            assert 'audio_setup type=103 audio_sink=buffered_aac_helper' in audio_log,audio_log
                            assert audio_log.index('audio_setup type=103 ') < audio_log.index('setup_session=accepted'),audio_log
                            assert 'audio_setup_field dataPort=12345' in audio_log,audio_log
                            assert 'audio_setup_field controlPort=12346' in audio_log,audio_log
                            assert 'audio_setup_kind=media' in audio_log,audio_log
                            assert 'PRIVATE-TYPE103-KEY' not in audio_log,audio_log
                            for method in ('SETRATE', 'SETRATEANCHORTIME', 'GETANCHOR', 'FLUSHBUFFERED'):
                                assert 'request_channel=control method=' + method + ' ' in audio_log,audio_log
                            assert 'audio_setup_field audioFormat=8388608' in audio_log,audio_log
                            assert 'buffered_setup rejected=profile mainBuffered=' + str(attempt) in audio_log
                            assert 'shk=missing shk_bytes=0' in audio_log
                            assert 'buffered_setup_field audioFormatIndex result=missing type=absent' in audio_log
                            if attempt == 1:
                                for diagnostic in (
                                    'shk=ok shk_bytes=32 audioMode=other mode_ok=1',
                                    'audioFormatIndex result=invalid_type type=boolean value=1 expected=23',
                                    'packetFormatAPAP result=ok type=boolean value=0 expected=1',
                                    'spf result=ok type=integer value=1024 expected=1024',
                                    'sampleRate result=unexpected_value type=integer value=44100 expected=48000',
                                    'isMedia result=ok type=boolean value=1 expected=1',
                                ):
                                    assert diagnostic in audio_log, diagnostic
                                assert 'PRIVATE-BUFFERED-KEY' not in audio_log
                                assert 'PRIVATE-BUFFERED-MODE' not in audio_log
                            continue
                        if '--mixed-all' in sys.argv:
                            assert video and cluster
                            # Simulate the BT publisher before requesting the iAP data lane.
                            (root/'iap-identity').write_bytes(identity)
                            streams=[{'type':130,'clientTypeUUID':'e9459fd0-bcad-4c45-820f-1e72447ef2f2','seed':81},
                                     {'type':110,'streamConnectionID':82},
                                     {'type':100,'audioFormat':16,'streamConnectionID':83},
                                     {'type':999},
                                     {'type':111,'streamConnectionID':84},
                                     {'type':101,'audioFormat':32768,'streamConnectionID':85}]
                            answer=plistlib.loads(c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':streams},fmt=plistlib.FMT_BINARY)))['streams']
                            assert [x['type'] for x in answer] == [130,110,100,111,101], answer
                            assert all(x['dataPort'] > 0 for x in answer), answer
                            sockets=[socket.create_connection(('127.0.0.1',x['dataPort']),timeout=5)
                                     for x in answer if x['type'] in (130,110,111)]
                            c.request('GET','/info')
                            def selective(selectors, status=200):
                                return c.request('TEARDOWN', 'rtsp://receiver', plistlib.dumps(
                                    {'streams': selectors}, fmt=plistlib.FMT_BINARY), status)
                            # Entire request fails before either video owner is closed.
                            selective([{'type':110, 'streamConnectionID':82},
                                       {'type':111, 'streamConnectionID':999}], 400)
                            assert not select.select(sockets[1:], [], [], .05)[0]
                            # Actual service cancels/reaps only main decoder; cluster
                            # network and alt audio/control remain usable.
                            selective([{'type':110, 'streamConnectionID':82}, {'type':100}])
                            assert sockets[1].recv(1) == b''
                            assert not select.select([sockets[2]], [], [], .05)[0]
                            feedback = plistlib.loads(c.request('POST', '/feedback'))['streams']
                            assert [entry['type'] for entry in feedback] == [101], feedback
                            selective([{'type':110, 'streamConnectionID':82}])
                            selective([{'type':111, 'streamConnectionID':84}])
                            assert sockets[2].recv(1) == b''
                            c.request('GET', '/info')
                            c.request('TEARDOWN','rtsp://receiver')
                            c.close();event.close()
                            for stream_socket in sockets:
                                stream_socket.close()
                            verify_session_end(p, root/f'run{attempt}.log')
                            p.terminate()
                            assert p.wait(timeout=5) == 0
                            print('Mixed SETUP: all five streams accepted in order; unsupported middle entry skipped; listeners and session cleanup PASS')
                            continue
                        c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':[{'type':100,'audioFormat':32768,'audioType':'media','sampleRate':48000,'framesPerPacket':480,'dataPort':1234,'ekey':b'PRIVATE-AUDIO-KEY'}]},fmt=plistlib.FMT_BINARY),461)
                        assert c.request('RECORD','rtsp://receiver')==b''
                        # Lists containing no usable stream return an explicit error.
                        # A later valid data/video SETUP must still work.
                        for types, status in (([130,999],461), ([999,130],400),
                                              ([130,130],400), ([130,110],400 if video else 461),
                                              ([110,130],400)):
                            c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':[{'type':t} for t in types]},fmt=plistlib.FMT_BINARY),status)
                        c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':[{'type':130},{}]},fmt=plistlib.FMT_BINARY),400)
                        # Stock USB order can request media immediately after RECORD.
                        # A diagnostic refusal must not corrupt encrypted control.
                        if attempt or fixed:
                            for stream_type in (111,110):
                                c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':[{'type':stream_type}]},fmt=plistlib.FMT_BINARY),400 if video and (stream_type==110 or cluster) else 461)
                        if handoff:
                            denied=plistlib.dumps({'type':'disableBluetooth','params':{'deviceID':'02:00:00:00:00:03'}},fmt=plistlib.FMT_BINARY)
                            c.request('GET','/command',denied)  # acknowledged without executing
                            event.request('GET','/command',denied)
                            assert not Path(str(handoff_config)+'.trace').exists() or Path(str(handoff_config)+'.trace').read_text().count('start')==attempt
                            invalid=plistlib.dumps({'type':'disableBluetooth','params':{'deviceID':'ZZ:00:00:00:00:03'}},fmt=plistlib.FMT_BINARY)
                            c.request('POST','/command',invalid)
                            command=plistlib.dumps({'type':'disableBluetooth','params':{}},fmt=plistlib.FMT_BINARY)
                            c.request('POST','/command',command)
                            command=plistlib.dumps({'type':'disableBluetooth','params':{'deviceID':'02:00:00:00:00:03'}},fmt=plistlib.FMT_BINARY)
                            c.request('POST','/command',command)
                            event.request('POST','/command',command)
                            deadline=time.monotonic()+5
                            trace=Path(str(handoff_config)+'.trace')
                            while (not trace.exists() or trace.read_text().count('start') != attempt+1) and time.monotonic()<deadline:time.sleep(.02)
                            assert trace.read_text().count('start') == attempt+1,trace.read_text()
                            early=(root/f'run{attempt}.log').read_text()
                            assert early.count('action=child_started app_ready_gate=0')==1,early
                            assert 'network_iap_app identified=1 authenticated=1' not in early,early
                            assert 'network_iap detected=1' not in early,early
                        def stream_setup(streams, status=200):
                            body = c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':streams},fmt=plistlib.FMT_BINARY),status)
                            return plistlib.loads(body) if status == 200 else None
                        data_stream={'type':130,'clientTypeUUID':'e9459fd0-bcad-4c45-820f-1e72447ef2f2','seed':2**64-1}
                        # Deferred identity must still be mandatory at data SETUP.
                        stream_setup([dict(data_stream, seed=2**64-100)], 503)
                        (root/'iap-identity').write_bytes(b'invalid identity')
                        stream_setup([dict(data_stream, seed=2**64-101)], 503)
                        (root/'iap-identity').write_bytes(identity)
                        seed_number=2**64-1
                        # Literal wire expectations, independent of C constants.
                        # Video runs all three cases; the ordinary ID also belongs
                        # to audio, proving only the data seed reserves a key epoch.
                        connection_id=(None,31,2**64-2)[attempt]
                        if connection_id is not None:
                            data_stream['streamConnectionID']=connection_id
                        # Accept mixed data/audio streams, preserving input order
                        # and returning every negotiated port in one response.
                        mixed=[data_stream, {'type':100,'audioFormat':16,'streamConnectionID':31},
                               {'type':101,'audioFormat':32768,'streamConnectionID':32}]
                        if attempt % 2:
                            mixed.reverse()
                        setup=stream_setup(mixed)
                        assert [x['type'] for x in setup['streams']] == [x['type'] for x in mixed], setup
                        data_answer=next(x for x in setup['streams'] if x['type']==130)
                        expected_data={'type':130,'streamID':1,'dataPort':data_answer['dataPort']}
                        if connection_id is not None:
                            expected_data['streamConnectionID']=connection_id
                            assert connection_id != seed_number
                        assert data_answer == expected_data, data_answer
                        assert all(x['dataPort'] > 0 for x in setup['streams']), setup
                        for row in setup['streams']:
                            if row['type'] in (100,101):
                                assert row['controlPort'] > 0, row
                                assert row == {'type':row['type'],'dataPort':row['dataPort'],
                                               'controlPort':row['controlPort'],
                                               'streamConnectionID':31 if row['type']==100 else 32}, row
                        c.request('TEARDOWN','rtsp://receiver',plistlib.dumps({'streams':[{'type':100},{'type':101}]},fmt=plistlib.FMT_BINARY))
                        # Unsupported/malformed entries do not swallow a valid
                        # stream before or after them. Existing data stays alive.
                        for partial in ([{'type':999},{'type':100,'audioFormat':16,'streamConnectionID':21},{}],
                                        [{'type':100,'audioFormat':16,'streamConnectionID':22},{'type':999}]):
                            answer=stream_setup(partial)
                            assert [x['type'] for x in answer['streams']] == [100], answer
                            c.request('TEARDOWN','rtsp://receiver',plistlib.dumps({'streams':[{'type':100}]},fmt=plistlib.FMT_BINARY))
                        if video:
                            # A failed screen setup must not discard a successful
                            # audio stream or the previously configured data lane.
                            service_path=Path('/tmp/carplay-video-control.sock.main')
                            hidden_service=root/'hidden-main.sock'
                            service_path.rename(hidden_service)
                            try:
                                answer=stream_setup([{'type':100,'audioFormat':16,'streamConnectionID':24},
                                                     {'type':110,'streamConnectionID':23}])
                                assert [x['type'] for x in answer['streams']] == [100], answer
                            finally:
                                hidden_service.rename(service_path)
                            c.request('TEARDOWN','rtsp://receiver',plistlib.dumps({'streams':[{'type':100}]},fmt=plistlib.FMT_BINARY))
                            stream_setup([{'type':100,'audioFormat':16,'streamConnectionID':24}],400)
                            stream_setup([{'type':110,'streamConnectionID':23}],400)
                        if fixed:assert data_answer['dataPort']==42102,setup
                        data=socket.create_connection(('127.0.0.1',data_answer['dataPort']),timeout=5)
                        if attempt == 1 or fixed:
                            network_video_settings(c, shared, stream_setup, fixed)
                        audio_integration(c, shared, root/f'run{attempt}.log', fixed, mdns_break=mdns_break)
                        finish_application = network_application(c,event,data,shared,seed_number,identity,private,attempt)
                        if video:
                            stream={'type':110,'streamConnectionID':2**64-2}
                            def screen_setup(streams,status=200):
                                return c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':streams},fmt=plistlib.FMT_BINARY),status)
                            screen_setup([{'type':110}, {'type':130}],455)
                            screen_setup([{'type':110,'streamConnectionID':41}],400)
                            screen_setup([{'type':110,'streamConnectionID':seed_number}],400)
                            screen_setup([{'type':110,'streamConnectionID':'invalid'}],400)
                            if cluster:
                                screen_setup([{'type':111,'streamConnectionID':41}],400)
                                screen_setup([{'type':111,'streamConnectionID':seed_number}],400)
                            cluster_stream={'type':111,'streamConnectionID':77}
                            screen_streams=[stream, cluster_stream] if cluster else [stream]
                            if attempt % 2:
                                screen_streams.reverse()
                            screen_streams.insert(0, {'type':100,'audioFormat':16,'streamConnectionID':61})
                            screens=plistlib.loads(screen_setup(screen_streams))
                            assert [x['type'] for x in screens['streams']] == [x['type'] for x in screen_streams]
                            for row in screens['streams']:
                                if row['type'] in (110,111):
                                    assert row == {'type':row['type'],'dataPort':row['dataPort']}, row
                            screen={'streams':[next(x for x in screens['streams'] if x['type']==110)]}
                            c.request('TEARDOWN','rtsp://receiver',plistlib.dumps({'streams':[{'type':100}]},fmt=plistlib.FMT_BINARY))
                            screen_setup([stream],455)
                            c.request('SETUP','rtsp://receiver',plistlib.dumps({'streams':[{'type':100,'audioFormat':16,'streamConnectionID':stream['streamConnectionID']}]},fmt=plistlib.FMT_BINARY),400)
                            audio_integration(c, shared, root/f'run{attempt}.log', False, base=51)
                            if cluster:
                                cluster_screen={'streams':[next(x for x in screens['streams'] if x['type']==111)]}
                                screen_setup([cluster_stream],455)
                                assert cluster_screen['streams'][0]['type']==111
                                cluster_socket=socket.create_connection(('127.0.0.1',cluster_screen['streams'][0]['dataPort']),timeout=5)
                                # A real service owns TCP111 and requests IDR over the event adapter.
                                head,body=event.wire()
                                command=plistlib.loads(body)
                                assert command['type']=='forceKeyFrame',command
                                seq=re.search(br'CSeq: (\d+)',head,re.I)[1]
                                if attempt == 1:
                                    event.send(b'RTSP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n')
                                else:
                                    event.send(b'RTSP/1.0 200 OK\r\nCSeq: '+seq+b'\r\nContent-Length: 0\r\n\r\n')
                                cluster_wire,cluster_expected=video_fixture(shared,77,cluster=True)
                                if attempt==2:cluster_wire=cluster_wire[:-1]+bytes([cluster_wire[-1]^1])
                                for offset in range(0,len(cluster_wire),11):cluster_socket.sendall(cluster_wire[offset:offset+11])
                                deadline=time.monotonic()+5
                                if attempt!=2:
                                    while (not cluster_decoder.with_suffix('.apv').exists() or cluster_decoder.with_suffix('.apv').read_bytes()!=cluster_expected) and time.monotonic()<deadline:time.sleep(.02)
                                    assert cluster_decoder.with_suffix('.apv').read_bytes()==cluster_expected
                                    if attempt == 1:
                                        expected = 'video_command_send=written'
                                        assert expected in (root/f'run{attempt}.log').read_text()
                                        if cluster:
                                            head, body = event.wire()
                                            command = plistlib.loads(body)
                                            assert command == {'type':'updateViewArea', 'params':{
                                                'uuid':info['displays'][1]['uuid'],
                                                'viewAreaIndex':1, 'animationDurationMillis':0,
                                                'adjacentViewAreas':[]}}, command
                                            event.send(b'RTSP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n')
                                if attempt!=1:cluster_socket.shutdown(socket.SHUT_WR)
                            event.main_refresh_uuid=info['displays'][0]['uuid']
                            video_socket=socket.create_connection(('127.0.0.1',screen['streams'][0]['dataPort']),timeout=5)
                            wire,expected=video_fixture(shared,stream['streamConnectionID'])
                            if attempt==2:wire=wire[:-1]+bytes([wire[-1]^1])
                            for offset in range(0,len(wire),7):video_socket.sendall(wire[offset:offset+7])
                            if attempt!=1:
                                video_socket.shutdown(socket.SHUT_WR)
                                deadline=time.monotonic()+5
                                result='video_end state=4 error=3' if attempt==2 else 'video_end state=3 error=0'
                                while result not in (root/'receive-service.log').read_text()[service_offset:] and time.monotonic()<deadline:time.sleep(.02)
                                assert result in (root/'receive-service.log').read_text()[service_offset:],(root/'receive-service.log').read_text()
                                if not attempt:assert decoder.with_suffix('.apv').read_bytes()==expected
                                deadline=time.monotonic()+5
                                while 'video_service_end type=110' not in (root/f'run{attempt}.log').read_text() and time.monotonic()<deadline:
                                    time.sleep(.02)
                                assert 'video_service_end type=110' in (root/f'run{attempt}.log').read_text()
                                screen_setup([stream],400)  # closed lane still retains the used epoch ID
                            else:
                                time.sleep(.15)  # TEARDOWN below must cancel and reap a live child
                            event.request('POST','/command',b'')
                            if attempt==1:assert event.main_refresh_count>=1
                            c.request('GET','/info')

                        c.request('TEARDOWN','rtsp://receiver',plistlib.dumps({'reason':5, 'private':'PRIVATE-TEARDOWN'} if attempt else {},fmt=plistlib.FMT_BINARY))
                        finish_application()
                        verify_session_end(p, root/f'run{attempt}.log')
                        c.close();event.close();data.close()
                        if handoff:
                            # Native authorization loss retires the whole session
                            # in a fresh managed run; its sockets close and it exits.
                            revoked_log=root/f'revoked{attempt}.log'
                            with revoked_log.open('wb') as rlog:
                                rp=subprocess.Popen(receiver_command(),stdout=rlog,stderr=rlog,env=receiver_env)
                                try:
                                    revoked_port=wait_port(rp, revoked_log)
                                    revoked=Client(revoked_port)
                                    pair_verify(revoked)
                                    revoked_setup=plistlib.loads(revoked.request('SETUP','rtsp://receiver',plistlib.dumps({},fmt=plistlib.FMT_BINARY)))
                                    revoked_event=socket.create_connection(('127.0.0.1',revoked_setup['eventPort']),timeout=5)
                                    gate.unlink()
                                    for sock in (revoked.sock, revoked_event):
                                        try:
                                            assert sock.recv(1)==b''
                                        except ConnectionResetError:
                                            pass
                                        sock.close()
                                    assert rp.wait(timeout=10)==0,revoked_log.read_text()
                                finally:
                                    if rp.poll() is None:rp.terminate();rp.wait(timeout=5)
                            assert Path(str(handoff_config)+'.trace').read_text().count('start')==attempt+1
                            gate.write_text(token+'\n')
                        p.terminate()
                        assert p.wait(timeout=5) == 0
                        if video:video_socket.close()
                        if cluster:
                            cluster_socket.close()
                            if not attempt:assert cluster_decoder.with_suffix('.apv').read_bytes()==cluster_expected
                    except Exception:
                        if p.poll() is None:
                            p.terminate()
                            p.wait(timeout=5)
                        print((root/f'run{attempt}.log').read_text(), file=sys.stderr)
                        raise
                    finally:
                        if p.poll() is None:p.terminate();p.wait(timeout=5)
                text=(root/f'run{attempt}.log').read_text()
                # Summaries must survive both normal and interrupted loop paths.
                assert 'receiver_latency window_end_ns=' in text,text
                assert 'receiver_latency stage=select ' in text,text
                assert 'receiver_latency stage=control_read ' in text,text
                assert (f'type130_setup_response streamID=1 dataPort={data_answer["dataPort"]} '
                        f'streamConnectionID_present={int(connection_id is not None)} '
                        f'streamConnectionID={connection_id if connection_id is not None else 0}') in text, text
                assert ('receiver_lifetime mode=service seconds=0' if attempt == 1 else
                        'receiver_lifetime mode=bounded_probe seconds=60') in text, text
                if handoff:
                    assert Path(str(handoff_config)+'.trace').read_text().count('restore')==attempt+1
                    assert text.count('bluetooth_handoff=child_exit code=0 signal=0')==1,text
                    assert '02:00:00:00:00:03' not in text,text
                assert 'network_iap_app identified=1 authenticated=1 subscriptions=6 ready=1' in text,text
                assert 'network_iap_hid' not in text,text
                assert 'event_iap_send=written' in text,text
                if '--iap-late-response' in sys.argv:
                    assert 'event_response=ignored policy=socket_write' in text,text
                # The core validates the device address before the transport handoff.
                assert ('action=child_started app_ready_gate=0' if handoff else 'reason=device_id_missing_or_invalid') in text,text
                assert 'network_iap_error=' not in text,text
                assert 'command_not_found channel=event type=fixture type_bytes=7 truncated=0' in text,text
                assert 'command_not_found channel=control type=futureCommandFixture type_bytes=20 truncated=0' in text,text
                assert 'type=future?command type_bytes=14 truncated=0' in text,text
                assert 'type=' + 'x'*64 + ' type_bytes=65 truncated=1' in text,text
                assert 'command_invalid reason=plist_or_type_missing' in text,text
                assert 'command_not_found channel=control type=modesChanged' not in text,text
                assert 'modes_changed channel=control resources=2 truncated=0' in text,text
                assert 'modes_resource channel=control index=0 id_valid=1 id=1 owner_valid=1 owner=2 permanent_valid=1 permanent=2' in text,text
                assert 'modes_resource channel=event index=0 id_valid=1 id=1 owner_valid=0 owner=0 permanent_valid=0 permanent=0' in text,text
                assert 'modes_changed channel=control resources=missing_or_invalid' in text,text
                assert 'modes_changed channel=control resources=17 truncated=1' in text,text
                assert 'modes_resource channel=control index=16' not in text,text
                assert 'PRIVATE-MODES' not in text,text
                assert 'PRIVATE-COMMAND-PARAMS' not in text,text
                assert 'type=future\ncommand' not in text,text
                assert 'command_not_found channel=control type=disableBluetooth' not in text,text
                assert 'pair_setup=rejected_verified_control' in text,text
                if not cluster and (not video or attempt):assert 'response_queued status=461 bytes=0 encrypted=1' in text,text
                if video:
                    video_end=['video_end state=3 error=0','video_end state=4 error=7','video_end state=4 error=3'][attempt]
                    # The service logs the end asynchronously after the receiver exits.
                    deadline=time.monotonic()+5
                    while video_end not in (root/'receive-service.log').read_text()[service_offset:] and time.monotonic()<deadline:time.sleep(.02)
                    service_text=(root/'receive-service.log').read_text()[service_offset:]
                    assert 'video_connected=1 mode=mmi_display type=110' in service_text,service_text
                    assert video_end in service_text,service_text
                    assert 'video_connected=' not in text,text
                if cluster:
                    assert 'video_service_end type=111' in text or attempt==1,text
                    assert 'video_connected=1 mode=decode_only type=111' not in text,text
                if attempt:
                    assert text.count('pair_setup=rejected_stored_peer_mismatch')==2,text
                    assert 'pairing_store=reused' in text,text
                if attempt or fixed:assert 'setup_stream_type=111' in text,text
                assert 'audio_format_candidate=LPCM rate=48000 channels=2 bits=16' in text,text
                assert 'PRIVATE-AUDIO-KEY' not in text,text
                assert 'record_control=accepted repeated=0 media_backend=absent' in text,text
                assert 'peer_teardown=whole_session' in text,text
                assert 'session_array stage=setup field=requestedFeatures present=1 valid=1 count=4' in text,text
                assert 'session_feature stage=setup field=requestedFeatures name=iAPChannel count=1' in text,text
                assert 'session_feature_other stage=setup field=requestedFeatures unknown=1 invalid=1' in text,text
                assert ('session_number stage=setup field=features present=1 uint=0 value=0' if attempt == 1 or fixed else 'session_number stage=setup field=features present=1 uint=1 value=7') in text,text
                assert 'session_transport stage=record' in text and 'session_transport stage=teardown' in text,text
                transport=re.search(r'session_transport stage=teardown .*event_rx_bytes=(\d+) event_tx_bytes=(\d+)',text)
                assert transport and all(int(n)>0 for n in transport.groups()),text
                assert 'session_plist stage=teardown dictionary=1 fields='+('2' if attempt else '0') in text,text
                if attempt:assert 'session_number stage=teardown field=reason present=1 uint=1 value=5' in text,text
                for secret in ('PRIVATE-SESSION-NAME', 'PRIVATE-SETUP-KEY', 'PRIVATE-TEARDOWN', 'PRIVATE-UNKNOWN-FEATURE', 'PRIVATE-FEATURE-OBJECT', 'PRIVATE-VIDEO-SETTINGS-BODY'):
                    assert secret not in text,text
                assert 'audio_format_candidate=LPCM rate=48000 channels=2 bits=16' in text,text
                assert 'PRIVATE-AUDIO-KEY' not in text,text
                assert 'record_control=accepted repeated=1 media_backend=absent' in text,text
                assert 'runtime error:' not in text and 'ERROR: AddressSanitizer' not in text,text
            assert (root/'peer').stat().st_mode&0o777==0o600
        finally:
            if receive_service:
                receive_service.terminate();receive_service.wait(timeout=5)
                receive_log.close()
                assert receive_service.returncode==0,(root/'receive-service.log').read_text()
    if '--mixed-all' in sys.argv:
        return
    if '--mdns-loss' in sys.argv:
        print('DNS-SD IPC loss: registration recovered while encrypted control and active audio identities remained live PASS')
    print('Network application: Identification/MFi both orders, verified real fixture signatures, fragmentation, sequence wrap/duplicate, subscriptions, early/late command handling passed')
    if '--audio-roles' in sys.argv:
        print('Audio roles: all 14 implemented role/PCM selections accepted; advertised unsupported formats rejected across pairing/reconnect sessions PASS')
        return
    if '--handoff' in sys.argv:print('Handoff receiver: authenticated command before type130, authorization gate, malformed address, duplicate suppression, mock child EOF restore and redaction passed')
    if video:print('Video integration: encrypted SETUP, byte-exact APV1 child, epoch reuse refusal, TEARDOWN/reap, AEAD tamper rejection passed')
    if cluster:print('Dual video: service-owned graphical main child and cluster TCP/crypto/APV1, IDR event command, seed refusal and teardown PASS')
    print('Receiver: SRP enrollment, persisted reconnect, network MFi helper, encrypted control/event, type130, audio 100/101 UDP/discard and unsupported media refusal passed')

if __name__=='__main__':run(Path(sys.argv[1] if len(sys.argv)>1 else ROOT/'build/wireless-receiver/receiver-host').resolve())
