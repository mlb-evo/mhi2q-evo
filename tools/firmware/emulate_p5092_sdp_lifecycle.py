#!/usr/bin/env python3
"""Synthetic stock SDP submit/response/disconnect paths; no OS or radio execution."""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH
from tools.firmware.emulate_p5092_sdp_query import CODE as VALIDATOR_CODE, query


def scenario(elf, kind):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
    code = list(VALIDATOR_CODE) + [(0x1d0d88, 0x1d0f40), (0x1cca50, 0x1ccb00),
            (0x1cf908, 0x1cf9dc), (0x1cfae4, 0x1cfd3c), (0x1cfd3c, 0x1cff58),
            (0x1cff58, 0x1d033c)]
    callbacks, timers, disconnects = [], [], []
    callback, stop = 0x7001000, 0x7000000
    queued = 0x5000100
    stubs = (0x27a2ac, 0x27a220, 0x1ccbfc, 0x1cf9dc, 0x1e5090,
             0x1e4d5c, 0x1d18f0, 0x201cfc, callback)
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    pages = set()
    for start, end in code + [(a, a+4) for a in stubs]:
        for page in range(start & ~4095, (end+4095) & ~4095, 4096):
            if page not in pages:
                uc.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC); pages.add(page)
        if start != callback: uc.mem_write(start, elf.read(start, end-start))
    for address, size in ((0x2c1000, 4096), (0x2d5000, 0x1c0000),
                          (0x5000000, 0x5000), (0x6000000, 0x10000)):
        uc.mem_map(address, size, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(stop, 4096, UC_PROT_READ | UC_PROT_EXEC)
    bt, own, payload, remote, pdu, event = 0x2d5104, 0x5000000, 0x5001000, 0x5002000, 0x5003000, 0x5004000
    def put(a, *v): uc.mem_write(a, struct.pack('<'+'I'*len(v), *v))
    def get(a): return struct.unpack('<I', uc.mem_read(a,4))[0]
    put(0x2c1194, bt); put(0x2c1770, 0x1cf908)
    uc.mem_write(payload, query()); put(own+8, remote); uc.mem_write(own+0xc,b'\6')
    put(own+0x10,payload); uc.mem_write(own+0x14,struct.pack('<H',len(query())))
    put(own+0x18,callback); uc.mem_write(own+0xc0,b'UNCHANGED')
    uc.mem_write(remote+0xc,b'\1'); uc.mem_write(remote+0x26,b'\3')
    put(remote+0x1b8,remote+0x1b8,remote+0x1b8)
    depth = [0]
    def instruction(machine, address, size, unused):
        r0,r1,r2 = (machine.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2))
        result = 0
        if address == 0x27a2ac: depth[0] += 1
        elif address == 0x27a220:
            depth[0] -= 1
            if depth[0] < 0: raise ValueError('Unbalanced unlock')
        elif address == 0x1ccbfc: pass  # Trace disabled.
        elif address == 0x1cf9dc:
            if r0 != remote: raise ValueError('Wrong L2CAP remote')
            result=2
        elif address == 0x1e5090: timers.append((r0,r1,r2))
        elif address == 0x201cfc: disconnects.append(r0)
        elif address == 0x1d18f0: result=remote  # Synthetic disconnect lookup.
        elif address == 0x1e4d5c: pass  # Timer cancel / subsequent queue scheduling.
        elif address == callback:
            if get(remote+0x22c) != 0 or get(r0+8) not in (own, queued): raise ValueError('Callback ownership mismatch')
            ev,status = bytes(machine.mem_read(r0,2))
            completed = get(r0+8)
            n=struct.unpack('<H',machine.mem_read(completed+0x34,2))[0]
            response=bytes(machine.mem_read(get(completed+0x30),n)) if ev==0x46 and n else b''
            callbacks.append({'event':ev,'status':status,'response':response.hex(),
                              'error':struct.unpack('<H',machine.mem_read(completed+0x2e,2))[0]})
        elif any(a<=address and address+size<=z for a,z in code): return
        else: raise ValueError('Unexpected execution: %#x' % address)
        machine.reg_write(UC_ARM_REG_R0,result)
        machine.reg_write(UC_ARM_REG_PC,machine.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE,instruction)
    def call(address,*args):
        for reg,value in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2),args): uc.reg_write(reg,value)
        uc.reg_write(UC_ARM_REG_LR,stop); uc.reg_write(UC_ARM_REG_SP,0x6008000)
        uc.emu_start(address,stop,count=20000,timeout=1000000)
        if uc.reg_read(UC_ARM_REG_PC)!=stop or depth[0]: raise ValueError('Unbalanced or unfinished call')
        if bytes(uc.mem_read(own+0xc0,9))!=b'UNCHANGED': raise ValueError('Query storage overflow')
        return uc.reg_read(UC_ARM_REG_R0)
    if call(0x1d0d88,own,0)!=2 or get(remote+0x22c)!=own: raise ValueError('Submit failed')
    if timers!=[(own+0x98,10000,1)] or get(own+0xa0)!=remote or get(own+0xa4)!=0x1cf908:
        raise ValueError('Timer layout mismatch')
    if kind in ('queued_response', 'queued_disconnect'):
        put(queued+8, remote)
        uc.mem_write(queued+0xc, b'\6')
        put(queued+0x10, payload)
        uc.mem_write(queued+0x14, struct.pack('<H', len(query())))
        put(queued+0x18, callback)
        if call(0x1d0d88, queued, 0) != 2:
            raise ValueError('Second query not accepted')
        if get(remote+0x22c) != own or len(timers) != 1:
            raise ValueError('Queued query disturbed active query/timer')
        if get(remote+0x1b8) != queued or get(remote+0x1bc) != queued:
            raise ValueError('Second query not linked in native pending queue')
    if kind=='timeout_disconnect':
        call(0x1cf908,own+0x98)
        if len(disconnects)!=1 or callbacks or get(remote+0x22c)!=own:
            raise ValueError('Timer incorrectly treated as query release')
        uc.mem_write(event,b'\4'); put(event+4,remote)
        call(0x1d00c4,1,event)
        if callbacks[0]['event']!=0x48: raise ValueError('Missing failure callback')
    elif kind == 'queued_disconnect':
        uc.mem_write(remote+0x26, b'\4')  # ACL remote is no longer connected.
        uc.mem_write(event, b'\4')
        put(event+4, remote)
        call(0x1d00c4, 1, event)
        if len(callbacks) != 2 or any(c['event'] != 0x48 for c in callbacks):
            raise ValueError('Disconnect must fail both active and queued queries: %r' % callbacks)
        if get(remote+0x22c) or get(remote+0x1b8) != remote+0x1b8:
            raise ValueError('Disconnect did not retire native query ownership')
    else:
        body = bytes.fromhex('0002350000')
        raw = b'\7\x12\x34'+struct.pack('>H',len(body))+body
        if kind=='server_error': raw=b'\1\x12\x34\0\2\0\3'
        if kind=='malformed_length': raw=raw[:3]+b'\0\xff'+raw[5:]
        uc.mem_write(remote+0x228,b'\x34\x12'); uc.mem_write(pdu,raw)
        call(0x1cffc4,remote,len(raw),pdu)
        expected={'response':0x46,'server_error':0x47,'malformed_length':0x48,'queued_response':0x46}[kind]
        if len(callbacks)!=1 or callbacks[0]['event']!=expected: raise ValueError('Unexpected callback')
        if kind in ('response', 'queued_response') and callbacks[0]['response']!=body.hex(): raise ValueError('Response copy ABI mismatch')
    if kind == 'queued_response':
        if get(remote+0x22c) != queued or len(timers) != 2:
            raise ValueError('Native completion did not start the queued query')
        if get(remote+0x1b8) != remote+0x1b8 or get(remote+0x1bc) != remote+0x1b8:
            raise ValueError('Pending queue not drained')
        uc.mem_write(remote+0x228, b'\x34\x12')
        call(0x1cffc4, remote, len(raw), pdu)
        if len(callbacks) != 2 or get(remote+0x22c):
            raise ValueError('Queued query did not complete independently')
    return {'case':kind,'callbacks':callbacks,'timer_interval_argument':10000}


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('btstack',type=Path)
    elf=SavedELF(parser.parse_args().btstack,BT_STACK_HASH)
    print(json.dumps({'sha256':elf.sha256,
        'cases':[scenario(elf,k) for k in ('response','server_error','malformed_length','timeout_disconnect','queued_response','queued_disconnect')],
        'scope':'Synthetic memory; mutex, L2CAP, timer mocked; native queue scheduling executes. No radio or OS.'},indent=2))
