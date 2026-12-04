#!/usr/bin/env python3
"""Host-only verification of selected P5092 RFCOMM ownership instructions."""
import argparse
import json
from pathlib import Path
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH, expect_words


def inspect(path):
    elf = SavedELF(path, BT_STACK_HASH)
    expect_words(elf, {
        0x24e078: 0xe1c340bc,  # packet length +0xc
        0x24e080: 0xe5835008,  # data pointer +8
        0x24e088: 0xe3500002,  # queued status
        0x24e150: 0xe1d530b2,  # completion status +2
        0x24e154: 0xe595100c,  # completion packet pointer +0xc
        0x204490: 0xe1d536b0,  # deregistration flags +0x60
        0x204494: 0xe3130001, 0x204498: 0x13a0000b,
        0x20397c: 0xe1d33ab8,  # lower-layer outstanding count
        0x203984: 0x1a000072,  # defer close while nonzero
        0x203a70: 0xe3a01011,  # queued packet completion status
        0x203a78: 0xe3a02006,  # packet handled event
        0x203ae4: 0xe3a02004,  # closed event after queue drain
        0x203bb4: 0xe3833c01,  # deferred close flag 0x100
        0x24280c: 0x1594300c,  # CM handler -> connection record
        0x242810: 0x1593402c,  # connection record -> remote object
        0x243758: 0xe3a0207c,  # registered CM handler storage size
        0x24377c: 0xe5856008,  # CM callback stored at +8
        0x24e698: 0xe5840168,  # SDP query +8 receives remote object
        0x24e980: 0xe1c723b6,  # attribute 4: ProtocolDescriptorList
        0x24e98c: 0xe1c723b8,  # protocol UUID 3: RFCOMM
        0x24e9d0: 0xe3530001,  # one-byte channel value
        0x24e9f4: 0x95c21210,  # bounded channel candidates
        0x24eac0: 0xe5d11210,  # selected channel passed to connect
        0x1dc9ac: 0xe3530001,  # SDK state <=1 gate
        0x1dcbd4: 0xe5c50021,  # no-match security defaults
        0x1dcbd8: 0xe585001c,
        0x1dcbe4: 0xe5c53020,
    })
    calls = {0x24dc68: 0x27a2ac, 0x24e084: 0x277378,
             0x24e098: 0x24d2a4, 0x24e164: 0x24d2a4,
             0x24e23c: 0x24d2c8, 0x24e208: 0x24d178,
             0x24e220: 0x2772dc, 0x24dd80: 0x277b34,
             0x277b84: 0x20443c, 0x24de48: 0x116e80}
    calls.update({0x203a48: 0x1cca84, 0x203a84: 0x203e4c,
                  0x203af0: 0x203e4c, 0x20dd08: 0x203e4c,
                  0x27762c: 0x203438, 0x2777d0: 0x2034b8})
    calls.update({0x24e32c: 0x2436f4, 0x243764: 0x1176cc,
                  0x2437ac: 0x1cca50, 0x24edd8: 0x2436ac,
                  0x2436e0: 0x243670, 0x243698: 0x243440,
                  0x2434d4: 0x1daa94, 0x2434f8: 0x1dd5b4,
                  0x242800: 0x2427ec, 0x24e690: 0x2427f0,
                  0x24e998: 0x1d0390, 0x24eaac: 0x2427f0,
                  0x24eac4: 0x277644, 0x24ec64: 0x24e680})
    calls.update({0x1cf938: 0x201cfc, 0x1cfd88: 0x1e4d5c,
                  0x243414: 0x242778, 0x243430: 0x1ccaa0})
    expect_words(elf, {0x1cff94: 0xe584122c,  # clear active slot before callback
                       0x1cffa0: 0xe12fff33,  # BLX callback
                       0x1d0074: 0xe5827030,  # borrowed response pointer
                       0x24e658: 0xe3a03007,  # pending abort state
                       0x24e65c: 0xe3a00002})
    for site, target in calls.items():
        if elf.arm_bl_target(site) != target:
            raise ValueError('Unexpected call at %#x' % site)
    descriptor = elf.read(0x2b48e0, 19)
    if descriptor.hex() != '35113503190100350519000308993503190008':
        raise ValueError('Unexpected OBEX protocol descriptor')
    return {'sha256': elf.sha256, 'elf_executed': False,
            'calls': {hex(a): hex(t) for a, t in calls.items()},
            'obex_protocol_descriptor': descriptor.hex(),
            'outbound': {'remote_object_accessor': '0x2427f0',
                         'cm_handler_register': '0x2436f4',
                         'sdp_query': '0x1d0d88',
                         'sdp_attribute_parser': '0x1d0390',
                         'security_no_match_defaults_exist': True},
            'scope': 'selected OBEX/RFCOMM paths; not complete adapter ABI'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('btstack', type=Path)
    args = parser.parse_args()
    try:
        result = inspect(args.btstack)
    except (OSError, ValueError) as exc:
        parser.exit(1, '%s\n' % exc)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
