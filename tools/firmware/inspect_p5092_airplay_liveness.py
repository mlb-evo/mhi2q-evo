#!/usr/bin/env python3
"""Hash-pinned P5092 AirPlay liveness boundaries; saved ELF only, no HU access."""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_loader import plt_import
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES
from tools.firmware.inspect_p5092_bt_handoff import relocation_symbol

# Offsets are evidence for this exact firmware, not a new protocol contract.
GOT_VA = 0xb8d40
PERIOD_TASKS_VA = 0x25ec8
NS_PER_SECOND = 1000000000


def inspect(path):
    elf = SavedELF(path, EXPECTED_SHA256)
    expect_words(elf, {
        0x206e4: 0xe3a0301e, 0x206e8: 0xe58831c8,
        0x21e68: 0xe58401c8, 0x21ecc: 0xe3500000,
        0x21ed0: 0xcaffffea, 0x21e78: 0xe3a0301e,
        0x29898: 0xe59621c8, 0x298ec: 0xe5842200, 0x298f0: 0xe5843204,
        0x25f04: 0xe59431e8, 0x25f08: 0xe1530002,
        0x25f3c: 0xe59421f0, 0x25f44: 0xe1520001,
        0x25f1c: 0xe5848218, 0x25f2c: 0xe58481f8,
        0x25f7c: 0xe5943204, 0x25f8c: 0xe5943200,
        0x25fa8: 0xe59f21f8, 0x25fc0: 0xe2822f53,
        0x303d4: 0x159321f0, 0x303dc: 0x12822001, 0x303e0: 0x158321f0,
        0x243e4: 0xe59321c8,
        0x2b178: 0xe30c2a00, 0x2b17c: 0xe3432b9a,
        0x2b1f8: 0xe1cd04f0, 0x2b2b8: 0xe58dc0d0,
        0x2b4b8: 0x8a000003, 0x2b4c8: 0x9affffbe,
        0x2b804: 0xe1cd04f0,
        0x31658: 0xe3a01007, 0x31660: 0xe3a02005,
        0x7c6f4: 0xe58da034, 0x7c6f8: 0xe1a0a08a,
        0x7c75c: 0xe58da034, 0x7c7dc: 0xe58dc034,
        0x26454: 0xe352000b, 0x26458: 0x9a00005a,
        0x26474: 0xe58325c8, 0x2647c: 0xe58345d0,
        0x26538: 0xe1c3e0ba,
        0x26cf4: 0xe2777001, 0x26d80: 0xe5834000,
        0x26dbc: 0xe7864005, 0x30b5c: 0xe58930f4,
    })
    calls = {
        0x25efc: 'UpTicks', 0x25fcc: 'AirPlayReceiverServerControl',
        0x25fdc: 'dispatch_source_cancel', 0x25fe4: 'dispatch_release',
        0x258e8: 'dispatch_source_set_event_handler_f',
        0x25910: 'dispatch_source_set_timer',
        0x21e64: 'AirPlaySettings_GetInt64',
        0x243e8: 'AirPlayReceiverSessionScreen_ProcessFrames',
        0x2b2f8: 'select', 0x2b4a0: 'UpTicks', 0x2b800: 'UpTicks',
        0x31670: 'SocketSetKeepAlive', 0x22200: 'AirTunesServer_FailureOccurred',
        0x2e7bc: 'HTTPConnectionStop', 0x2ec48: 'AirPlayReceiverSessionTearDown',
        0x26408: 'RTPJitterBufferGetFreeNode', 0x26444: 'SocketRecvFrom',
        0x2653c: 'Swap16Mem', 0x26548: 'RTPJitterBufferPutBusyNode',
        0x26568: 'RTPJitterBufferPutFreeNode', 0x27820: 'RTPJitterBufferInit',
        0x20510: 'AirTunesServer_EnsureDeleted',
        0x26bdc: 'AirPlayReceiverSessionPlatformControl',
        0x26db4: 'AirTunesClock_Finalize',
        0x26dc8: 'dispatch_source_cancel', 0x26dd0: 'dispatch_release',
        0x6bae4: 'HTTPConnectionStop', 0x698fc: 'AsyncConnection_Release',
    }
    for site, name in calls.items():
        if plt_import(elf, elf.arm_bl_target(site)) != name:
            raise ValueError('Unexpected call at %#x' % site)
    base = 0x25ed8 + 8 + elf.word(0x261a0)
    command_va = (base + elf.word(0x261a8) + 0x14c) & 0xffffffff
    if elf.string(command_va + 8) != 'sessionDied':
        raise ValueError('Unexpected watchdog command')
    base = 0x21ce0 + 8 + elf.word(0x220a8)
    key_va = (base + elf.word(0x220ac) + 0x1f4) & 0xffffffff
    if elf.string(key_va + 8) != 'timeoutDataSecs':
        raise ValueError('Unexpected data timeout key')
    if (GOT_VA + elf.word(0x25cf4)) & 0xffffffff != PERIOD_TASKS_VA:
        raise ValueError('Unexpected periodic timer callback')
    constants = {name: struct.unpack('<Q', elf.read(va, 8))[0] for name, va in (
        ('period_ns', 0x25cb0), ('idle_log_interval_ns', 0x29ab0),
        ('auxiliary_interval_ns', 0x29ab8))}
    if constants['period_ns'] != 250000000 or constants['idle_log_interval_ns'] != 10 * NS_PER_SECOND:
        raise ValueError('Unexpected timer intervals')
    # Exhaustive candidate scan for this particular ARM STR addressing mode.
    # Not a proof against aliases, indexed stores, bulk copies or external code.
    direct_stores = {}
    for va in range(0x1b950, 0x1b950 + 0x815a4, 4):
        word = elf.word(va)
        if word & 0x0ff00000 == 0x05800000 and word & 0xfff in (0x1e8, 0x1f0):
            direct_stores[va] = word
    expected_stores = {
        0x29dfc: 0xe58031f0, 0x2a338: 0xe58431e8, 0x2b0ac: 0xe58431e8,
        0x303e0: 0x158321f0, 0x46bcc: 0xe58de1e8, 0x47dc8: 0xe58de1e8,
        0x8d508: 0xe58d01f0, 0x901c0: 0xe58d81e8, 0x901e8: 0xe58d71f0,
    }
    if direct_stores != expected_stores:
        raise ValueError('Unexpected direct counter-offset store candidates')
    return {
        'sha256': elf.sha256,
        'default_timeout_data_secs': 30,
        'positive_setting_override': 'timeoutDataSecs; nonpositive/error falls back to 30',
        'session_watchdog': {
            'entry_va': hex(PERIOD_TASKS_VA), **constants,
            'counter_offsets': {'rxCount': '0x1e8', 'lastRxCount': '0x1ec',
                                'activityCount': '0x1f0', 'lastActivityCount': '0x1f4'},
            'idle_since_offset': '0x1f8', 'timeout_ns_offset': '0x200',
            'condition': 'both counters unchanged AND elapsed > timeoutDataSecs * 1e9',
            'control_activity_increment_va': '0x303d4..0x303e0',
            'expiry_command': 'sessionDied', 'expiry_command_cfstr_va': hex(command_va),
            'timer_cancel_va': '0x25fdc', 'delegate_call_va': '0x26000',
            'server_failure_va': '0x22200',
            'connection_stop_va': '0x2e7bc', 'session_teardown_va': '0x2ec48',
        },
        'screen_watchdog': {
            'entry_va': '0x2b154', 'timeout_from_server_va': '0x243e4',
            'select_wait_us': 100000, 'last_frame_on_stack': 'sp+0x40 (after prologue)',
            'condition': 'select timeout AND elapsed since processed frame > timeoutDataSecs * 1e9',
            'refresh_va': '0x2b800..0x2b804', 'refresh_opcodes': [0, 1, 2, 4, 5],
            'expiry_compare_va': '0x2b4a0..0x2b4c8', 'return_status': -6722,
            'scope': 'ProcessFrames returns; _ScreenThread stops screen session and deletes NetSocket',
        },
        'control_tcp_keepalive': {
            'call_va': '0x31670', 'arguments': [7, 5],
            'first_probe_idle_secs': 7, 'requested_probe_interval_secs': 7,
            'requested_probe_count': 5,
            'implementation': 'SO_KEEPALIVE/TCP_KEEPALIVE on socket; QNX KEEPINTVL/KEEPCNT via sysctl',
            'scope': 'requested settings; actual OS outcome/timing is not demonstrated',
        },
        'verified_calls': {hex(site): name for site, name in calls.items()},
        'session_control_reactions': {
            'full_teardown': '0x26b60: closes media/event/timing, finalizes clock, cancels timer, done=true',
            'stream_teardown': 'types 100/101/110: selected stream only, done=false, session timer retained',
            'request_teardown': '0x30b10: releases attached session when done; no direct HTTPConnectionStop',
            'control_read_error': '0x6bae4: HTTPConnectionStop; EWOULDBLOCK resumes reading',
            'event_client_error': '0x698dc: failed state, cancel sources, fail queued completions; no local retry',
            'stop_server': '0x204e0 -> 0x20510: AirTunesServer_EnsureDeleted',
        },
        'media_counter_evidence': {
            'audio_thread_va': '0x261c4', 'audio_context_offsets': ['0x2d0', '0xb50'],
            'queue_offset_in_context': '0x20',
            'audio_result': 'Main/alt receive loop and jitter queue do not increment session counters in emulated cases.',
            'direct_str_candidates': {hex(va): hex(word) for va, word in direct_stores.items()},
            'candidate_classification': {
                '0x29dfc': 'ScreenSetDelegate: separate screen object, delegate offset 0x1f0',
                '0x2a338': 'Screen_StopSession: close command fd then store -1 at screen+0x1e8',
                '0x2b0ac': 'screen object creation: initialize command fd to -1',
                '0x303e0': 'control request: session activityCount increment',
                'others': 'stack-relative STRs; not session fields',
            },
            'scan_scope': 'All .text words; positive immediate preindexed word STR at offsets 0x1e8/0x1f0 only.',
        },
        'limitations': [
            'Static exact-build evidence; no HU connection or hardware validation.',
            'No rxCount producer found; audio receive/queue tested, but absence of all indirect/external writes is not proven.',
            'Screen refresh does not itself demonstrate an increment of session activityCount.',
            'No obligation/cadence for phone feedback or low-power keepalive is established.',
        ],
    }


