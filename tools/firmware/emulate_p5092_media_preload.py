"""Exercise the compiled candidate's constructor and hooks in synthetic ARM memory."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_fileplayer_seek import inspect, MEDIA_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def symbols(elf):
    offset = struct.unpack_from('<I', elf.raw, 32)[0]
    step, count = struct.unpack_from('<HH', elf.raw, 46)
    sections = [struct.unpack_from('<10I', elf.raw, offset + i * step) for i in range(count)]
    result = {}
    for section in sections:
        if section[1] != 2:
            continue
        strings = sections[section[6]]
        names = elf.raw[strings[4]:strings[4] + strings[5]]
        for at in range(section[4], section[4] + section[5], 16):
            name, value, _, _, _, defined = struct.unpack_from('<IIIBBH', elf.raw, at)
            if defined:
                result[names[name:].split(b'\0')[0].decode()] = value
    return result


def emulate(media_path, preload_path):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR,
                                   UC_ARM_REG_PC, UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC)
    inspect(media_path)
    media = SavedELF(media_path, MEDIA_SHA256)
    preload = SavedELF(preload_path, hashlib.sha256(preload_path.read_bytes()).hexdigest())
    dynamic, syms = DynamicELF(preload), symbols(preload)
    native_states = [s['value'] for s in DynamicELF(media).symbols
                     if s['name'].startswith('_ZTVN5media') and 'CFP' in s['name']
                     and 'Factory' not in s['name']]
    slots = [0x6cc008, 0x6cc0ac] + [value + 8 + 0x64 for value in native_states]
    base, pool = 0x6000000, 0x5000000
    reports = []
    for mode in ('accepted', 'log-unavailable', 'log-setter-failed', 'wrong-process', 'wrong-file', 'wrong-code', 'wrong-vtable',
                 'wrong-notify-slot', 'wrong-notify-code'):
        u = Uc(UC_ARCH_ARM, UC_MODE_ARM)

        def map_elf(elf, bias):
            phoff = struct.unpack_from('<I', elf.raw, 28)[0]
            phsize, phcount = struct.unpack_from('<HH', elf.raw, 42)
            loads = [struct.unpack_from('<8I', elf.raw, phoff + i * phsize)
                     for i in range(phcount)]
            loads = [p for p in loads if p[0] == 1]
            first = min(p[2] for p in loads) & ~4095
            last = (max(p[2] + p[5] for p in loads) + 4095) & ~4095
            u.mem_map(bias + first, last - first)
            for va, offset, size in elf.segments:
                u.mem_write(bias + va, elf.raw[offset:offset + size])
            return bias + first, bias + last

        map_elf(media, 0)
        module_first, module_last = map_elf(preload, base)
        u.mem_map(pool, 0x10000)
        externals = {}

        def external(name):
            if name not in externals:
                externals[name] = pool + 0xc000 + 4 * len(externals)
            return externals[name]

        rels = dict(dynamic.relocations)
        for offset in range(0, dynamic.tags.get(2, 0), 8):
            address, info = struct.unpack('<II', preload.read(dynamic.tags[23] + offset, 8))
            rels[address] = (info & 255, info >> 8)
        for address, (kind, index) in rels.items():
            symbol = dynamic.symbols[index]
            value = preload.word(address)
            if kind == 23:
                value += base
            elif kind in (2, 21, 22):
                target = base + symbol['value'] if symbol['section'] else external(symbol['name'])
                value = target + value if kind == 2 else target
            else:
                raise ValueError('Unsupported preload relocation %d' % kind)
            u.mem_write(base + address, struct.pack('<I', value & 0xffffffff))
        state, context, event, source, descriptor, implementation, wrapper = (
            pool + 0x800, pool + 0x1000, pool + 0x1200, pool + 0x2000,
            pool + 0x3000, pool + 0x3500, pool + 0x3600)
        bus, array, record, listener, vtable = (
            pool + 0x4000, pool + 0x4100, pool + 0x4200, pool + 0x4300, pool + 0x4400)
        stack, callback, stop = pool + 0x8000, pool + 0xf000, pool + 0xff00

        def put(address, *values):
            u.mem_write(address, struct.pack('<' + 'I' * len(values), *values))

        def word(address):
            return struct.unpack('<I', u.mem_read(address, 4))[0]

        def cstring(address):
            result = bytearray()
            for i in range(256):
                b = bytes(u.mem_read(address + i, 1))
                if b == b'\0':
                    return result.decode()
                result.extend(b)
            raise ValueError('Unterminated fixture string')

        held, allocations, observed, originals = [False], {}, [], []

        released, modes, submissions, drains = [], [], [], []
        queue, mode_event = pool + 0x5000, pool + 0x5100

        error_log, forwarded = [], []
        busy = [False]
        track, notification, history = pool + 0x5800, pool + 0x5c00, pool + 0x5d00

        def guard(uc, address, size, unused):
            a, b, c = (uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
            value = 0
            name = next((name for name, va in externals.items() if va == address), None)
            if address == base + syms['fp_media_image_matches']:
                if (cstring(a) != '/mnt/app/eso/bin/apps/media' or c != len(media.raw)
                        or bytes(uc.mem_read(b, 64)) != hashlib.sha512(media.raw).digest()):
                    raise ValueError('Wrong file identity inputs from constructor')
                value = int(mode != 'wrong-file')
            elif address == base + syms['cp_log_start']:
                expected = 2 if mode in ('log-unavailable', 'log-setter-failed') else 40
                if a != expected:
                    raise ValueError('Wrong constructor log sink')
            elif address == base + syms['cp_log_stop']:
                drains.append(True)
            elif address == base + syms['cp_log_printf']:
                if 'NotifyPlayError' in cstring(a):
                    if drains or held[0] or not forwarded or forwarded[-1][2] != c:
                        raise ValueError('Error log before forwarding or under lock')
                    error_log.append((b, c, uc.reg_read(UC_ARM_REG_R3)))
                elif 'cinemo_play' in cstring(a):
                    if drains or held[0]:
                        raise ValueError('Submission logged under lock or after shutdown')
                    submissions.append((b, c, uc.reg_read(UC_ARM_REG_R3)))
            elif address == base + syms['cp_log_puts']:
                pass
            elif name == 'open':
                if cstring(a) != '/tmp/carplay_media_hook.log':
                    raise ValueError('Unexpected constructor log path')
                value = 0xffffffff if mode == 'log-unavailable' else 40
            elif name == 'fcntl':
                if a != 40:
                    raise ValueError('Unexpected log descriptor')
                value = 0xffffffff if mode == 'log-setter-failed' else 7  # QNX setter success may be positive.
            elif name == 'close':
                if a != 40:
                    raise ValueError('Unexpected close descriptor')
            elif name == 'getpid':
                value = 123
            elif name == 'dlsym':
                native = {'_ZTVN5media18DSIMediaPlayerImplE': 0x6d5bc0,
                          '_ZTVN5media13tpAbstraction20CTPAbstractionCinemoE': 0x6cbff0}
                value = 0 if mode == 'wrong-process' else native.get(cstring(b), 0)
            elif name == 'memcmp':
                value = int(uc.mem_read(a, c) != uc.mem_read(b, c))
            elif name == 'memset':
                uc.mem_write(a, bytes([b & 255]) * c)
                value = a
            elif name == 'pthread_mutex_trylock' and busy[0]:
                value = 16
            elif name in ('pthread_mutex_lock', 'pthread_mutex_trylock'):
                if held[0]:
                    raise ValueError('Recursive hook mutex acquisition')
                held[0] = True
            elif name == 'pthread_mutex_unlock':
                if not held[0]:
                    raise ValueError('Unlock without hook mutex')
                held[0] = False
            elif name == 'memcpy' or address == 0x15f238:
                uc.mem_write(a, bytes(uc.mem_read(b, c)))
                value = a
            elif address == 0x1db334:
                value = track + 8  # event target, secondary listener at +0x1c
            elif address == 0x265a1c:
                if held[0]:
                    raise ValueError('NotifyPlayError forwarded under mutex')
                forwarded.append((a, b, c))
                return
            elif address == 0x5a2470:
                value = 0  # no internal command pending
            elif address == 0x15f7f0:
                if not held[0]:
                    raise ValueError('Capture outside mutex')
                token = pool + 0x9000 + len(allocations) * 16
                allocations[token] = [1, b]
                put(a, token, b)
            elif address == 0x15f400:
                if held[0] or c != 3:
                    raise ValueError('Fence string must be created outside mutex with stock encoding')
                text = cstring(b)
                if text != '0000000100000007':
                    raise ValueError('Wrong counter fence text: ' + text)
                token = pool + 0x9000 + len(allocations) * 16
                # The native constructor is doubled; retain its input in stable fixture memory.
                text_address = pool + 0xa000
                uc.mem_write(text_address, text.encode() + b'\0')
                allocations[token] = [1, text_address]
                put(a, token, text_address)
            elif address == 0x15f8b0:
                token, url = word(b), word(b + 4)
                if not held[0] or allocations[token][0] <= 0:
                    raise ValueError('Invalid reply retention')
                allocations[token][0] += 1
                put(a, token, url)
            elif address == 0x15f700:
                token = word(a)
                if token:
                    allocations[token][0] -= 1
                    if allocations[token][0] < 0:
                        raise ValueError('Double release')
                put(a, 0, 0)
            elif address == 0x268b28:
                if held[0]:
                    raise ValueError('Stock play invoked under hook mutex')
                originals.append((a, b, c))
                value = 0x11223344
            elif address == 0x5818c0:
                if held[0] or b != word(source + 0x384) or b not in (event, mode_event):
                    raise ValueError('Wrong event release or mutex still held')
                if sum(ref[0] for ref in allocations.values()) != 1:
                    raise ValueError('Event completed before reply string cleanup')
                released.append(b)
            elif address in (0x59eca4, 0x3248d0):
                pass  # Timer cancellation and queue diagnostics.
            elif address == callback + 4:
                modes.append((a, b, c))
            elif address == callback:
                string = word(uc.reg_read(UC_ARM_REG_SP))
                token, url = word(string), word(string + 4)
                identity = c | uc.reg_read(UC_ARM_REG_R3) << 32
                expected_refs = 1 if identity & 0xffffffff00000000 in (
                    0x4350465000000000, 0x4350465100000000) else 2
                if held[0] or allocations[token][0] != expected_refs:
                    raise ValueError('Reply must own a string reference outside mutex')
                observed.append((a, c | uc.reg_read(UC_ARM_REG_R3) << 32, url))
            elif (module_first <= address < module_last
                  or 0x1da6a0 <= address <= 0x1da764  # NotifyPlayError dispatch
                  or 0x265a14 <= address <= 0x265b38  # stock thunk and handler
                  or 0x26447c <= address <= 0x2644b0  # read previous error
                  or 0x26591c <= address <= 0x2659c8  # append to native history
                  or 0x2765c4 <= address <= 0x2765dc
                  or 0x324a70 <= address <= 0x324bd0  # queue pump
                  or 0x3247b4 <= address <= 0x324818
                  or 0x32431c <= address <= 0x324340
                  or 0x323bac <= address <= 0x323c20
                  or 0x33145c <= address <= 0x331464  # request completion
                  or 0x3254d0 <= address <= 0x325570
                  or 0x325208 <= address <= 0x325388
                  or 0x323d30 <= address <= 0x323d64  # setPlaybackMode
                  or 0x304008 <= address <= 0x304084
                  or 0x326070 <= address <= 0x326080
                  or 0x325f68 <= address <= 0x325fe4
                  or 0x33295c <= address <= 0x3329d4
                  or 0x323e1c <= address <= 0x323e50
                  or 0x3329d8 <= address <= 0x332a58):
                return
            else:
                raise ValueError('Unexpected preload dependency: %s at %#x' % (name, address))
            uc.reg_write(UC_ARM_REG_R0, value)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

        u.hook_add(UC_HOOK_CODE, guard)
        u.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
        u.reg_write(UC_ARM_REG_FPEXC, 1 << 30)

        def call(address, a=0, b=0, c=0):
            for register, value in ((UC_ARM_REG_R0, a), (UC_ARM_REG_R1, b), (UC_ARM_REG_R2, c),
                                    (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
                u.reg_write(register, value)
            u.emu_start(address, stop, count=50000)
            if u.reg_read(UC_ARM_REG_PC) != stop:
                raise ValueError('Preload execution exceeded instruction bound')
            return u.reg_read(UC_ARM_REG_R0)

        if mode == 'wrong-code':
            put(0x2765c4, 0)
        elif mode == 'wrong-notify-slot':
            put(slots[1], 0x265a1c)
        elif mode == 'wrong-notify-code':
            put(0x265a14, 0)
        elif mode == 'wrong-vtable':
            put(slots[-1], 0x330620)
        before = [word(slot) for slot in slots]
        call(base + syms['initialize'])
        after = [word(slot) for slot in slots]
        if len(drains) != int(mode != 'accepted'):
            raise ValueError('Unexpected constructor log lifetime')
        if mode not in ('accepted', 'log-unavailable', 'log-setter-failed'):
            if before != after:
                raise ValueError('Rejected image was partially patched')
            reports.append(mode)
            continue
        reports.append('constructor-log-' + mode)
        if (after[0] != base + syms['play'] or after[1] != base + syms['notify_play_error']
                or any(value != base + syms['fully_qualified_name'] for value in after[2:])):
            raise ValueError('Preload did not install all data slots')
        identity = 0x8000000100000007
        put(state, 0x6d3bf8)
        put(state + 12, context)
        put(context + 4, source + 0x80, bus, source)
        put(source + 0x300, state)
        put(source + 0x32c, 0)
        put(source + 0x590, wrapper)
        for address in (source + 0x578, source + 0x588, descriptor + 8, event + 16):
            u.mem_write(address, struct.pack('<Q', identity))
        put(wrapper + 4, implementation)
        put(implementation, 0x6cbff8)
        put(bus + 8, 1)
        put(bus + 16, array)
        put(array, record)
        put(record, 123, listener)
        put(listener, vtable)
        put(vtable + 0x54, callback)
        put(0x6ebca0, pool + 0x5200)
        put(pool + 0x5238, 9)
        put(event + 8, 5, 123)
        put(mode_event + 8, 1, 123, 0)
        put(vtable + 0x1c, callback + 4)
        put(source + 0x400, 1, pool + 0x5300)
        put(pool + 0x5300, 1, pool + 0x5400)
        put(pool + 0x5404, pool + 0x5500)
        put(pool + 0x5500, 0)

        def dispatch(request, kind):
            if word(source + 0x384) or word(source + 0x378):
                raise ValueError('Previous request blocked the queue')
            put(queue, request)
            put(source + 0x378, 1, queue)
            count = len(released)
            call(0x324a70, source, 2)
            if (released[count:] != [request] or word(source + 0x394) != kind
                    or word(source + 0x384) or word(source + 0x378)):
                raise ValueError('Media did not retire request %d exactly once' % kind)

        # Control: an outstanding FQN prevents the stock pump taking mode 0.
        put(source + 0x384, event)
        put(queue, mode_event)
        put(source + 0x378, 1, queue)
        call(0x324a70, source, 2)
        if modes or released or word(source + 0x378) != 1:
            raise ValueError('Queue unexpectedly advanced with a pending FQN')
        put(source + 0x384, 0)
        put(source + 0x378, 0)
        if call(0x2765c4, wrapper, descriptor, 1) != 0x11223344:
            raise ValueError('Play hook did not preserve the original result')
        if originals != [(implementation, descriptor, 1)]:
            raise ValueError('Play hook changed original arguments')
        dispatch(event, 5)
        if observed != [(listener, identity, descriptor + 16)] or held[0]:
            raise ValueError('Preload lookup/reply chain failed')
        if [value[0] for value in allocations.values()] != [1]:
            raise ValueError('Temporary reply reference leaked')
        reports.append('installed-vtables-play-forwarding-retained-reply')
        # Fence works before the first wrapper exists, and must not expose the URL.
        u.mem_write(source + 0x588, struct.pack('<Q', 0x100000007))
        u.mem_write(event + 16, struct.pack('<Q', 0x4350465000000009))
        put(source + 0x590, 0)
        observed.clear()
        dispatch(event, 5)
        if observed != [(listener, 0x4350465000000009, pool + 0xa000)]:
            raise ValueError('Private counter-fence reply failed')
        if [value[0] for value in allocations.values()] != [1, 0]:
            raise ValueError('Counter-fence reply leaked its temporary native string')
        reports.append('counter-fence-before-wrapper-request-echo-string-release')
        dispatch(mode_event, 1)
        if modes != [(listener, 0, 1)]:
            raise ValueError('Missing valid stock playback mode after fence')
        reports.append('queue-fence-completion-then-valid-normal-mode')
        # A private ID ticket and URL redemption keep correlation separate
        # from a native entry ID that the Initial state can reuse.
        put(source + 0x590, wrapper)
        for address in (source + 0x578, descriptor + 8):
            u.mem_write(address, struct.pack('<Q', 0x100000007))
        call(0x2765c4, wrapper, descriptor, 1)
        observed.clear()
        u.mem_write(event + 16, struct.pack('<Q', 0x435046510000000a))
        dispatch(event, 5)
        if observed != [(listener, 0x435046510000000a, pool + 0xa000)]:
            raise ValueError('Private ID ticket reply failed')
        observed.clear()
        u.mem_write(event + 16, struct.pack('<Q', 0x435046520000000a))
        dispatch(event, 5)
        if observed != [(listener, 0x435046520000000a, descriptor + 16)]:
            raise ValueError('Private URL ticket reply failed')
        observed.clear()
        dispatch(event, 5)
        if observed or held[0] or sum(value[0] for value in allocations.values()) != 1:
            raise ValueError('Consumed ticket replay or native reference leak')
        # A stale dispatch must not complete a different request, even
        # when only the client or the high word of the ID differs.
        other = pool + 0x5600
        for kind, client, high in ((1, 123, 0x43504652), (5, 124, 0x43504652),
                                   (5, 123, 0x43504651)):
            put(other + 8, kind, client, 10, high)
            put(source + 0x384, other)
            call(0x323e1c, source, event)
            if word(source + 0x384) != other or observed:
                raise ValueError('Stale lookup disturbed unrelated request')
        reports.append('private-ticket-id-url-echo-replay-and-string-release')
        # Dispatch via the saved event vtable, including the stock -0x24 thunk.
        put(track + 0x24, 0x6cc088)
        put(track + 0x68, 23)
        put(track + 0x280, 0, history, 8)
        put(0x6edab0, pool + 0x5200)
        put(notification + 0x10, 1, 0)
        samples = [(23, 4), (23, 0x80000007), (24, 6), (23, 7)]
        for index, (service, code) in enumerate(samples):
            busy[0] = index == 3
            put(notification + 0x1c, service, code)
            call(word(0x6c6910), notification)
        if forwarded != [(track, service, code) for service, code in samples]:
            raise ValueError('NotifyPlayError changed arguments or delivery count')
        if word(track + 0x280) != 3 or [word(history + i * 4) for i in range(3)] != [4, 12, 7]:
            raise ValueError('Stock error history, service filter or normalization changed')
        expected = [(1, 4, 1), (2, 0x80000007, 1), (3, 6, 0)]
        if error_log != (expected if mode == 'accepted' else []):
            raise ValueError('Unexpected raw error reporting')
        reports.append('notify-play-error-raw-code-original-history-service-filter')
        call(base + syms['shutdown_report'])
        if len(drains) != 1 or submissions != ([(1, 1, 1), (2, 1, 1)] if mode == 'accepted' else []):
            raise ValueError('Wrong Cinemo submission flags or log shutdown')
    return {'status': 'PASS', 'preload_sha256': preload.sha256, 'cases': reports,
            'executed': 'compiled preload constructor/hot paths plus stock NotifyPlayError, wrapper, queue, DSI dispatch/reply and completion',
            'doubles': 'file identity result, libc/locks/logger, native string operations and DSI listener, timer, diagnostics, event release, recipient lookup, memcpy and command status',
            'not_verified': 'real loader, disk SHA-512 execution, thread scheduling, native string lifetime or Java delivery'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('preload', type=Path)
    args = parser.parse_args()
    print(json.dumps(emulate(args.media, args.preload), indent=2))
