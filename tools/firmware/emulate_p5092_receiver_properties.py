#!/usr/bin/env python3
"""Run the pinned stock DIO property fallback in Unicorn, with synthetic inputs.

No HU access. CFEqual is stubbed against the ten verified constant keys;
logging is disabled in synthetic globals. This does not run a real receiver.
"""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES

KEYS = {0x195f00:'model',0x195f38:'manufacturer',0x195f50:'bluetoothIDs',
        0x195f68:'rightHandDrive',0x195f8c:'nightMode',0x195fa0:'oemIconVisible',
        0x195fb8:'oemIcon',0x195fc8:'oemIconLabel',0x195fe0:'limitedUIElements',
        0x195ffc:'limitedUI'}

def run(elf,key):
    from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3
    from unicorn.arm_const import UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC
    for address,name in KEYS.items():
        if elf.string(address+8)!=name:raise ValueError('Unexpected CF constant')
    if key in KEYS.values():raise ValueError('This harness only tests fallback keys')
    uc=Uc(UC_ARCH_ARM,UC_MODE_ARM);uc.mem_map(0x100000,0x100000)
    for va,off,n in elf.segments:uc.mem_write(va,elf.raw[off:off+n])
    uc.mem_map(0x5000000,0x20000)
    context,prop,error,log,stack,stop=0x5000000,0x5001000,0x5002000,0x5003000,0x5010000,0x501f000
    def put(at,value):uc.mem_write(at,struct.pack('<I',value))
    put(0x1a67e0,log);put(0x1a65f0,log);put(log,100)
    uc.mem_write(log+0x38,struct.pack('<h',100));put(error,0x12345678);put(stack,error)
    comparisons=[]
    def hook(m,a,n,_):
        if a==0x1131c0:
            assert m.reg_read(UC_ARM_REG_R0)==prop
            at=m.reg_read(UC_ARM_REG_R1)
            if at not in KEYS:raise ValueError('Unexpected property comparator')
            comparisons.append(KEYS[at]);m.reg_write(UC_ARM_REG_R0,int(key==KEYS[at]))
            m.reg_write(UC_ARM_REG_PC,m.reg_read(UC_ARM_REG_LR))
        elif not 0x15fe0c<=a<0x160a10:raise ValueError('Unexpected execution: %#x'%a)
    uc.hook_add(UC_HOOK_CODE,hook)
    for reg,value in [(UC_ARM_REG_R0,context),(UC_ARM_REG_R1,0),(UC_ARM_REG_R2,prop),
                      (UC_ARM_REG_R3,0),(UC_ARM_REG_SP,stack),(UC_ARM_REG_LR,stop)]:uc.reg_write(reg,value)
    uc.emu_start(0x15fe0c,stop,count=10000,timeout=1000000)
    assert uc.reg_read(UC_ARM_REG_PC)==stop and uc.reg_read(UC_ARM_REG_R0)==0
    status=struct.unpack('<i',uc.mem_read(error,4))[0]
    assert status==-6714 and comparisons==list(KEYS.values())
    return {'key':key,'result':'NULL','status':status,'comparisons':comparisons}

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('dio',type=Path);a=p.parse_args()
    elf=SavedELF(a.dio,FILES['dio'][1])
    print(json.dumps({'sha256':elf.sha256,'results':[run(elf,k) for k in
        ('pk','publicKey','deviceID','port','interfaceName')],
        'scope':'stock owner callback fallback only; no live process or external hooks'},indent=2))
