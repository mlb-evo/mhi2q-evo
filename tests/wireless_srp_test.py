"""Independent Python integer/hashlib SRP-6a client against native responder."""
import ctypes as C
import hashlib
from pathlib import Path
import re
import sys

class State(C.Structure):
    _fields_ = [('salt',C.c_ubyte*16),('secret',C.c_ubyte*32),
                ('verifier',C.c_ubyte*384),('public_key',C.c_ubyte*384),('state',C.c_uint)]

N=int(''.join(re.findall(r'"([A-F0-9]+)"',(Path(__file__).resolve().parents[1]/'src/carplay_manager/airplay/pairing/pair_srp_group.h').read_text())),16)
g=5
H=lambda *x:hashlib.sha512(b''.join(x)).digest()
pad=lambda x:x.to_bytes(384,'big')
raw=lambda x:x.to_bytes(max(1,(x.bit_length()+7)//8),'big')
num=lambda x:int.from_bytes(x,'big')
k=num(H(pad(N),pad(g)))
lib=C.CDLL(sys.argv[1])
lib.pair_srp_start.argtypes=[C.POINTER(State),C.c_void_p]
lib.pair_srp_verify.argtypes=[C.POINTER(State),C.c_void_p,C.c_void_p,C.c_void_p,C.c_void_p]
lib.pair_srp_clear.argtypes=[C.POINTER(State)]
for i in range(4):
    rnd=bytes((j+i)%256 for j in range(48))
    salt=rnd[:16];b=num(rnd[16:]);a=num(H(b'client',bytes([i])))
    x=num(H(salt,H(b'Pair-Setup:3939')));v=pow(g,x,N)
    B=(k*v+pow(g,b,N))%N;A=pow(g,a,N);u=num(H(pad(A),pad(B)))
    S=pow((B-k*pow(g,x,N))%N,a+u*x,N);K=H(raw(S))
    M=H(bytes(x^y for x,y in zip(H(pad(N)),H(raw(g)))),H(b'Pair-Setup'),salt,pad(A),pad(B),K)
    R=H(pad(A),M,K)
    for mode in ('valid','bad-proof','zero-A','N-A','duplicate-start'):
        s=State();assert lib.pair_srp_start(C.byref(s),rnd)==1
        assert bytes(s.public_key)==pad(B)
        key=C.create_string_buffer(64);proof=C.create_string_buffer(64)
        if mode=='duplicate-start':
            assert lib.pair_srp_start(C.byref(s),rnd)==0
        peer=bytes(384) if mode=='zero-A' else pad(N) if mode=='N-A' else pad(A)
        mp=(bytes([M[0]^1])+M[1:]) if mode=='bad-proof' else M
        rc=lib.pair_srp_verify(C.byref(s),peer,mp,key,proof)
        assert rc==(mode=='valid'),mode
        assert s.state==255 and not any(s.secret) and not any(s.verifier)
        if rc:assert key.raw==K and proof.raw==R
        else:assert key.raw==bytes(64) and proof.raw==bytes(64)
        assert lib.pair_srp_verify(C.byref(s),peer,mp,key,proof)==0
print('SRP-6a: 4 independent Python client vectors and rejection/state checks passed')
