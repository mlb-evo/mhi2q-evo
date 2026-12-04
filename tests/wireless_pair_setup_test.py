"""Pair-setup including encrypted identity exchange; independent Python client."""
import ctypes as C
import hashlib
from pathlib import Path
import re
import sys
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey,Ed25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes

class Srp(C.Structure):
    _fields_=[('salt',C.c_ubyte*16),('secret',C.c_ubyte*32),('v',C.c_ubyte*384),('B',C.c_ubyte*384),('state',C.c_uint)]
class Setup(C.Structure):
    _fields_=[('srp',Srp),('key',C.c_ubyte*64),('peer_id',C.c_ubyte*128),('peer_key',C.c_ubyte*32),('peer_n',C.c_size_t),('state',C.c_uint)]

def tlv(items):
    out=b''
    for tag,data in items:
        for at in range(0,max(1,len(data)),255):
            chunk=data[at:at+255];out+=bytes([tag,len(chunk)])+chunk
    return out

def decode(b):
    out={};at=0
    while at<len(b):
        t,n=b[at:at+2];assert at+2+n<=len(b);out[t]=out.get(t,b'')+b[at+2:at+2+n];at+=2+n
    return out

N=int(''.join(re.findall(r'"([A-F0-9]+)"',(Path(__file__).resolve().parents[1]/'src/carplay_manager/airplay/pairing/pair_srp_group.h').read_text())),16)
H=lambda *b:hashlib.sha512(b''.join(b)).digest()
pad=lambda x:x.to_bytes(384,'big')
raw=lambda x:x.to_bytes(max(1,(x.bit_length()+7)//8),'big')
num=lambda b:int.from_bytes(b,'big')
nonce=lambda s:bytes(4)+s.encode()
derive=lambda key,salt,info:HKDF(algorithm=hashes.SHA512(),length=32,salt=salt.encode(),info=info.encode()).derive(key)
lib=C.CDLL(sys.argv[1]);lib.pair_setup_handle.argtypes=[C.POINTER(Setup),C.c_void_p,C.c_size_t,C.c_void_p,C.c_void_p,C.c_void_p,C.c_size_t,C.c_void_p,C.POINTER(C.c_size_t)]
lib.pair_setup_clear.argtypes=[C.POINTER(Setup)]
seed=bytes(range(32));accessory=Ed25519PrivateKey.from_private_bytes(seed);apk=accessory.public_key().public_bytes_raw();sk=seed+apk
controller=Ed25519PrivateKey.from_private_bytes(bytes(range(32,64)));cpk=controller.public_key().public_bytes_raw()
aid=b'fixture-accessory';cid=b'fixture-controller'

def call(s,data,expect=True):
    out=C.create_string_buffer(4096);n=C.c_size_t()
    rc=lib.pair_setup_handle(C.byref(s),data,len(data),bytes(range(48)),sk,aid,len(aid),out,C.byref(n))
    assert bool(rc)==expect
    if not expect:assert n.value==0 and s.state==255 and not any(s.key)
    return decode(out.raw[:n.value])

for bad in (None,'proof','tag','signature','wrong-order','repeat'):
    s=Setup()
    if bad=='wrong-order':call(s,tlv([(6,b'\x05')]),False);continue
    m2=call(s,tlv([(6,b'\x01'),(0,b'\0')]))
    assert m2[6]==b'\x02'
    if bad=='repeat':call(s,tlv([(6,b'\x01')]),False);continue
    B=num(m2[3]);salt=m2[2];a=num(H(b'independent client'));A=pow(5,a,N)
    k=num(H(pad(N),pad(5)));x=num(H(salt,H(b'Pair-Setup:3939')));u=num(H(pad(A),pad(B)))
    S=pow((B-k*pow(5,x,N))%N,a+u*x,N);K=H(raw(S))
    M=H(bytes(x^y for x,y in zip(H(pad(N)),H(raw(5)))),H(b'Pair-Setup'),salt,pad(A),pad(B),K)
    if bad=='proof':
        call(s,tlv([(6,b'\x03'),(3,pad(A)),(4,bytes(64))]),False);continue
    m4=call(s,tlv([(6,b'\x03'),(3,pad(A)),(4,M)]))
    assert m4[6]==b'\x04' and m4[4]==H(pad(A),M,K)
    enc=derive(K,'Pair-Setup-Encrypt-Salt','Pair-Setup-Encrypt-Info')
    csign=derive(K,'Pair-Setup-Controller-Sign-Salt','Pair-Setup-Controller-Sign-Info')
    sig=controller.sign(csign+cid+cpk)
    if bad=='signature':sig=bytes(64)
    sub=tlv([(1,cid),(3,cpk),(10,sig)])
    sealed=ChaCha20Poly1305(enc).encrypt(nonce('PS-Msg05'),sub,None)
    if bad=='tag':sealed=sealed[:-1]+bytes([sealed[-1]^1])
    m6=call(s,tlv([(6,b'\x05'),(5,sealed)]),not bad)
    if bad:continue
    assert s.state==6 and not any(s.key) and bytes(s.peer_key)==cpk and bytes(s.peer_id[:s.peer_n])==cid
    response=decode(ChaCha20Poly1305(enc).decrypt(nonce('PS-Msg06'),m6[5],None))
    assert response[1]==aid and response[3]==apk
    asign=derive(K,'Pair-Setup-Accessory-Sign-Salt','Pair-Setup-Accessory-Sign-Info')
    Ed25519PublicKey.from_public_bytes(apk).verify(response[10],asign+aid+apk)
    lib.pair_setup_clear(C.byref(s));assert not any(s.peer_key)
print('Pair-setup: full SRP/M5/M6 independent client, tamper and state checks passed')
