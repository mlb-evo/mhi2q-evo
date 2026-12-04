#!/usr/bin/env python3
"""Execute compiled runtime/gateways with saved Creator/FSM/publication ARM.

OS transport/logging, Unicode/MD5 and persisted record operations are
explicit mocks. Their separate component oracles execute saved library code.
This integration oracle checks actual entry installation, thread routing,
complete Creator boundary and the managed SI child path. No HU.
"""
import argparse
from collections import deque
import hashlib
import errno
import json
from pathlib import Path
import struct
import sys
SI_FLAG_DEACTIVATED = 0x10

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.generate_si_intercepts_fingerprint import RANGES
from scripts.prepare_si_hook_host import prepare
from tools.firmware.emulate_p5092_intercepts import ARM_TRAMPOLINE_BYTES
from tools.firmware.emulate_p5092_si_manager import Machine, MEMORY, OBJECT, EVENT, SHARED, CATEGORY, EXECUTE, GOT, STACK, STOP
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_loader import UTIL
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, COMM_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def verify(si_path, util_path, comm_path, oracle_path, changed=None, log_start_failed=False, entry_write_refused=False, original_host=False, managed_gateway=False):
    si = SavedELF(si_path, SI_HASH)
    util, comm = SavedELF(util_path, UTIL), SavedELF(comm_path, COMM_HASH)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    oracle = SavedELF(oracle_path, digest)
    compiled = DynamicELF(oracle)
    m = Machine(si)
    bases = (0, 0x4000000, 0x6000000)
    for base, elf in ((0x1000000, oracle), (bases[1], util), (bases[2], comm)):
        if base != 0x1000000:
            m.u.mem_map(base, 0x200000)
        else:
            m.u.mem_map(base, 0x800000)
        for address, offset, size in elf.segments:
            m.u.mem_write(address if base == 0x1000000 else base + address,
                          elf.raw[offset:offset + size])
    if not original_host:
        host = prepare(si.raw)
        for address, offset, size in si.segments:
            m.u.mem_write(address, host[offset:offset + size])
    arena, heap_base = 0x8000000, 0x9000000
    m.u.mem_map(arena, 0x10000)
    m.u.mem_map(heap_base, 0x100000)
    si_dynamic = DynamicELF(si)
    for address in si_dynamic.relocations:
        try:
            m.put(address, si_dynamic.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error) and 'Unmapped address' not in str(error):
                raise
    thread, heap = [42], [heap_base]
    queued = deque()
    logs, order, publications, stock_calls = [], [], [], []
    process_exit_logs = []
    row_map, persisted = {}, {}
    controller, proxy = OBJECT, OBJECT + 0x108
    creator = MEMORY + 0xa000
    initialized, running, publisher = EVENT, EVENT + 0x200, SHARED
    row_vector, flags_vector = MEMORY + 0xa400, MEMORY + 0xa600
    integration, table = MEMORY + 0xb000, MEMORY + 0xb200
    originals = {}
    md5_inputs = {}
    counters = {'adds': 0, 'copies': 0, 'removes': 0, 'resolves': 0}

    def allocate(size):
        result = heap[0]
        heap[0] += (max(size, 1) + 15) // 16 * 16
        assert heap[0] < heap_base + 0x100000
        m.u.mem_write(result, bytes(size))
        return result

    def cstring(address):
        return bytes(m.u.mem_read(address, 256)).split(b'\0')[0]

    def copy():
        destination, source, size, _ = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, size)))
        m.ret(destination)

    def fill():
        destination, value, size, _ = m.args()
        m.u.mem_write(destination, bytes([value & 255]) * size)
        m.ret(destination)

    def compare():
        a, b, size, _ = m.args()
        m.ret(int(bytes(m.u.mem_read(a, size)) != bytes(m.u.mem_read(b, size))))

    def memchr():
        a, value, size, _ = m.args()
        at = bytes(m.u.mem_read(a, size)).find(bytes([value & 255]))
        m.ret(0 if at < 0 else a + at)

    def dlsym():
        handle, name, _, _ = m.args()
        name = cstring(name).decode()
        if name == '_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE':
            m.ret(0x1c5910)
            return
        library, base = (util, bases[1]) if handle == 1 else (comm, bases[2])
        m.ret(base + DynamicELF(library).symbol(name)['value'])

    def string_read(address):
        size = m.get(address + 8)
        return bytes(m.u.mem_read(m.get(address + 12), size)) if size else b''

    def string_store(address, value):
        m.u.mem_write(address, bytes(40))
        buffer = allocate(len(value) + 1)
        m.u.mem_write(buffer, value + b'\0')
        m.put(address + 8, len(value))
        m.put(address + 12, buffer)

    def string_set():
        address, source, encoding, count = m.args()
        assert encoding in (2, 3)
        string_store(address, bytes(m.u.mem_read(source, count)) if count else cstring(source))
        m.ret(address)

    def string_construct():
        string_store(m.args()[0], b'')
        m.ret(m.args()[0])

    def string_utf8():
        destination, source, _, _ = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, 40)))
        m.ret(destination)

    def md5_digest():
        value = hashlib.md5(md5_inputs[m.args()[0]]).digest()
        result, data = allocate(12), allocate(16)
        m.u.mem_write(data, value)
        m.u.mem_write(result, struct.pack('<III', 16, data, 16))
        m.ret(result)

    def md5_update():
        engine, data, size, _ = m.args()
        md5_inputs[engine].extend(m.u.mem_read(data, size))
        m.ret()

    util_calls = {
        '_ZN4util14UnicodeString8C1Ev': string_construct,
        '_ZNK4util14UnicodeString84utf8Ev': string_utf8,
        '_ZN4util14UnicodeString89setStringEPKcNS_20UnicodeString_common8EncodingEjb': string_set,
        '_ZN4util9MD5EngineC1Ev': lambda: (md5_inputs.__setitem__(m.args()[0], bytearray()), m.ret())[-1],
        '_ZN4util9MD5EngineD1Ev': lambda: m.ret(),
        '_ZN4util9MD5Engine10updateImplEPKvj': md5_update,
        '_ZN4util9MD5Engine6digestEv': md5_digest,
    }
    for name, callback in util_calls.items():
        m.calls[bases[1] + DynamicELF(util).symbol(name)['value']] = callback

    def unsigned_divide():
        a, b, _, _ = m.args()
        assert b
        m.u.reg_write(m.regs[1], a % b)
        m.ret(a // b)

    protection_calls = []

    def protect_memory():
        address, size, flags, _ = m.args()
        protection_calls.append((address, size, flags))
        if entry_write_refused and address == 0x13e000:
            m.put(MEMORY + 0xff00, errno.EACCES)
            m.ret(0xffffffff)
        else:
            m.ret()

    def unsigned_divide_long():
        a, b, c, d = m.args()
        numerator, denominator = a | b << 32, c | d << 32
        quotient, remainder = divmod(numerator, denominator)
        m.ret(quotient & 0xffffffff)
        m.u.reg_write(m.regs[1], quotient >> 32)
        m.u.reg_write(m.regs[2], remainder & 0xffffffff)
        m.u.reg_write(m.regs[3], remainder >> 32)
    def diagnostic_format():
        # Read the complete format, including long identity records. The
        # original C-string mock deliberately bounds ordinary ABI strings.
        address = m.args()[0]
        raw = bytearray()
        while len(raw) < 2048:
            block = bytes(m.u.mem_read(address + len(raw), 32))
            raw.extend(block.split(b'\0')[0])
            if b'\0' in block:
                return raw.decode()
        raise AssertionError('Unbounded diagnostic format')

    def identity_log(fmt):
        # ARM EABI varargs use r1..r3, then stack words. uint64 requires an
        # even word index. This renders production arguments, not just labels.
        import re
        index = 1
        def word_at(offset):
            return m.args()[offset] if offset < 4 else m.get(m.u.reg_read(m.sp) + (offset - 4) * 4)
        def argument(match):
            nonlocal index
            kind = match.group()
            if kind == '%llu':
                index = (index + 1) & ~1
                value = word_at(index) | (word_at(index + 1) << 32)
                index += 2
            else:
                value = word_at(index)
                index += 1
            if kind == '%s':
                return cstring(value).decode()
            if kind == '%x':
                return format(value, 'x')
            return str(value)
        return re.sub(r'%llu|%lu|%u|%x|%s', argument, fmt)

    def log_printf():
        fmt = diagnostic_format()
        if fmt.startswith('[si-wireless] process exit app='):
            sp = m.u.reg_read(m.sp)
            signed = lambda value: struct.unpack('<i', struct.pack('<I', value))[0]
            process_exit_logs.append({'pid': signed(m.get(sp + 8)),
                                      'kind': cstring(m.get(sp + 12)).decode(),
                                      'value': signed(m.get(sp + 16)),
                                      'signaled': m.get(sp + 20)})
        if fmt.startswith('[si-wireless] identity_'):
            logs.append(identity_log(fmt))
        elif fmt.startswith('[si-child] stop cause reason='):
            reason, kind = (cstring(arg).decode() for arg in m.args()[1:3])
            logs.append('[si-child] stop cause reason=' + reason + ' kind=' + kind)
        elif fmt.startswith('[si-wireless] live_identity stage='):
            logs.append(fmt.replace('stage=%s', 'stage=' + cstring(m.args()[1]).decode()))
        elif fmt.startswith('[si-wireless] transport_request action=ignored'):
            logs.append(fmt.replace('operation=%s', 'operation=' + cstring(m.args()[1]).decode()))
        elif fmt.startswith('[si-wireless] refusing unsafe operation: %s'):
            logs.append('[si-wireless] refusing unsafe operation: ' + cstring(m.args()[1]).decode())
        elif fmt.startswith('[si-%s] startup stage=%s'):
            scope, stage = (cstring(arg).decode() for arg in m.args()[1:3])
            logs.append('[si-' + scope + '] startup stage=' + stage)
        else:
            logs.append(fmt)
        m.ret(1)

    external = {
        'memcpy': copy, 'memmove': copy, 'memset': fill, 'memcmp': compare, 'memchr': memchr,
        'malloc': lambda: m.ret(allocate(m.args()[0])),
        'calloc': lambda: m.ret(allocate(m.args()[0] * m.args()[1])),
        'free': lambda: m.ret(), 'strlen': lambda: m.ret(len(cstring(m.args()[0]))),
        'pthread_self': lambda: m.ret(thread[0]),
        'geteuid': lambda: m.ret(0),
        'strcmp': lambda: m.ret(int(cstring(m.args()[0]) != cstring(m.args()[1]))),
        'strcpy': lambda: (m.u.mem_write(m.args()[0], cstring(m.args()[1]) + b'\0'), m.ret(m.args()[0]))[-1],
        'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
        'pthread_mutex_init': lambda: m.ret(), 'pthread_mutex_lock': lambda: m.ret(),
        'pthread_mutex_unlock': lambda: m.ret(), 'dlsym': dlsym,
        'dlopen': lambda: m.ret(1 if cstring(m.args()[0]) == b'libutil.so' else 2),
        'open': lambda: m.ret(42), 'close': lambda: m.ret(),
        'fstat64': lambda: m.ret(0xffffffff), 'fstat': lambda: m.ret(0xffffffff),
        'read': lambda: (_ for _ in ()).throw(AssertionError('unexpected profile read in legacy fixture')),
        '__get_errno_ptr': lambda: m.ret(MEMORY + 0xff00),
        'cp_log_start': lambda: m.ret(0xffffffff if log_start_failed else 0), 'cp_log_stop': lambda: m.ret(),
        'cp_log_puts': lambda: (logs.append(cstring(m.args()[0]).decode()), m.ret(1))[-1],
        'cp_log_printf': log_printf,
        'sysconf': lambda: m.ret(4096), 'mmap': lambda: m.ret(arena),
        'mprotect': protect_memory, 'msync': lambda: m.ret(), 'munmap': lambda: m.ret(),
        '__aeabi_uidivmod': unsigned_divide,
        '__aeabi_uidiv': unsigned_divide,
        '__aeabi_uldivmod': unsigned_divide_long,
        '_exit': lambda: (_ for _ in ()).throw(AssertionError('Unexpected fatal exit')),
    }
    # Legacy/native paths must not create the private SI_CHILD timer worker.
    # Actual worker/cancel/rearm is verified by the host pthread sanitizer suite.
    timer_fixture = {'enabled': False, 'creates': 0, 'seconds': 1000}
    def timer_external(name):
        assert timer_fixture['enabled'] or name == 'clock_gettime', 'Unexpected private timer call in legacy runtime: ' + name
        if name == 'pthread_create':
            timer_fixture['creates'] += 1
        if name == 'clock_gettime':
            destination = m.args()[1]
            m.put(destination, timer_fixture['seconds'])
            m.put(destination + 4, 0)
        m.ret()
    for name in ('pthread_cond_init', 'pthread_cond_wait', 'pthread_cond_signal',
                 'pthread_cond_broadcast', 'pthread_cond_destroy', 'pthread_mutex_destroy',
                 'pthread_create', 'pthread_join', 'clock_gettime', 'nanosleep'):
        external[name] = lambda name=name: timer_external(name)
    # Actor/transport are linked into the production runtime. This fixture has
    # no constructed CarPlay registry, so lazy binding must remain read-only.
    # Fail explicitly if the legacy oracle starts any manager channel activity.
    def unexpected_transport(name):
        raise AssertionError('Unexpected managed transport call in legacy fixture: ' + name)
    for name in ('recv', 'send', 'connect', 'socket', 'bind', 'listen', 'accept',
                 'chmod', 'lstat', 'unlink', 'poll', 'fcntl', 'getsockopt',
                 'getpid', 'getppid', 'devctl', 'snprintf'):
        external[name] = lambda name=name: unexpected_transport(name)
    for address in compiled.relocations:
        try:
            m.put(address, compiled.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error):
                raise
    for at in range(0, compiled.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', oracle.read(compiled.tags[23] + at, 8))
        symbol = compiled.symbols[info >> 8]
        if symbol['section']:
            m.put(slot, symbol['value'])
        else:
            assert symbol['name'] in external, symbol['name']
            target = EXECUTE + len(m.calls) * 4
            m.put(slot, target)
            m.calls[target] = external[symbol['name']]

    def run(address, *args):
        if isinstance(address, str):
            address = compiled.symbol(address)['value']
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for register, value in zip(m.regs, args):
            m.u.reg_write(register, value)
        m.u.emu_start(address, STOP, count=500000)
        assert m.u.reg_read(m.pc) == STOP, hex(m.u.reg_read(m.pc))
        return m.u.reg_read(m.regs[0])

    def status():
        # (installed, bound, fault)
        run('si_runtime_oracle_status', MEMORY + 0xc000)
        return struct.unpack('<3I', m.u.mem_read(MEMORY + 0xc000, 12))

    if changed:
        base = bases[('si', 'util', 'comm').index(changed)]
        offset = 0x13e850 if changed == 'si' else 0x30000
        old = bytes(m.u.mem_read(base + offset, 1))
        m.u.mem_write(base + offset, bytes([old[0] ^ 1]))
    m.calls[compiled.symbol('si_bt_bootstrap_start')['value']] = lambda: m.ret(0)
    if managed_gateway:
        m.calls[compiled.symbol('si_bt_bootstrap_start')['value']] = lambda: m.ret(heap_base + 0xf8000)
        for real, fixture in (('si_bt_bootstrap_take', 'si_runtime_bt_take'),
                              ('si_bt_bootstrap_current', 'si_runtime_bt_current'),
                              ('si_bt_bootstrap_accept', 'si_runtime_bt_accept'),
                              ('si_bt_bootstrap_accepted', 'si_runtime_bt_accepted'),
                              ('si_bt_bootstrap_listener', 'si_runtime_bt_listener'),
                              ('si_child_transport_listener', 'si_runtime_transport_listener')):
            target = compiled.symbol(fixture)['value']
            m.calls[compiled.symbol(real)['value']] = lambda target=target: m.u.reg_write(m.pc, target)
        # Explicit actor/transport/profile boundaries, with real runtime gate,
        # native controller binding and captured SI cancellation routing.
        m.calls[compiled.symbol('si_managed_profile_matches')['value']] = lambda: m.ret(1)
        def transport_start():
            stage = m.args()[2]
            if stage:
                m.put(stage, 0)
            m.ret(heap_base + 0xf0000)
        m.calls[compiled.symbol('si_child_transport_start_diagnostic')['value']] = transport_start
        for real, fixture in (('si_child_session_start', 'si_runtime_child_accept'),
                              ('si_child_session_start_bootstrap', 'si_runtime_child_accept_bootstrap'),
                              ('si_child_session_stop', 'si_runtime_child_stop'),
                              ('si_child_session_poll', 'si_runtime_child_poll')):
            target = compiled.symbol(fixture)['value']
            m.calls[compiled.symbol(real)['value']] = lambda target=target: m.u.reg_write(m.pc, target)
    run('si_runtime_oracle_start')
    if changed or log_start_failed or entry_write_refused or original_host:
        assert status()[:2] == (0, 0)
        for begin, _ in RANGES:
            assert bytes(m.u.mem_read(begin, 8)) == si.read(begin, 8)
        if original_host:
            return {'stock_host_refused_before_entry_patch': True}
        if entry_write_refused:
            assert any('patch mprotect failed' in line for line in logs), logs
            return {'untouched_entry_protection_refusal_is_nonfatal': True,
                    'syscall_failure_logged': True}
        if log_start_failed:
            return {'logger_failure_rejected_before_any_entry_patch': True}
        return {'changed_library': changed, 'rejected_before_any_entry_patch': True}
    assert status()[:2] == (1, 0)
    assert protection_calls[0][:2] == (0x100000, 0xbd000)
    # Initial entire text RX matches the entry-page RX restoration permission.
    assert any(address == 0x13e000 and flags == protection_calls[0][2]
               for address, size, flags in protection_calls[1:])
    for i, (begin, _) in enumerate(RANGES):
        assert m.get(begin) == 0xe51ff004
        originals[begin] = arena + i * ARM_TRAMPOLINE_BYTES

    def rebuild_rows():
        m.put(proxy + 0x1b8, len(row_map))
        m.put(proxy + 0x1bc, 8)
        m.put(proxy + 0x1c0, row_vector)
        for i, row in enumerate(row_map.values()):
            m.put(row_vector + i * 4, row)

    def resolve():
        assert thread[0] == 42
        counters['resolves'] += 1
        payload = m.args()[1]
        serial = string_read(payload + 0x44)
        if serial not in persisted:
            persisted[serial] = 100 + len(persisted)
        string_store(payload + 0x6c, hashlib.md5(serial).hexdigest().encode())
        m.ret(persisted[serial])

    def add():
        assert thread[0] == 42
        _, id_, payload, _ = m.args()
        assert id_ not in row_map
        row = allocate(0xd0)
        m.put(row, id_)
        m.u.mem_write(row + 8, bytes(m.u.mem_read(payload, 0xc8)))
        row_map[id_] = row
        counters['adds'] += 1
        rebuild_rows()
        m.ret()

    def copy_payload():
        assert thread[0] == 42
        counters['copies'] += 1
        destination, source, _, _ = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, 0xc8)))
        m.ret(destination)

    def remove():
        assert thread[0] == 42
        id_ = m.args()[1]
        row_map.pop(id_, None)
        counters['removes'] += 1
        rebuild_rows()
        m.ret()

    def enqueue():
        id_, event, oob, internal = m.args()
        assert (id_, oob, internal) == (1, 0, 0)
        assert bytes(m.u.mem_read(event + 0x18, 1)) == b'\x01'
        queued.append(event)
        m.ret(1)

    m.calls[originals[0x16eee4]] = resolve
    m.calls[originals[0x16ec80]] = add
    m.calls[originals[0x169974]] = remove
    m.calls[0x1698c0] = copy_payload
    usb_removal_events = []
    def usb_removal_event():
        usb_removal_events.append(m.args()[:3])
        m.ret()
    m.calls[originals[0x12d8f8]] = usb_removal_event
    usb_removed_callbacks = []
    m.calls[originals[0x17cb48]] = lambda: (usb_removed_callbacks.append(m.args()), m.ret())[-1]
    usb_insert_callbacks = []

    def usb_inserted():
        detection, info = struct.unpack('<QI', m.u.mem_read(m.u.reg_read(m.sp), 12))
        usb_insert_callbacks.append((m.args(), detection, info))
        m.ret()

    m.calls[originals[0x17b958]] = usb_inserted

    def usb_insert(source, detector, detection, info):
        m.u.mem_write(STACK, struct.pack('<QI', detection, info))
        run(0x17b958, source, detector, 3, 4)

    # Native physical inventory retirement executes. Only native string
    # assignments are ABI mocks (std::string 8 bytes, UnicodeString8 40 bytes).
    def assign_native(size):
        destination, source = m.args()[:2]
        m.u.mem_write(destination, bytes(m.u.mem_read(source, size)))
        m.ret(destination)
    m.calls[0x156478] = lambda: assign_native(8)
    m.calls[0x11573c] = lambda: assign_native(40)
    m.calls[0x115328] = lambda: m.ret()  # Stock logger only.

    def usb_remove_source(id_):
        # Execute the saved producer tail, including BOTH the DataProxy removal
        # and its separate internal removed event. Event delivery is observed at
        # the original producer boundary; no real USB/COMM IO is claimed here.
        from unicorn.arm_const import UC_ARM_REG_R6, UC_ARM_REG_R7, UC_ARM_REG_R9
        assert si.arm_bl_target(0x17cf60) == 0x169974
        assert si.arm_bl_target(0x17cf70) == 0x12d8f8
        m.u.reg_write(UC_ARM_REG_R6, proxy)
        m.u.reg_write(UC_ARM_REG_R7, controller + 0xf08)
        m.u.reg_write(UC_ARM_REG_R9, id_)
        assert 0x17cf74 not in m.calls
        m.calls[0x17cf74] = lambda: m.u.reg_write(m.pc, STOP)
        try:
            run(0x17cf58)
        finally:
            del m.calls[0x17cf74]
    m.calls[0x13a288] = lambda: m.ret(m.get(m.args()[0] + 12))
    m.calls[0x13a800] = lambda: m.ret()
    m.calls[0x13ef44] = lambda: m.ret(1 if thread[0] == 42 else 0)
    m.calls[0x13f21c] = enqueue
    m.calls[originals[0x183668]] = lambda: (order.append('publish_list'), m.ret())[-1]
    for address in (0x185bd4, 0x1800a0, 0x169508):
        m.calls[address] = lambda address=address: (_ for _ in ()).throw(
            AssertionError('Wireless entered stock USB/DIO path %#x' % address))
    callback_entries = (0x165348, 0x165380, 0x165210, 0x1651e0, 0x165244,
                        0x165d04, 0x1660e4, 0x1663a0, 0x184a00, 0x16625c,
                        0x1651b0, 0x165274, 0x165328, 0x1652a0, 0x1652d4)

    def stock(entry):
        assert thread[0] == 42
        if entry in (0x165274, 0x165328, 0x1652a0, 0x1652d4) and not managed_gateway:
            assert not status_raw()[3] and not row_map
        args = m.args()
        if entry == 0x1651e0:
            args = (args[0], m.get(args[1]), m.get(args[2]), 0)
        elif entry in (0x165244, 0x165d04):
            args = ((args[0], args[1], m.get(args[2]), 0) if entry == 0x165244 else
                    (args[0], m.get(args[1]), 0, 0))
        stock_calls.append((entry, args))
        m.ret()

    def status_raw():
        # Native fields suffice inside a callback; never recursively run Unicorn.
        return (0, 0, 0, m.get(proxy + 0x4d8) != 0xffffffff)

    for entry in callback_entries:
        m.calls[originals[entry]] = lambda entry=entry: stock(entry)
    m.put(0x1c5910, controller)
    m.put(GOT + 0xe34, 0x1c5910)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(GOT + 0xc78, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(controller + 0xcc4, publisher)
    m.put(publisher, 0x1c15d0)
    m.put(publisher + 4, 0x1c15fc)
    m.u.mem_write(publisher + 0xa8, b'\x01')
    m.u.mem_write(publisher + 0xb0, b'\x01')
    m.put(controller + 0x734, integration)
    m.put(integration, table)
    m.put(table + 0x24, EXECUTE + 0x800)
    m.calls[EXECUTE + 0x800] = lambda: m.ret()
    m.put(controller + 0x11d0, 1)
    for index, state, vptr in ((1, initialized, 0x1c17b8), (2, running, 0x1c1888)):
        m.put(controller + 0x11d8 + index * 4, state)
        m.put(state, vptr)
        m.put(state + 0x20, index)
        m.put(state + 0x60, proxy)
    m.put(proxy + 0x4d8, 0xffffffff)
    m.put(proxy + 0x4f4, 0xffffffff)
    m.put(proxy + 0x410, 3)
    m.u.mem_write(proxy + 0x3f1, b'\x01')
    m.put(proxy + 0x3fc, 1)
    m.put(proxy + 0x404, 1)
    m.put(proxy + 0x220, 2)
    m.put(proxy + 0x224, 2)
    m.put(proxy + 0x228, flags_vector)
    for i in range(2):
        flag_row = MEMORY + 0xb400 + i * 0x80
        m.put(flags_vector + i * 4, flag_row)
        m.put(flag_row, 100 + i)
    rebuild_rows()
    m.put(creator, 0x1bfc78)
    m.put(creator + 0x100, 1)
    m.put(creator + 0xfc, controller)
    m.calls[0x1821f0] = lambda: (m.u.mem_write(m.args()[0], bytes(12)), m.ret(m.args()[0]))[-1]
    m.calls[0x19baac] = lambda: (m.u.mem_write(m.args()[0], bytes(40)), m.ret(m.args()[0]))[-1]
    for address in (0x196888, 0x1966a4, 0x1153b8):
        m.calls[address] = lambda: m.ret()

    def device_output():
        assert thread[0] == 42 and m.args()[0] == publisher + 4
        publications.append((m.args()[1], m.args()[2]))
        order.append('DSI%d' % m.args()[2])
        m.ret()

    m.calls[0x19f768] = device_output
    dummy = allocate(32)
    dummy_table = allocate(24)
    m.put(dummy, dummy_table)
    m.put(dummy_table + 8, EXECUTE + 0x900)
    m.calls[EXECUTE + 0x900] = lambda: (order.append('stock_main'), m.ret(17))[-1]

    def dispatch(event=None, tail=False):
        event = dummy if event is None else event
        shared = MEMORY + 0xc100
        m.put(shared + 4, event)
        if tail:
            internal, internal_table, vector = allocate(32), allocate(24), allocate(4)
            m.put(internal, internal_table)
            m.put(internal_table + 8, EXECUTE + 0x904)
            m.put(internal_table + 4, EXECUTE + 0x908)
            m.put(vector, internal)
            m.put(creator + 0x110, 1)
            m.put(creator + 0x114, vector)
            m.calls[EXECUTE + 0x904] = lambda: (order.append('internal_execute'), m.ret(5))[-1]
            m.calls[EXECUTE + 0x908] = lambda: (order.append('internal_delete'), m.ret())[-1]
        result = run(0x13e7a0, creator, shared)
        if event != dummy:
            run(m.get(m.get(event) + 4), event)
        return result

    def dispatch_queued():
        assert queued
        while queued:
            dispatch(queued.popleft())

    if managed_gateway:
        outer, native_proxy, native_service = allocate(16), allocate(256), allocate(128)
        m.put(controller + 0x728, allocate(16)); m.put(controller + 0x72c, allocate(16))
        m.put(controller + 0x58, 0); m.put(outer, 0x1c0e30); m.put(outer + 4, native_proxy)
        m.put(native_proxy, bases[2] + 0xc72f0); m.put(native_proxy + 0x30, 2)
        m.put(native_proxy + 0x18, controller + 0x30); m.put(native_proxy + 0x70, native_service)
        m.put(native_service, 0x1c0250); m.put(native_service + 0x48, controller + 0xcc8)
    assert dispatch() == 17 and status()[:2] == (1, 1)
    assert not publications
    if managed_gateway:
        wait = '[si-child] startup stage=registry_original_missing'
        assert logs.count(wait) == 1, logs
        dispatch()
        assert logs.count(wait) == 1, 'Identical binding wait must not flood each drain'
        m.put(controller + 0x58, outer)
        dispatch()
        assert any('actor bound to actual factory/registry' in line for line in logs)
        run('si_runtime_bt_fixture', 1)
        dispatch()
        run('si_runtime_oracle_bt_status', MEMORY + 0xc300)
        assert struct.unpack('<4I', m.u.mem_read(MEMORY + 0xc300, 16)) == (1, 1, 4, 4242)
        # Every CBT1 v2 offer is SI-owned: accepted, acked and materialized as a
        # WLAN discovery row; nothing is published before selection.
        assert run('si_runtime_bt_acks') == 1 and row_map and not publications
        # Transport source is revoked before LOST is delivered to SI.
        run('si_runtime_bt_fixture', 2)
        dispatch()
        run('si_runtime_oracle_bt_status', MEMORY + 0xc300)
        assert bytes(m.u.mem_read(MEMORY + 0xc300, 16)) == bytes(16)
        run('si_runtime_bt_fixture', 3)
        dispatch()
        original_launches = []
        m.calls[originals[0x184b60]] = lambda: (original_launches.append(m.args()[0]), m.ret(23))[-1]
        m.put(proxy + 0x4d8, 1)  # Other native app preserves the original trampoline.
        assert run(0x184b60, running) == 23 and original_launches == [running]
        m.put(proxy + 0x4d8, 0); m.put(proxy + 0x4e8, 42)
        m.put(controller + 0x11d0, 2)
        assert run(0x184b60, running) == 1
        def child_status(complete=0):
            run('si_runtime_child_fixture', complete, MEMORY + 0xc200)
            return struct.unpack('<4I', m.u.mem_read(MEMORY + 0xc200, 16))
        assert child_status() == (1, 0, 2, 1)
        # The USB producer must still forward removal during a USB child.
        removal_source = controller + 0xf08 + 0x158
        run(0x12d8f8, removal_source, 42, 1)
        assert usb_removal_events == [(removal_source, 42, 1)]
        usb_removal_events.clear()
        run(0x17cb48, controller + 0xf08, 17, 8, 9)
        assert usb_removed_callbacks[-1] == (controller + 0xf08, 17, 8, 9)
        # Duplicate MMI connect is already satisfied and cannot stop this owner.
        run(0x165380, controller, 42, 0)
        assert child_status() == (1, 0, 2, 1)
        # USB owner is protected before and after RUNNING, including foreign
        # app requests and a foreign-thread burst beyond ingress capacity.
        run(0x165380, controller, 77, 0)
        assert child_status() == (1, 0, 2, 1)
        run('si_runtime_listener_fixture', 3)
        usb_owner_status = child_status()
        usb_owner_context = bytes(m.u.mem_read(proxy + 0x4d8, 0x20))
        usb_observed = allocate(0xc8)
        m.put(usb_observed + 0x14, 1);m.put(usb_observed + 0x18, 2)
        run(0x16ec80, proxy, 42, usb_observed)
        run(0x16ec80, proxy, 77, usb_observed)
        assert 77 in row_map and child_status() == usb_owner_status
        run(0x165348, controller, 77)  # HMI declining another candidate.
        run(0x1651b0, controller, 77, 2)
        thread[0] = 43
        for index in range(65):
            run(0x165380, controller, 42 if index % 2 else 77, index % 2)
        thread[0] = 42
        dispatch()
        assert child_status() == usb_owner_status and not status()[2]
        assert bytes(m.u.mem_read(proxy + 0x4d8, 0x20)) == usb_owner_context
        run('si_runtime_bt_fixture', 4)
        dispatch()
        assert child_status() == usb_owner_status  # BT autostart cannot take USB.
        run('si_runtime_bt_fixture', 5)
        dispatch()
        run('si_runtime_listener_fixture', 0)
        run(0x169974, proxy, 77)
        assert 77 not in row_map and child_status() == usb_owner_status
        # Native caller records STARTING after deferred acceptance, no PID.
        m.put(proxy + 0x4dc, 1)
        assert run(0x184b60, running) == 0 and child_status()[0] == 1
        thread[0] = 43
        before_calls = len(stock_calls)
        run(0x165348, controller, 42)
        thread[0] = 42
        assert len(stock_calls) == before_calls and child_status()[1] == 0
        dispatch_queued()
        assert child_status()[1] > 0 and len(stock_calls) == before_calls
        assert child_status()[2:] == (2, 6)  # Stop/drain, no native forwarding yet.
        child_status(1)
        dispatch()
        assert child_status(1)[2:] == (0, 0)
        assert stock_calls[-1][0] == 0x165348 and stock_calls[-1][1][1] == 42
        assert original_launches == [running]  # Never bypass actor for managed CarPlay.
        # Physical row removal retains the selected native row until cleanup.
        child_status(0)
        selected_row = allocate(256)
        m.put(selected_row, 42)
        row_map[42] = selected_row
        rebuild_rows()
        assert run(0x184b60, running) == 1
        removes = counters['removes']
        run(0x169974, proxy, 42)
        assert counters['removes'] == removes and 42 in row_map
        dispatch()
        assert counters['removes'] == removes and 42 in row_map
        child_status(1)
        dispatch()
        assert counters['removes'] == removes + 1 and 42 not in row_map
        # Selected-device notification is also delayed until cleanup.
        child_status(0)
        assert run(0x184b60, running) == 1
        before_calls = len(stock_calls)
        run(0x1651b0, controller, 42, 3)
        assert len(stock_calls) == before_calls
        dispatch()
        assert len(stock_calls) == before_calls
        child_status(1)
        dispatch()
        assert stock_calls[-1][0] == 0x1651b0
        # An update owns a native payload copy, rather than borrowing the
        # caller's stack payload across asynchronous teardown.
        child_status(0)
        row_map[42] = selected_row
        m.put(selected_row + 8 + 0x14, 1); m.put(selected_row + 8 + 0x18, 2)
        rebuild_rows()
        before_payload = bytes(m.u.mem_read(selected_row + 8, 0xc8))
        update = allocate(0xc8)
        m.u.mem_write(update, before_payload)
        m.put(update + 0xb8, 37)
        expected_payload = bytes(m.u.mem_read(update, 0xc8))
        assert run(0x184b60, running) == 1
        before_copy = counters['copies']
        # An update while the owner is held is discovery only. Explicit
        # disconnect makes subsequent updates eligible for deferred cleanup.
        before_update_status = child_status()
        run(0x16ec80, proxy, 42, update)
        assert child_status() == before_update_status and counters['copies'] == before_copy
        run(0x165348, controller, 42)
        run(0x16ec80, proxy, 42, update)
        assert counters['copies'] == before_copy + 1
        assert bytes(m.u.mem_read(selected_row + 8, 0xc8)) == before_payload
        m.u.mem_write(update, bytes(0xc8))
        dispatch()
        assert bytes(m.u.mem_read(selected_row + 8, 0xc8)) == before_payload
        child_status(1)
        dispatch()
        dispatch()  # Drain the retained update after disconnect replay.
        assert counters['copies'] == before_copy + 2
        assert bytes(m.u.mem_read(selected_row + 8, 0xc8)) == expected_payload
        assert not status()[2] and not any('refusing unsafe operation' in item for item in logs)
        # Real discovery/canonical-record code routes an exclusive BT offer to
        # the WLAN actor entry. Actor/transport remain explicit boundary mocks.
        m.put(proxy + 0x4d8, 0xffffffff);m.put(proxy + 0x4dc, 0)
        m.put(proxy + 0x4e8, 0xffffffff);m.put(proxy + 0x4f4, 0xffffffff)
        m.put(controller + 0x11d0, 1)
        before_starts = child_status()[0]
        run('si_runtime_bt_fixture', 4)
        dispatch()
        wlan_ids = [id_ for id_, row in row_map.items() if m.get(row + 8 + 0x14) == 2]
        assert len(wlan_ids) == 1, wlan_ids
        wlan_id = wlan_ids[0]
        # Prior explicit USB unplug must inhibit a fresh BT source, even when
        # the old phone was never a wireless attempt in this SI lifetime.
        assert child_status()[0] == before_starts
        run(0x165380, controller, wlan_id, 0)
        dispatch()
        assert child_status()[0] == before_starts + 1 and child_status()[2] == 2
        starting_wlan = child_status()
        run(0x165380, controller, wlan_id + 10, 0)
        run(0x165380, controller, wlan_id, 1)
        assert child_status() == starting_wlan
        dispatch()
        assert child_status()[0] == before_starts + 1  # No duplicate auto spawn.
        def listener_report():
            run('si_runtime_listener_report', MEMORY + 0xc380)
            return struct.unpack('<4I', m.u.mem_read(MEMORY + 0xc380, 16))
        run('si_runtime_listener_fixture', 1)
        dispatch()
        assert listener_report()[0] == 0  # Endpoint before native setup is withheld.
        run('si_runtime_listener_fixture', 2)
        dispatch()
        assert listener_report() == (1, 1, 40 + before_starts + 1, 7000)
        # Both explicit-ID and current-device MMI disconnect stop a WLAN child
        # before native replay, in STARTING and INITIALIZED phases. Actor/IO
        # remain boundary mocks; check ownership, endpoint revoke and no retry.
        for address, next_initialized in ((0x165348, False), (0x165210, False),
                                           (0x165348, True), (0x165210, True)):
            before = child_status()
            stock_before = len(stock_calls)
            thread[0] = 43
            run(address, controller, *(() if address == 0x165210 else (wlan_id,)))
            thread[0] = 42
            dispatch()
            assert child_status()[1] > before[1] and child_status()[2:] == (2, 6)
            assert len(stock_calls) == stock_before and wlan_id in row_map
            assert listener_report()[1] == 0
            child_status(1)
            dispatch()
            assert child_status()[2:] == (0, 0) and wlan_id in row_map
            assert run(0x168ca4, proxy, wlan_id, SI_FLAG_DEACTIVATED)
            # DEACTIVATED prevents automatic reactivation of a still-live offer.
            dispatch()
            assert child_status()[0] == before[0]
            child_status(0)
            run(0x165380, controller, wlan_id, 0)
            dispatch()
            assert child_status()[0] == before[0] + 1 and child_status()[2] == 2
            if next_initialized:
                run('si_runtime_listener_fixture', 2)
                dispatch()
        # Baseline for the remaining lifecycle checks after explicit retries.
        before_starts = child_status()[0] - 1
        # Genuine factory takeover still stops and revokes the endpoint.
        # This actor mock restores lifecycle scope, not the native proxy bytes;
        # assert ordering through actual callback delivery rather than those bytes.
        before_factory = len(stock_calls)
        before_listener = listener_report()
        child_status(0)
        thread[0] = 43
        run(0x165328, controller, 1)
        thread[0] = 42
        dispatch()
        assert any('stop cause reason=control_command kind=factory_job' in item for item in logs)
        assert len(stock_calls) == before_factory
        assert wlan_id in row_map
        assert listener_report() == (before_listener[0] + 1, 0, 40 + before_starts + 1, 0)
        child_status(1)
        dispatch()
        assert len(stock_calls) == before_factory + 1 and stock_calls[-1][0] == 0x165328
        assert child_status()[2] == 0 and wlan_id in row_map
        dispatch()
        assert child_status()[0] == before_starts + 1
        # Listed WLAN disconnect sets user intent without starting a child.
        row_before_disconnect = bytes(m.u.mem_read(row_map[wlan_id], 0xd0))
        run(0x165348, controller, wlan_id)
        dispatch()
        assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == row_before_disconnect
        assert run(0x168ca4, proxy, wlan_id, SI_FLAG_DEACTIVATED)
        assert child_status()[0] == before_starts + 1
        # Explicit MMI connect may retry the same offer; it clears saved intent.
        child_status(0)
        run(0x165380, controller, wlan_id, 0)
        dispatch()
        assert child_status()[0] == before_starts + 2 and child_status()[2] == 2, (child_status(), logs[-12:])
        # BT invalidation stops the actor before touching its selected WLAN row.
        child_status(0)
        before_stops = child_status()[1]
        run('si_runtime_bt_fixture', 5)
        dispatch()
        assert child_status()[1] > before_stops and wlan_id in row_map
        assert any('stop cause reason=bt_source_lost' in item for item in logs)
        child_status(1)
        dispatch()
        assert wlan_id not in row_map and child_status()[2] == 0
        # A separate attempt reaches the existing native STARTED state. Its
        # actor lifecycle is a boundary mock; reply->RUNNING is tested separately.
        child_status(0)
        run('si_runtime_bt_fixture', 4)
        dispatch()
        wlan_id = next(id_ for id_, row in row_map.items() if m.get(row + 8 + 0x14) == 2)
        run(0x165380, controller, wlan_id, 0)
        dispatch()
        run('si_runtime_listener_fixture', 3)
        dispatch()
        assert child_status()[3] == 5  # Independent RUNNING state literal.
        # Observe the real publication entry, including synthetic duplicate
        # rows. The original DSI emitter is a boundary mock; strings/MD5 execute.
        assert si.word(0x1838f4) == 0xe59630d8  # list vector at +0xd8
        assert si.word(0x183904) == 0xe59630d0  # list count at +0xd0
        assert si.word(0x183918) == 0xe2811008  # native record payload
        assert si.word(0x183920) == 0xe281106c  # defaultUniqueID from payload address
        publication_state = bytes(m.u.mem_read(row_map[wlan_id], 0xd0))
        publication_child = child_status()
        diag_start = len(logs)
        run(0x183668, publisher + 4, proxy + 0xe8, 1)
        assert len(logs) == diag_start  # Another publisher is outside our scope.
        thread[0] = 43
        run(0x183668, publisher, proxy + 0xe8, 1)
        thread[0] = 42
        assert len(logs) == diag_start
        run(0x183668, publisher, proxy + 0xe8, 1)
        for extra_id in (wlan_id + 500, wlan_id + 501):
            extra = allocate(0xd0)
            m.u.mem_write(extra, publication_state)
            m.put(extra, extra_id)
            string_store(extra + 8 + 0x44, b'trace-private-serial')
            string_store(extra + 8 + 0x6c, b'trace-private-key')
            string_store(extra + 8 + 0x1c, b'trace-private-name')
            row_map[extra_id] = extra
        rebuild_rows()
        run(0x183668, publisher, proxy + 0xe8, 1)
        assert any('same_serial_rows=1 same_key_rows=1' in line for line in logs[diag_start:])
        string_store(row_map[wlan_id + 500] + 8 + 0x6c, b'trace-private-revised')
        changed_at = len(logs)
        run(0x183668, publisher, proxy + 0xe8, 1)
        changed = [line for line in logs[changed_at:]
                   if 'identity_publish id=%d ' % (wlan_id + 500) in line]
        assert len(changed) == 1 and 'previous_present=1' in changed[0]
        assert 'key_canonical=0' in changed[0] and 'previous_key_same=0' in changed[0]
        # ID reuse by another serial must not hide a retained same-serial
        # history entry when the original phone is published again.
        del row_map[wlan_id + 501]
        rebuild_rows()
        run(0x183668, publisher, proxy + 0xe8, 1)
        string_store(row_map[wlan_id + 500] + 8 + 0x44, b'trace-private-other')
        run(0x183668, publisher, proxy + 0xe8, 1)
        string_store(row_map[wlan_id + 500] + 8 + 0x44, b'trace-private-serial')
        reused_at = len(logs)
        run(0x183668, publisher, proxy + 0xe8, 1)
        reused = [line for line in logs[reused_at:]
                  if 'identity_publish id=%d ' % (wlan_id + 500) in line]
        assert len(reused) == 1 and 'id_seen=1 id_serial_same=1' in reused[0]
        assert not any('trace-private-' in line for line in logs[diag_start:])
        del row_map[wlan_id + 500]
        rebuild_rows()
        run(0x183668, publisher, proxy + 0xe8, 1)
        assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == publication_state
        assert child_status() == publication_child
        assert any('identity_resolve source=canonical' in line for line in logs)
        # Native physical inventory is independent of projection rows. Pin
        # its actual saved instructions; external device IO remains a mock.
        assert si.word(0x17a268) == 0xe5903048
        assert si.word(0x17974c) == 0xe590c108
        assert si.word(0x179764) == 0xe5906110
        module = controller + 0xf08
        physical_rows, physical_a, physical_b = allocate(8), allocate(0xa0), allocate(0xa0)
        m.put(module + 0x48, proxy)
        m.put(module + 0x108, 2);m.put(module + 0x110, physical_rows)
        m.put(physical_rows, physical_a);m.put(physical_rows + 4, physical_b)
        detection_a, detection_b = 0x1122334455667788, 0x8877665544332211
        m.u.mem_write(physical_a, struct.pack('<Q', detection_a))
        m.u.mem_write(physical_b, struct.pack('<Q', detection_b))
        wlan_row = bytes(m.u.mem_read(row_map[wlan_id], 0xd0))
        wlan_context = bytes(m.u.mem_read(proxy + 0x4d8, 0x20))
        running_status, running_listener = child_status(), listener_report()
        before_stock = len(stock_calls)
        # A resolved WLAN row is already attached, but the stock insertion
        # callback can still mutate it. Check the removal producer separately.
        assert run(0x168f18, proxy, wlan_id) == 1
        m.put(module + 0x108, 1);m.put(physical_rows, physical_b)
        before_removed_events = len(usb_removal_events)
        usb_remove_source(wlan_id)
        dispatch()
        assert len(usb_removal_events) == before_removed_events
        assert child_status() == running_status and listener_report() == running_listener
        assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == wlan_row
        assert bytes(m.u.mem_read(proxy + 0x4d8, 0x20)) == wlan_context
        m.put(module + 0x108, 2);m.put(physical_rows, physical_a)
        m.put(physical_rows + 4, physical_b)
        incoming = allocate(0xc8)
        usb_copy = bytearray(wlan_row[8:])
        struct.pack_into('<I', usb_copy, 0x14, 1)
        struct.pack_into('<Q', usb_copy, 0, detection_a)
        m.u.mem_write(incoming, bytes(usb_copy))
        string_store(incoming + 0x44, b'B')
        string_store(incoming + 0x6c, hashlib.md5(b'B').hexdigest().encode())
        other_usb_copy = bytearray(m.u.mem_read(incoming, 0xc8))
        struct.pack_into('<Q', other_usb_copy, 0, detection_b)
        other_id = 101 if wlan_id != 101 else 100
        # Reproduce connect -> unplug -> connect, with early method=0 and
        # changing native USB admission. Exact owner observation must bypass
        # persisted-ID collision handling and cannot create another row/name.
        probe = bytearray(usb_copy)
        struct.pack_into('<H', probe, 8, 0x05ac)
        struct.pack_into('<H', probe, 10, 0x12a8)
        struct.pack_into('<I', probe, 0x18, 0)
        resolves_before = counters['resolves']
        removed_before = len(usb_removed_callbacks)
        rows_before_probe = set(row_map)
        usb_source = 17
        usb_info = allocate(0x80)
        m.u.mem_write(usb_info + 0x7c, struct.pack('<H', 0x05ac))
        string_store(usb_info + 4, b'B')
        usb_insert(module, usb_source, detection_b, usb_info)
        assert usb_insert_callbacks == [((module, usb_source, 3, 4), detection_b, usb_info)]
        string_store(usb_info + 4, string_read(row_map[wlan_id] + 8 + 0x44))
        for cycle in range(3):
            detection = detection_a + cycle
            struct.pack_into('<Q', probe, 0, detection)
            m.u.mem_write(incoming, bytes(probe))
            # Native policy is not evidence that the running phone changed.
            m.put(proxy + 0x3d4, 0)
            assert run(0x16eee4, proxy, incoming) == wlan_id
            assert counters['resolves'] == resolves_before
            assert string_read(incoming + 0x6c) == string_read(row_map[wlan_id] + 8 + 0x6c)
            assert run(0x168f18, proxy, wlan_id) == 1
            assert set(row_map) == rows_before_probe
            usb_insert(module, usb_source, detection, usb_info)
            assert len(usb_insert_callbacks) == 1
            assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == wlan_row
            m.put(module + 0x108, 2);m.put(physical_rows, physical_a)
            m.put(physical_rows + 4, physical_b)
            m.u.mem_write(physical_a, struct.pack('<Q', detection))
            # Real native raw-USB descriptor cleanup; owner fields stay WLAN.
            m.put(proxy + 0x3d4, 1)
            m.u.mem_write(proxy + 0x3d8, struct.pack('<Q', detection))
            if cycle == 0:
                run(0x17cb48, module + 4, usb_source, detection & 0xffffffff, detection >> 32)
                removed_before += 1
                assert len(usb_removed_callbacks) == removed_before
            run(0x17cb48, module, usb_source, detection & 0xffffffff, detection >> 32)
            dispatch()
            assert len(usb_removed_callbacks) == removed_before
            assert m.get(module + 0x108) == 1 and m.get(physical_rows) == physical_b
            assert bytes(m.u.mem_read(proxy + 0x3d8, 8)) == bytes(8)
            assert bytes(m.u.mem_read(proxy + 0x4d8, 0x20)) == wlan_context
            assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == wlan_row
            assert child_status() == running_status and listener_report() == running_listener
        for stage in ('usb_resolve', 'before_usb_clear', 'after_usb_clear', 'after_usb_inventory'):
            assert any('live_identity stage=' + stage in item for item in logs), stage
        # Unrelated physical removals still use stock, even during WLAN.
        run(0x17cb48, module, usb_source, detection_b & 0xffffffff, detection_b >> 32)
        assert len(usb_removed_callbacks) == removed_before + 1
        assert set(row_map) == rows_before_probe
        m.put(module + 0x108, 2);m.put(physical_rows, physical_a)
        m.put(physical_rows + 4, physical_b)
        m.u.mem_write(physical_a, struct.pack('<Q', detection_a))
        for index in range(65):
            incoming_id = wlan_id if index % 2 == 0 else other_id
            m.u.mem_write(incoming, bytes(usb_copy if incoming_id == wlan_id else other_usb_copy))
            run(0x16ec80, proxy, incoming_id, incoming)
            m.u.mem_write(incoming, bytes(0xc8))
            dispatch()
        assert child_status() == running_status and listener_report() == running_listener
        assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == wlan_row
        assert m.get(row_map[other_id] + 8 + 0x14) == 1  # Other phone is selectable USB.
        thread[0] = 43
        run(0x165348, controller, other_id)  # Stock HMI declines auto-activation of a new phone.
        run(0x165380, controller, wlan_id, 0)  # Current phone's duplicate connect.
        run(0x1651b0, controller, wlan_id, 2)
        run(0x1651b0, controller, other_id, 2)
        thread[0] = 42
        dispatch()
        # Same-phone cable removal retires only its secondary observation.
        m.put(module + 0x108, 1);m.put(physical_rows, physical_b)
        before_removed_events = len(usb_removal_events)
        usb_remove_source(wlan_id)
        assert len(usb_removal_events) == before_removed_events
        # Scope is the USB emitter AND selected WLAN ID, not every removal.
        run(0x12d8f8, removal_source, other_id, 0)
        run(0x12d8f8, removal_source + 4, wlan_id, 0)
        assert usb_removal_events[before_removed_events:] == [
            (removal_source, other_id, 0), (removal_source + 4, wlan_id, 0)]
        assert any('operation=usb_removal_event' in item for item in logs)
        assert run(0x184b60, running) == 0
        dispatch()
        assert child_status() == running_status and listener_report() == running_listener
        assert bytes(m.u.mem_read(row_map[wlan_id], 0xd0)) == wlan_row
        assert bytes(m.u.mem_read(proxy + 0x4d8, 0x20)) == wlan_context
        assert len(stock_calls) == before_stock
        # Reattach the current phone before user disconnect: retain its latest
        # USB source without replacing the running WLAN record.
        detection_a += 1
        struct.pack_into('<Q', usb_copy, 0, detection_a)
        m.u.mem_write(physical_a, struct.pack('<Q', detection_a))
        m.put(module + 0x108, 2);m.put(physical_rows, physical_a)
        m.put(physical_rows + 4, physical_b)
        m.u.mem_write(incoming, bytes(usb_copy))
        run(0x16ec80, proxy, wlan_id, incoming)
        m.u.mem_write(incoming, bytes(0xc8))
        run(0x165348, controller, wlan_id)
        dispatch()
        assert child_status()[1] > running_status[1] and child_status()[3] == 6
        child_status(1)
        dispatch()
        assert child_status()[2:] == (0, 0)
        assert m.get(row_map[wlan_id] + 8 + 0x14) == 1
        assert struct.unpack('<Q', m.u.mem_read(row_map[wlan_id] + 8, 8))[0] == detection_a
        assert other_id in row_map
        # A metadata refresh on the same physical USB source must not clear
        # user intent. Remove both cables, then offer a completely new BT epoch.
        m.u.mem_write(incoming, bytes(usb_copy))
        run(0x16ec80, proxy, wlan_id, incoming)
        dispatch()
        m.put(module + 0x108, 0)
        run(0x169974, proxy, wlan_id)
        run(0x169974, proxy, other_id)
        before_retry = child_status()[0]
        # A manual click can precede the new authenticated BT offer. Retain
        # only its target, with cancellation and expiry before matching source.
        assert wlan_id not in row_map
        run(0x165380, controller, wlan_id + 1000, 0)
        run('si_runtime_bt_fixture', 6)
        dispatch()
        assert child_status()[0] == before_retry
        assert m.get(row_map[wlan_id] + 8 + 0x14) == 2
        run('si_runtime_bt_fixture', 3)
        dispatch()
        run(0x165380, controller, wlan_id, 0)
        run(0x165348, controller, wlan_id)
        run('si_runtime_bt_fixture', 6)
        dispatch()
        assert child_status()[0] == before_retry
        run('si_runtime_bt_fixture', 3)
        dispatch()
        run(0x165380, controller, wlan_id, 0)
        timer_fixture['seconds'] += 31
        dispatch()
        run('si_runtime_bt_fixture', 6)
        dispatch()
        assert child_status()[0] == before_retry
        run('si_runtime_bt_fixture', 3)
        dispatch()
        run(0x165380, controller, wlan_id, 0)
        dispatch()
        assert child_status()[0] == before_retry
        run('si_runtime_bt_fixture', 6)
        dispatch()
        assert any('stage=pending_ready' in item for item in logs)
        run('si_runtime_listener_fixture', 3)
        dispatch()
        assert child_status()[0] == before_retry + 1 and child_status()[3] == 5
        # Connect alone cannot switch the owner. Stock manual selection first
        # disconnects A, then connects B while A's cleanup may still be pending.
        m.put(module + 0x108, 1);m.put(physical_rows, physical_b)
        m.u.mem_write(incoming, bytes(other_usb_copy))
        run(0x16ec80, proxy, other_id, incoming)
        before_selection, stock_before = child_status(), len(stock_calls)
        thread[0] = 43
        run(0x165380, controller, other_id, 0)
        thread[0] = 42
        dispatch()
        assert child_status() == before_selection
        assert len(stock_calls) == stock_before
        before_connect_listener = listener_report()
        thread[0] = 43
        for index in range(65):
            run(0x165380, controller, wlan_id if index % 2 else other_id, index % 2)
        thread[0] = 42
        dispatch()
        assert child_status() == before_selection and listener_report() == before_connect_listener
        assert len(stock_calls) == stock_before and not status()[2]
        assert not run(0x168ca4, proxy, wlan_id, SI_FLAG_DEACTIVATED)
        run(0x165348, controller, wlan_id)
        run(0x165380, controller, other_id, 0)
        stopped_status = child_status()
        assert stopped_status[1] > before_selection[1] and stopped_status[3] == 6
        thread[0] = 43
        for index in range(65):
            run(0x165380, controller, wlan_id if index % 2 else other_id, 0)
        thread[0] = 42
        dispatch()
        assert len(stock_calls) == stock_before and not status()[2]
        child_status(1)
        dispatch()
        assert stock_calls[-1][0] == 0x165380 and stock_calls[-1][1][1:3] == (other_id, 0), stock_calls[-3:]
        assert m.get(row_map[other_id] + 8 + 0x14) == 1
        # No queued target may later stop/revive another session. Actually
        # reserve the selected USB child, then verify several subsequent drains.
        m.put(proxy + 0x4d8, 0);m.put(proxy + 0x4e8, other_id)
        m.put(controller + 0x11d0, 2)
        child_status(0)
        assert run(0x184b60, running) == 1
        selected_usb_status = child_status()
        dispatch();dispatch()
        assert child_status() == selected_usb_status
        # The reverse manual path also waits for USB cleanup before WLAN.
        run(0x165348, controller, other_id)
        child_status(1)
        dispatch();dispatch()
        assert child_status()[2:] == (0, 0)
        assert run('si_runtime_oracle_stale_mmi_snapshot') == 1
        thread[0] = 43
        run(0x165380, controller, wlan_id, 0)
        thread[0] = 42
        dispatch()
        assert child_status()[0] == selected_usb_status[0] + 1
        assert child_status()[2] == 2
        run(0x169974, proxy, other_id)
        m.put(module + 0x108, 0)
        child_status(0)
        run(0x165380, controller, wlan_id, 0)
        dispatch()
        run('si_runtime_listener_fixture', 3)
        dispatch()
        assert child_status()[3] == 5
        before_stops, before_listener = child_status()[1], listener_report()
        run('si_runtime_bt_fixture', 7)  # Another bootstrap cannot preempt Wi-Fi.
        dispatch()
        assert child_status()[1] == before_stops and child_status()[3] == 5
        assert listener_report() == before_listener  # No endpoint leaked to new source.
        run('si_runtime_bt_fixture', 5)
        dispatch()
        assert child_status()[1] == before_stops and child_status()[3] == 5
        assert wlan_id in row_map
        assert any('BT bootstrap released reason=wifi_owned' in item for item in logs)
        run(0x165328, controller, 1)  # Real SI takeover remains authoritative.
        dispatch()
        assert child_status()[1] > before_stops and child_status()[3] == 6
        child_status(1)
        dispatch()
        assert child_status()[2] == 0 and wlan_id not in row_map
        return {'connect_alone_never_stops_usb_or_wlan_owner': True,
                'connect_burst_and_cleanup_target_are_bounded': True,
                'manual_disconnect_then_connect_both_transports': True,
                'manual_connect_before_bt_discovery_matches_only_requested_id': True,
                'bt_autostart_cannot_take_usb_owner': True,
                'connect_after_cleanup_uses_live_admission_revision': True,
                'repeated_usb_observation_keeps_running_phone_identity': True,
                'identity_publication_drift_duplicates_and_private_values_redacted': True,
                'early_usb_insert_preserves_wlan_and_forwards_other_phone': True,
                'early_usb_remove_preserves_wlan_and_retires_physical_inventory': True,
                'already_attached_usb_unplug_preserves_running_wifi': True,
                'usb_removal_producer_preserves_running_wifi': True,
                'usb_removal_event_scope_and_usb_child_passthrough': True,
                'usb_arrival_preserves_running_wifi_same_and_other_phone': True,
                'usb_updates_do_not_fill_control_queue': True,
                'usb_remove_preserves_running_wifi': True,
                'usb_foreign_phone_published_without_preemption': True,
                'same_phone_usb_observation_survives_teardown': True,
                'explicit_foreign_usb_selection_waits_for_cleanup': True,
                'user_ended_blocks_fresh_bt_epoch': True,
                'explicit_disconnect_after_usb_still_stops_wifi': True,
                'bt_loss_after_started_preserves_wifi': True,
                'new_bt_offer_does_not_preempt_or_receive_wifi_endpoint': True,
                'si_takeover_after_bt_loss_still_stops_wifi': True,
                'managed_native_launch_delegated_to_actor': True,
                'duplicate_launch_refused': True, 'foreign_mmi_waits_for_si': True,
                'native_command_waits_for_cleanup': True, 'other_apps_use_native_trampoline': True,
                'duplicate_mmi_ignored': True, 'selected_row_retained_through_cleanup': True,
                'selected_device_notification_waits_for_cleanup': True,
                'updated_row_payload_copied_before_defer': True,
                'bt_bootstrap_retained_and_acked_on_si': True, 'bt_source_loss_clears_before_lost_event': True,
                'exclusive_bt_offer_materializes_wlan_and_routes_actor': True,
                'bt_loss_stops_child_before_wlan_row_removal': True,
                'manager_endpoint_waits_for_native_setup': True,
                'native_stop_revokes_bt_listener_before_cleanup': True,
                'managed_wlan_disconnect_stops_before_and_after_setup': True,
                'listed_wlan_disconnect_preserves_intent': True,
                'factory_and_bt_loss_stop_causes_logged': True,
                'boundaries': 'actor, transport, reviewed profile match are mocks; no PID/spawn proof'}
    # Without the managed profile, foreign callers never run native lifecycle or
    # MMI callbacks directly: they queue and reach the original entry on SI.
    argument = MEMORY + 0xc200
    m.put(argument, 0)
    m.put(argument + 4, 1)
    thread[0] = 43
    run(0x1651e0, controller, argument, argument + 4)
    run(0x165348, controller, 100)
    assert not stock_calls and queued
    thread[0] = 42
    dispatch_queued()
    assert [call[0] for call in stock_calls] == [0x1651e0, 0x165348], stock_calls
    assert stock_calls[1][1][1] == 100
    # Execute the actual new constructor/producer/destructor gateways and native
    # bodies. Native AO member construction/destruction and delete are mocked;
    # the original app-ID-only AO sender must never execute for managed CarPlay.
    m.calls[0x12b038] = lambda: m.ret(m.args()[0])
    m.calls[0x12afc8] = lambda: m.ret(m.args()[0])
    m.calls[0x1154d8] = lambda: m.ret()
    m.calls[0x12af98] = lambda: (_ for _ in ()).throw(
        AssertionError('Managed child used app-ID-only native AO sender'))
    callback, exit_status = allocate(64), allocate(12)
    before_exit = len(stock_calls)
    assert run(0x18acd4, callback, 0) == callback
    m.u.mem_write(exit_status, bytes(12))
    thread[0] = 43
    run(0x18aaf8, callback, exit_status)
    assert not queued and len(stock_calls) == before_exit
    exited_process = allocate(16)
    m.put(exited_process + 8, 0xffffffff)
    m.put(exited_process + 12, 314159)
    m.u.mem_write(exit_status, struct.pack('<BB2xiI', 1, 0, 23, exited_process))
    run(0x18aaf8, callback, exit_status)
    assert process_exit_logs[-1] == {'pid': 314159, 'kind': 'exit_code', 'value': 23, 'signaled': 0}
    assert queued and len(stock_calls) == before_exit
    thread[0] = 42
    run(0x18ac50, callback)
    # The allocator reuses the callback address for the same app. The queued
    # old exit cannot acquire the new identity at the controller front door.
    assert run(0x18acd4, callback, 0) == callback
    run(0x1660e4, controller, 0)
    assert len(stock_calls) == before_exit
    dispatch_queued()
    assert len(stock_calls) == before_exit
    thread[0] = 43
    m.u.mem_write(exit_status, struct.pack('<BB2xiI', 1, 1, 11, exited_process))
    run(0x18aaf8, callback, exit_status)
    assert process_exit_logs[-1] == {'pid': 314159, 'kind': 'signal', 'value': 11, 'signaled': 1}
    assert queued and len(stock_calls) == before_exit
    thread[0] = 42
    dispatch_queued()
    assert len(stock_calls) == before_exit + 1 and stock_calls[-1][0] == 0x1660e4
    run(0x18ac50, callback)
    assert not any('refusing unsafe' in line for line in logs), logs
    # Actual compiled managed arm/cancel gateways; pthread creation and clock
    # are explicit mocks here. The real producer is covered by host sanitizers.
    assert not timer_fixture['creates']
    native_timer_calls = []
    for entry in (0x1720f0, 0x17182c):
        m.calls[originals[entry]] = lambda entry=entry: (
            native_timer_calls.append((entry, m.args()[:3])), m.ret())[-1]
    timer_controller = controller + 0xe78
    run(0x1720f0, timer_controller, 0, 2)
    assert native_timer_calls[-1][0] == 0x1720f0
    info = allocate(0xa0)
    m.put(info + 8, callback)
    m.put(info + 0x50, 100)
    m.put(info + 0x54, 200)
    m.put(info + 0x58, 0xffffffff)
    timer_fixture['enabled'] = True
    assert run(compiled.symbol('si_runtime_oracle_timer_mode')['value'], info, callback) == 1
    def timer_status():
        run(compiled.symbol('si_runtime_oracle_timer_status')['value'], MEMORY + 0xe800)
        return struct.unpack('<8I', m.u.mem_read(MEMORY + 0xe800, 32))
    run(0x1720f0, timer_controller, 0, 2)
    assert timer_status() == (1, 1, 0, 1000100, 0, 2, 1, 0)
    assert native_timer_calls[-1][0] == 0x17182c  # Cancels stock, never arms it.
    assert timer_fixture['creates'] == 1
    run(0x1720f0, timer_controller, 0, 1)
    assert timer_status()[1:7] == (2, 0, 1030000, 0, 1, 1)
    run(0x17182c, timer_controller, 0)
    assert timer_status()[1] == 0 and not timer_status()[6]
    m.put(info + 0x50, 0)
    run(0x1720f0, timer_controller, 0, 2)
    assert not timer_status()[6]  # Native startup timeout=0 disables registration.
    run(0x1720f0, timer_controller, 0, 4)
    assert timer_status()[1:7] == (3, 0, 1000000, 0, 4, 1)
    run(0x1720f0, timer_controller, 1, 2)
    assert native_timer_calls[-1][0] == 0x1720f0  # Other native apps retain stock.
    before = len(native_timer_calls)
    thread[0] = 43
    run(0x1720f0, timer_controller, 0, 2)
    run(0x17182c, timer_controller, 0)
    thread[0] = 42
    assert len(native_timer_calls) == before and timer_status()[1] == 3
    assert run(compiled.symbol('si_runtime_oracle_timer_close')['value']) == 1
    assert timer_status()[6:8] == (0, 1)
    # Independent controller fence, using actual saved enqueue/Creator paths.
    # The COMM queue retained/order behavior remains an explicit deque mock.
    dispatch_queued() if queued else None
    assert run(compiled.symbol('si_runtime_oracle_wake')['value']) == 1
    ticket = MEMORY + 0xe840
    assert run(compiled.symbol('si_runtime_oracle_fence')['value'], ticket) == 1
    assert struct.unpack('<Q', m.u.mem_read(ticket, 8)) == (1,)
    assert len(queued) == 2
    assert m.u.mem_read(queued[-1] + 0x18, 1) == b'\x01'
    assert run(compiled.symbol('si_runtime_oracle_fence_status')['value'], ticket) == 1
    dispatch(queued.popleft())  # Coalesced ordinary wake cannot complete marker.
    assert run(compiled.symbol('si_runtime_oracle_fence_status')['value'], ticket) == 1
    dispatch(queued.popleft())
    assert run(compiled.symbol('si_runtime_oracle_fence_status')['value'], ticket) == 2
    assert not publications
    return {'foreign_native_callbacks_run_only_on_si': True,
            'compiled_controller_fence_saved_creator_dispatch': 'PASS (COMM ordering mocked)',
            'managed_timer_arm_cancel_gateways': 'PASS (worker/clock mocked)',
            'legacy_timer_path_does_not_start_private_worker': True,
            'child_constructor_producer_destructor_gateways': True,
            'same_pointer_old_exit_rejected_before_stock': True,
            'untagged_process_dead_rejected_after_managed_launch': True,
            'child_exit_delivery_only_on_si': True,
            'process_exit_diagnostic_vectors': process_exit_logs,
            'runtime_constructor_and_%d_live_entries' % len(RANGES): 'PASS',
            'wireless_stock_usb_dio_calls': 0,
            'si_sha256': SI_HASH, 'oracle_sha256': digest,
            'prepared_host_initial_text_rx': True,
            'prepared_host_sha256': hashlib.sha256(prepare(si.raw)).hexdigest(),
            'scope': 'OS/string/digest/persisted operations mocked; prepared PF_W loader mapping requires HU validation'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('si', 'util', 'comm', 'oracle'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    paths = (args.si, args.util, args.comm, args.oracle)
    from tools.firmware.emulate_p5092_child_binding import verify_registry_layout, verify as verify_binding
    from tools.firmware.emulate_p5092_child_registration import verify as verify_registration, verify_assigned_reply_lifecycle
    from tools.firmware.emulate_p5092_process_status import verify as verify_process_status
    from tools.firmware.emulate_p5092_child_adapter import verify_comm_startup
    rendered = json.dumps({'process_exit_status_abi': verify_process_status(args.util.parent / 'libosal.so'),
                           'comm_startup_contract': verify_comm_startup(args.si, args.oracle.parent / 'child-native-abi-oracle.so'),
                           'constructed_registration_binding': verify_registration(
                               args.si, args.comm, 0,
                               binding_oracle_path=args.oracle.parent / 'child-binding-abi-oracle.so', assigned_reply=True),
                           'assigned_reply_lifecycle': verify_assigned_reply_lifecycle(
                               args.si, args.comm, args.oracle.parent / 'child-registration-abi-oracle.so'),
                           'registry_factory_layout': verify_registry_layout(args.si),
                           'registration_binding': verify_binding(args.comm, args.oracle.parent / 'child-binding-abi-oracle.so'),
                           'integration': verify(*paths),
                           'managed_gateway': verify(*paths, managed_gateway=True),
                           'logger_failure': verify(*paths, log_start_failed=True),
                           'entry_protection_refusal': verify(*paths, entry_write_refused=True),
                           'stock_host_refusal': verify(*paths, original_host=True),
                           'reject_modified_executable_segment': [verify(*paths, changed=n)
                                                                  for n in ('si', 'util', 'comm')]},
                          indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end='')
