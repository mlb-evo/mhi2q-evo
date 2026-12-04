#!/usr/bin/env python3
"""Stock ARM RFCOMM wrappers/queue/dispatch/cleanup with synthetic lower transport."""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH


def run(elf, pending):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
    from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
    uc=Uc(UC_ARCH_ARM,UC_MODE_ARM)
    uc.mem_map(0x100000,0x400000)
    for va,off,n in elf.segments: uc.mem_write(va,elf.raw[off:off+n])
    uc.mem_map(0x5000000,0x10000);uc.mem_map(0x6000000,0x10000);uc.mem_map(0x7000000,0x2000)
    bt,channel,remote,packet,data,rx=0x2d5104,0x5000000,0x5001000,0x5002000,0x5003000,0x5004000
    stop,callback=0x7000000,0x7001000
    def put(a,*v): uc.mem_write(a,struct.pack('<'+'I'*len(v),*v))
    def get(a): return struct.unpack('<I',uc.mem_read(a,4))[0]
    def byte(a,v): uc.mem_write(a,bytes([v]))
    def half(a,v): uc.mem_write(a,struct.pack('<H',v))
    put(0x2c1194,bt)
    head=bt+0x1bc5c8;link=bt+0x1bc6f8
    put(head,head,head);put(bt+0x1bc6ec,remote)
    byte(link+0xa,2);byte(link+0xb,1)
    put(channel+8,callback);half(channel+0xc,512)
    uc.mem_write(channel+0x200,b'CHANNEL_SENTINEL');uc.mem_write(packet+0x100,b'PACKET_SENTINEL')
    depth=[0];events=[];lower=[]
    code=[(0x2772dc,0x2774bc),(0x277578,0x277b34),(0x202790,0x2028a4),
          (0x203438,0x203728),(0x2038fc,0x203c24),(0x203e4c,0x204210),(0x1cca50,0x1ccb00)]
    def hook(m,a,n,_):
        regs=[m.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3)]
        r0,r1,r2,r3=regs;result=0
        if a==0x27a2ac: depth[0]+=1
        elif a==0x27a220:
            depth[0]-=1
            assert depth[0]>=0
        elif a==0x1ccbfc: pass
        elif a==0x1f18bc: result=1024
        elif a==0x209bbc: lower.append(('open',r0,r1));result=2
        elif a==0x20ba14: lower.append(('close',r0,r1,r2));result=2
        elif a in (0x202c84,0x202fb8,0x1e4d5c): pass
        elif a==callback:
            assert r0==channel
            kind=bytes(m.mem_read(r1,1))[0]
            status=struct.unpack('<H',m.mem_read(r1+2,2))[0]
            value=get(r1+0xc)
            size=struct.unpack('<H',m.mem_read(r1+8,2))[0] if kind==5 else 0
            events.append((kind,status,bytes(m.mem_read(value,size)).hex() if size else '',
                           value if kind==6 else 0))
        elif any(lo<=a and a+n<=hi for lo,hi in code): return
        else: raise ValueError('Unexpected ARM execution: %#x'%a)
        m.reg_write(UC_ARM_REG_R0,result);m.reg_write(UC_ARM_REG_PC,m.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE,hook)
    def call(a,*args):
        for r,v in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3),args): uc.reg_write(r,v)
        uc.reg_write(UC_ARM_REG_SP,0x6008000);uc.reg_write(UC_ARM_REG_LR,stop)
        uc.emu_start(a,stop,count=100000,timeout=1000000)
        assert uc.reg_read(UC_ARM_REG_PC)==stop and depth[0]==0
        assert bytes(uc.mem_read(channel+0x200,16))==b'CHANNEL_SENTINEL'
        assert bytes(uc.mem_read(packet+0x100,15))==b'PACKET_SENTINEL'
        return uc.reg_read(UC_ARM_REG_R0)
    assert call(0x277644,remote,0,channel,4)==0x12
    half(channel+0xc,22)
    assert call(0x277644,remote,1,channel,4)==0x12
    half(channel+0xc,512)
    assert not lower
    for transitional in (2,3):
        byte(link+0xb,transitional)
        assert call(0x277644,remote,1,channel,4)==19
        assert call(0x2027c0,channel)==0 and not lower and not events
    byte(link+0xb,1)
    assert call(0x277644,remote,1,channel,4)==2
    assert call(0x2027c0,channel)==1
    assert get(channel+0x64)==channel+0x64
    assert bytes(uc.mem_read(channel+0x5c,1))==b'\6'
    # Lower layer success is synthetic. Stock callback builds the event ABI.
    byte(channel+0x5c,1);call(0x203e4c,channel,0,2,0)
    uc.mem_write(data,bytes.fromhex('ff550200ee10'));put(packet+8,data);half(packet+0xc,6)
    byte(link+0xa,10)  # Suppress lower TX scheduling; inspect owned queue.
    assert call(0x277378,channel,packet)==2
    assert get(channel+0x64)==packet and get(packet+0x14)==channel
    # Receive uses the actual dispatcher, no borrowed pointer retained by test callback.
    uc.mem_write(rx,b'\x03\xef\x0d'+bytes.fromhex('ff550200ee10'))
    put(bt+0x1bc6fc,rx);call(0x203e4c,channel,0,5,0)
    assert events[-1][2]=='ff550200ee10'
    assert call(0x2772dc,channel,1)==0
    if not pending:
        assert call(0x1cca84,channel+0x64)==packet
        put(bt+0x1bc6f4,packet);call(0x203e4c,channel,0,6,0)
    assert call(0x277578,channel)==2
    assert bytes(uc.mem_read(channel+0x5c,1))==b'\4'
    # Real cleanup must drain queued send before close and clear table ownership.
    # An outstanding lower TX defers cleanup without freeing the channel.
    half(channel+0xa8,1)
    before=len(events)
    call(0x2038fc,0,bytes(uc.mem_read(channel+0x5e,1))[0],0,0)
    assert len(events)==before and call(0x2027c0,channel)==1
    half(channel+0xa8,0)
    call(0x2038fc,0,bytes(uc.mem_read(channel+0x5e,1))[0],0,0)
    assert [e[0] for e in events]==[2,5,6,4]
    assert events[-2][1]==(0x11 if pending else 0) and events[-2][3]==packet
    assert call(0x2027c0,channel)==0
    assert get(channel+0x64)==channel+0x64
    return {'pending_tx_at_close':pending,'events':events,'lower_stubs':lower,'scope':'synthetic existing link; radio/security/timing not executed'}

