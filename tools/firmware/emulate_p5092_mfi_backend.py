#!/usr/bin/env python3
"""Execute stock MFi APIs against synthetic I2C/allocator stubs; no hardware access."""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
HASH='01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2'

def run(elf):
    from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC
    uc=Uc(UC_ARCH_ARM,UC_MODE_ARM);uc.mem_map(0,0x100000);uc.mem_map(0x5000000,0x20000);uc.mem_map(0x7000000,4096)
    for va,off,n in elf.segments:uc.mem_write(va,elf.raw[off:off+n])
    cert=b'certificate-fixture';signature=bytes(range(128));challenge=bytes(range(20));writes=[];lock=[0];heap=[0x5008000]
    def put(a,v):uc.mem_write(a,struct.pack('<I',v))
    def get(a):return struct.unpack('<I',uc.mem_read(a,4))[0]
    def hook(m,a,size,_):
        r0,r1,r2,r3=[m.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3)]
        result=0
        if a==0x1b190: result=3  # open64
        elif a==0x19654:
            if r1==0x508: lock[0]+=1
            elif r1==0x509:lock[0]-=1
            else:raise ValueError('Unexpected devctl %#x'%r1)
            assert lock[0] in (0,1)
        elif a==0x72c78:
            assert r0==3 and lock[0]==1
            data={0x30:len(cert).to_bytes(2,'big'),0x31:cert,0x10:b'\0',
                  0x11:len(signature).to_bytes(2,'big'),0x12:signature}[r1]
            assert r3==len(data);m.mem_write(r2,data)
        elif a==0x72f8c:
            assert lock[0]==1 and r0==3
            data=bytes(m.mem_read(r2,r3));writes.append((r1,data.hex()))
            assert (r1==0x20 and data==b'\0\x14'+challenge) or (r1==0x10 and data==b'\1')
        elif a==0x19414: result=heap[0];heap[0]+=(r0+15)&~15
        elif a in (0x1b3dc,0x1a2c0):pass  # free/close
        elif a==0x18e5c:m.mem_write(r0,bytes(m.mem_read(r1,r2)));result=r0
        elif (0x72ddc<=a<0x72f58) or (0x730b4<=a<0x73278):return
        else:raise ValueError('Unexpected execution %#x'%a)
        m.reg_write(UC_ARM_REG_R0,result);m.reg_write(UC_ARM_REG_PC,m.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE,hook)
    def call(a,*args):
        for r,v in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3),args):uc.reg_write(r,v)
        uc.reg_write(UC_ARM_REG_SP,0x501f000);uc.reg_write(UC_ARM_REG_LR,0x7000000)
        uc.emu_start(a,0x7000000,count=10000,timeout=1000000)
        assert uc.reg_read(UC_ARM_REG_PC)==0x7000000 and lock[0]==0
        return uc.reg_read(UC_ARM_REG_R0)
    out=0x5000000;inp=out+0x100;uc.mem_write(inp,challenge)
    assert call(0x72ddc,out,out+4)==0 and get(out+4)==len(cert)
    assert bytes(uc.mem_read(get(out),get(out+4)))==cert
    put(out,0);put(out+4,0)
    assert call(0x730b4,inp,19,out,out+4)!=0 and get(out)==0 and not writes
    assert call(0x730b4,inp,20,out,out+4)==0 and get(out+4)==len(signature)
    assert bytes(uc.mem_read(get(out),get(out+4)))==signature
    return {'sha256':elf.sha256,'certificate_copy_abi':'matched','signature_20byte_abi':'matched',
            'invalid_digest_length':'rejected','transaction_lock':'balanced',
            'scope':'synthetic registers and signature; no I2C hardware or Apple trust test'}

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('library',type=Path)
    print(json.dumps(run(SavedELF(p.parse_args().library,HASH)),indent=2))