def inspect_owner(path):
    """Verify the stock session delegate -> owner run-loop stop boundaries."""
    elf = SavedELF(path, FILES['dio'][1])
    expect_words(elf, {
        0x157a48: 0xe58d900c,  # finalized callback in delegate
        0x1226d0: 0xe12fff33, 0x12271c: 0xe12fff33,
        0x1a4a28: 0x154b84, 0x154b84: 0xe24000ac,
        0x154bd8: 0xe3a01008, 0x154bf4: 0xebffffb3,
        0x154b10: 0xe12fff33, 0x1a4830: 0x158918,
        0x15c724: 0xe585300c,
    })
    callback = relocation_symbol(elf, 0x1a5dc0 + 0xa64)
    if callback != (21, '_ZN3dio11CDIOManager26s_sessionFinalizedCallbackEP29AirPlayReceiverSessionPrivatePv'):
        raise ValueError('Unexpected session finalized delegate relocation')
    calls = {
        0x157ac8: 'AirPlayReceiverSessionSetDelegate',
        0x158964: 'CFRunLoopGetMain', 0x158968: 'CFRunLoopStop',
        0x15c6d4: 'AirPlayReceiverServerControl', 0x15c6ec: 'CFRunLoopRun',
        0x15c708: 'AirPlayReceiverServerControl', 0x15c718: 'CFRelease',
    }
    for site, name in calls.items():
        if plt_import(elf, elf.arm_bl_target(site)) != name:
            raise ValueError('Unexpected owner call at %#x' % site)
    for va, value in ((0x195f10, 'startServer'), (0x195f24, 'stopServer')):
        if elf.string(va + 8) != value:
            raise ValueError('Unexpected owner server command')
    return {
        'sha256': elf.sha256,
        'delegate': '0x1579f4 installs s_sessionFinalizedCallback (0x1580d8)',
        'event_route': 'proxy -> SessionFinalized event -> listener vtable+0x40 -> 0x154b8c',
        'stop_route': '0x154bf4 -> signalStopAirPlayMainThread -> virtual stop (0x158918) -> CFRunLoopStop',
        'run_loop_exit': '0x15c708: stopServer; 0x15c718: release server',
        'verified_calls': {hex(site): name for site, name in calls.items()},
        'scope': 'Static owner route; no local restart loop in reviewed main-thread run. Higher-level restart policy not proven.',
    }


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('binary', type=Path)
    p.add_argument('--dio', type=Path, help='Optional saved dio_manager owner lifecycle')
    args = p.parse_args()
    report = inspect(args.binary)
    if args.dio:
        report['stock_owner'] = inspect_owner(args.dio)
    print(json.dumps(report, indent=2))