def local_address_copy(elf):
    """Execute stock successful Read_BD_ADDR completion with synthetic HCI bytes."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
    uc=Uc(UC_ARCH_ARM,UC_MODE_ARM);uc.mem_map(0x100000,0x400000)
    for va,off,n in elf.segments: uc.mem_write(va,elf.raw[off:off+n])
    bt,event,stop=0x2d5104,0x400000,0x410000
    uc.mem_write(0x2c1194,struct.pack('<I',bt))
    uc.mem_write(bt+0x273,b'\x04');uc.mem_write(bt+0x148,struct.pack('<I',1))
    raw=bytes.fromhex('665544332211');uc.mem_write(event,b'\0'*4+raw)
    copies=[]
    def hook(m,a,n,_):
        if a==0x1ccbfc: result=0
        elif a==0x116e80:
            dst,src,size=[m.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2)]
            copies.append((dst,src,size));m.mem_write(dst,bytes(m.mem_read(src,size)));result=dst
        elif 0x1d3c40<=a<0x1d4324:return
        else:raise ValueError('Unexpected address-copy execution: %#x'%a)
        m.reg_write(UC_ARM_REG_R0,result);m.reg_write(UC_ARM_REG_PC,m.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE,hook)
    for reg,value in [(UC_ARM_REG_R0,14),(UC_ARM_REG_R2,event),
                      (UC_ARM_REG_SP,0x420000),(UC_ARM_REG_LR,stop)]:uc.reg_write(reg,value)
    uc.emu_start(0x1d3c40,stop,count=10000,timeout=1000000)
    assert uc.reg_read(UC_ARM_REG_PC)==stop
    assert copies==[(bt+0x1b4c,event+4,6)]
    assert bytes(uc.mem_read(bt+0x1b4c,6))==raw
    return {'local_address_copy':'stock HCI event bytes -> bt+0x1b4c unchanged',
            'scope':'synthetic event; no live controller address observed'}

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('btstack',type=Path)
    elf=SavedELF(parser.parse_args().btstack,BT_STACK_HASH)
    print(json.dumps([run(elf,pending) for pending in (False,True)]+[local_address_copy(elf)],indent=2))
