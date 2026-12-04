#!/usr/bin/env python3
"""Pin locally reviewed SI manager paths; never executes firmware or uses HU IPC.

This evidence report is not a hook ABI or a deployment readiness check.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import COMM_HASH, DynamicELF


SITES = {
    0x1bfc84: 0x13e7a0,  # Creator override, primary vptr slot +0xc
    0x13e7a0: 0xe59030fc,  # Creator controller pointer
    0x13e7c0: 0xe5802108,  # inDispatch flag set before main event
    0x13e7d8: 0xe5953110,  # internal tail count after main event
    0x13e824: 0xe5853110,  # remove internal event before executing
    0x13e854: 0xe5853108,  # inDispatch cleared only after tail
    0x1830b8: 0xebff88b0,  # DSI connect -> integrator connect
    0x1653a4: 0xe593301c,  # current state virtual connect slot
    0x16a18c: 0xe5d3326a,  # unconditional USB table read in app context
    0x16a254: 0xe5d7326a,  # second unconditional USB table read
    0x185cf4: 0xe585c4ec,  # setup retries from app info +0x60
    0x185d04: 0xe585e4f0,  # runtime retries from app info +0x64
    0x187d3c: 0xeaffb244,  # Running initialized job -> stock service

    0x169974: 0xe59021b8,  # remove: vector count
    0x1699e0: 0xe7907104,  # retained allocation
    0x1699f4: 0xe4803008,  # restore default numeric ID, then payload
    0x1699f8: 0xebffffb0,  # copy default payload
    0x1699fc: 0xe59601b8,
    0x169a04: 0xe58601b8,  # decrement count
    0x169a38: 0xe7827100,  # recycle allocation after shifting pointers
    0x17cf60: 0xebffb283,  # remove from data proxy
    0x17cf70: 0xebfec260,  # emit internal removal event
    0x1807d0: 0xebff92dc,  # DSI -> integrator disconnect
    0x165350: 0xe5c0466c,  # disconnect clears integrator flag
    0x165368: 0xe5933020,  # current state virtual disconnect slot
    0x187dd8: 0xe59534e8,  # Running: active numeric device ID
    0x187de0: 0xe59574dc,  # Running: internal app state
    0x187de8: 0xe1530001,  # compare requested vs current device
    0x187e7c: 0xe5c52560,  # teardown flag write
    0x187f38: 0xebffdf3e,  # route to stock lifecycle owner
    0x1837d8: 0xe59270c0,  # list filtering uses payload field
    0x1837dc: 0xe3570002,
    0x1837e0: 0x13570000,
    0x183900: 0xe5883000,  # DSI numeric device ID
    0x183960: 0xe593001c,  # payload +0x14 -> SmartphoneType conversion
    0x1839d0: 0xe5930018,  # payload +0x18 -> connection method conversion
    0x183278: 0xe58740b4,  # publication's last reported state
    0x16ed0c: 0xebffeaeb,  # add copies payload only for a new numeric ID
    0x16ed30: 0xe59f3190,  # existing ID goes to logging/return
    0x12d950: 0xe5806020,  # inserted event second payload argument
    0x12d95c: 0xe580501c,  # inserted event numeric device ID
    0x12d964: 0xea004809,  # tail call mediator enqueueEvent
    0x13f2d0: 0xebff580e,  # mediator -> comm::ActiveObject::enque
}

CALLS = {
    0x1882e8: 0x185bd4,
    0x1830b8: 0x165380,
    0x17cf60: 0x169974,
    0x17cf70: 0x12d8f8,
    0x1807d0: 0x165348,
    0x187f38: 0x17fc38,
    0x16ed0c: 0x1698c0,
}

COMM_DISPATCH = '_ZN4comm12ActiveObject13dispatchEventERKN4util9SharedPtrINS_17ActiveObjectEventENS1_20SharedPtrDefaultBaseEEE'
COMM_ENQUEUE = '_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_20SharedPtrDefaultBaseEEEb'


def inspect(si_path, comm_path):
    si = SavedELF(si_path, SI_HASH)
    comm = SavedELF(comm_path, COMM_HASH)
    for address, expected in SITES.items():
        if si.word(address) != expected:
            raise ValueError('Unexpected SI instruction at %#x' % address)
    for address, target in CALLS.items():
        if si.arm_bl_target(address) != target:
            raise ValueError('Unexpected SI call at %#x' % address)
    dynamic = DynamicELF(comm)
    dispatch = dynamic.symbol(COMM_DISPATCH)
    enqueue = dynamic.symbol(COMM_ENQUEUE)
    if (dispatch['value'], dispatch['size']) != (0x4d828, 28):
        raise ValueError('Unsupported COMM dispatch')
    # dispatch loads SharedPtr+4 and invokes event's virtual slot +8.
    dispatch_words = (0xe5913004, 0xe92d4010, 0xe1a00003,
                      0xe5933000, 0xe5933008, 0xe12fff33, 0xe8bd8010)
    for index, expected in enumerate(dispatch_words):
        if comm.word(dispatch['value'] + index * 4) != expected:
            raise ValueError('Unexpected COMM dispatch instruction')
    if (enqueue['value'], enqueue['size']) != (0x4e7c4, 504):
        raise ValueError('Unsupported COMM enqueue')
    # State this explicitly: public DSI publication is not an internal transition.
    return {
        'sha256': {'si': si.sha256, 'comm': comm.sha256},
        'static_si_sites': len(SITES),
        'removal': {'function': '0x169974', 'notification': '0x12d8f8',
                    'recycles_entry_allocation': True,
                    'active_removal_has_additional_deferred_branches': True},
        'mmi_disconnect': {'dsi': '0x180754', 'integrator': '0x165348',
                           'state_virtual_slot': '0x20', 'running': '0x187dc0'},
        'queue': {'inserted_event_builder': '0x12d930',
                  'mediator_enqueue_event': '0x13f990',
                  'mediator_enqueue_single': '0x13f21c',
                  'comm_enqueue': hex(enqueue['value']),
                  'comm_dispatch': hex(dispatch['value']),
                  'si_creator_dispatch': '0x13e7a0',
                  'si_internal_tail_follows_main_event': True,
                  'event_execute_virtual_slot': '0x8'},
        'list': {'entry_bytes': '0xd0', 'numeric_id_offset': '0x0',
                 'payload_offset': '0x8', 'count_in_proxy': '0x1b8',
                 'pointers_in_proxy': '0x1c0',
                 'payload_list_filter_offset': '0xc0'},
        'deployment_ready': False,
        'unresolved': [
            'complete wireless ownership transitions and USB arbitration',
            'runtime binding of owned events and complete Creator dispatch boundary',
            'CarPlay-only canonical ID interception and persisted numeric ID lookup',
            'first-session serial equivalence beyond the verified Pavel phone',
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    parser.add_argument('libcomm', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.smartphone_integrator, args.libcomm), indent=2))


if __name__ == '__main__':
    main()
