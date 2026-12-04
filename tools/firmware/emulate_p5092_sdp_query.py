#!/usr/bin/env python3
"""Host-only ARM emulation of P5092's pure SDP query validator.

Requires unicorn==2.1.4. No HU, Bluetooth, system calls or function stubs.
Only four verified code ranges can execute; only synthetic stack is writable.
This validates query syntax, not the SDP client ABI or an iPhone response.
"""
import argparse
import json
from pathlib import Path
import struct

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH

IAP_UUID = bytes.fromhex('00000000decafadedecadeafdecacafe')
CODE = ((0x1d121c, 0x1d12f4), (0x1d1518, 0x1d16f0),
        (0x1d16f0, 0x1d18f0), (0x1cc98c, 0x1cc9bc))
STACK = 0x4000000
DATA = 0x5000000
STOP = 0x6000000


def query(uuid=IAP_UUID, attribute=4):
    if len(uuid) != 16 or not 0 <= attribute <= 65535:
        raise ValueError('Expected UUID128 and uint16 attribute')
    # ServiceSearchPattern, MaximumAttributeByteCount, AttributeIDList.
    # Continuation state is supplied separately by the SDK query object.
    return b'\x35\x11\x1c' + uuid + b'\x02\xa0\x35\x03\x09' + struct.pack('>H', attribute)


def validate(elf, payload):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_PROT_READ, UC_PROT_EXEC
    from unicorn import UC_PROT_WRITE, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    from unicorn.arm_const import UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC

    if not 1 <= len(payload) <= 512:
        raise ValueError('Bounded test payload required')
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    pages = set()
    for begin, end in CODE:
        for page in range(begin & ~4095, (end + 4095) & ~4095, 4096):
            if page not in pages:
                uc.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
                pages.add(page)
        uc.mem_write(begin, elf.read(begin, end - begin))
    uc.mem_map(STACK, 0x10000, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(DATA, 4096, UC_PROT_READ)
    uc.mem_map(STOP, 4096, UC_PROT_READ | UC_PROT_EXEC)
    uc.mem_write(DATA, payload)
    # SDK mode=FIRST: state buffer starts at 0, allocated continuation size=1.
    uc.mem_write(DATA + 1024, b'\0' * 17)
    sp = STACK + 0x8000
    uc.mem_write(sp, struct.pack('<II', 1, 0))
    for reg, value in ((UC_ARM_REG_R0, 6), (UC_ARM_REG_R1, DATA),
                       (UC_ARM_REG_R2, len(payload)), (UC_ARM_REG_R3, DATA + 1024),
                       (UC_ARM_REG_SP, sp), (UC_ARM_REG_LR, STOP)):
        uc.reg_write(reg, value)
    count = [0]

    def instruction(machine, address, size, _):
        if not any(a <= address and address + size <= b for a, b in CODE):
            raise ValueError('Execution left pure validator: %#x' % address)
        count[0] += 1

    uc.hook_add(UC_HOOK_CODE, instruction)
    uc.emu_start(0x1d16f0, STOP, timeout=1000000, count=10000)
    if uc.reg_read(UC_ARM_REG_PC) != STOP:
        raise ValueError('Validator did not return within budget')
    return {'accepted': uc.reg_read(UC_ARM_REG_R0), 'instructions': count[0]}


def inspect(path):
    elf = SavedELF(path, BT_STACK_HASH)
    candidate = query()
    stock = elf.read(0x2c1c74, 12)
    if stock.hex() != '350319111f02a03503090009':
        raise ValueError('Unexpected stock query')
    cases = [('stock_hfp', stock, 1), ('iap_uuid128_attribute4', candidate, 1),
             ('truncated_attribute', candidate[:-1], 0),
             ('uuid_wrong_type', candidate[:2] + b'\x14' + candidate[3:], 0),
             ('bad_sequence_length', b'\x35\x10' + candidate[2:], 0),
             ('max_attribute_bytes_too_small', candidate[:19] + b'\0\x06' + candidate[21:], 0)]
    results = []
    for name, payload, expected in cases:
        result = validate(elf, payload)
        if result['accepted'] != expected:
            raise ValueError('%s: expected %d, got %s' % (name, expected, result))
        results.append({'case': name, **result})
    return {'sha256': elf.sha256, 'candidate_hex': candidate.hex(), 'cases': results,
            'scope': 'Pure stock validator emulation; no Bluetooth or firmware process executed'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('btstack', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.btstack), indent=2))
