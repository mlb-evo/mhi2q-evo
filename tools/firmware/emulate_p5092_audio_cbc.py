#!/usr/bin/env python3
"""Execute pinned P5092 CBCFrame packet boundaries with synthetic keys only.

The stock ARM implements key selection, IV ownership, block/tail lengths and
copying. Its low-level AES/libc calls are explicit mocks using host cryptography.
This proves framing/ABI decisions, not real phone interoperability or QNX output.
"""
import argparse
import json
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_loader import plt_import
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK

AUDIO_FORMAT_TO_ASBD = 0x2BDA0
AUDIO_ASBD_BYTES = 36
AEABI_ULCMP = 0x1B0D0
CBC_INIT = 0x31AAC
CBC_UPDATE = 0x31D94
CBC_IV_OFFSET = 0xF8
CBC_ENCRYPT_OFFSET = 0xF4
IMPORTS = {0x1A3D4: 'aes_init', 0x1A440: 'aes_decrypt_key128',
           0x18A54: 'aes_encrypt_key128', 0x18E5C: 'memcpy',
           0x1A02C: 'aes_cbc_decrypt', 0x1A3E0: 'aes_cbc_encrypt'}


def verify_pcm_receive(elf):
    """Run the complete receive/byte-order branch of _MainAltAudioThread.

    Network and jitter allocation/delivery are explicit mocks. Swap16Mem is
    real saved ARM. There is no cipher call on this branch.
    """
    import struct
    from tools.firmware.emulate_p5092_si_manager import STOP
    m = Machine(elf)
    node, stream, jitter = OBJECT, OBJECT + 0x1000, OBJECT + 0x2000
    node_result, size_result = STACK + 0x7c, STACK + 0x78
    expected = [b'']
    def allocate():
        owner, result, _, _ = m.args()
        assert owner == jitter and result == node_result
        m.put(result, node)
        m.ret()
    def receive():
        fd, buffer, capacity, result = m.args()
        assert fd == 9 and buffer == node + 8 and capacity == 1472 and result == size_result
        wire = bytes.fromhex('806000010000010000000002') + expected[0]
        m.u.mem_write(buffer, wire)
        m.put(result, len(wire))
        m.ret()
    def deliver():
        owner, ready, _, _ = m.args()
        assert owner == jitter and ready == node
        assert m.get(node + 0x5c8) == len(expected[0])
        assert m.get(node + 0x5d0) == node + 20
        assert bytes(m.u.mem_read(node + 20, len(expected[0]))) == b''.join(
            expected[0][at:at+2][::-1] for at in range(0, len(expected[0]), 2))
        # The entire packet branch has completed; avoid entering select again.
        m.u.reg_write(m.pc, STOP)
    for address, name in ((0x197b0, 'RTPJitterBufferGetFreeNode'),
                           (0x1aa88, 'SocketRecvFrom'), (0x1b538, 'Swap16Mem'),
                           (0x18910, 'RTPJitterBufferPutBusyNode')):
        assert plt_import(elf, address) == name
    m.calls.update({0x197b0: allocate, 0x1aa88: receive,
                    0x1b538: lambda: m.u.reg_write(m.pc, 0x741f4), 0x18910: deliver})
    for n in (2, 4, 638, 1408):
        expected[0] = bytes(at % 256 for at in range(n))
        m.put(STACK + 0x38, jitter)
        m.put(STACK + 0x48, node_result)
        m.put(STACK + 0x3c, stream)
        m.put(STACK + 0x4c, size_result)
        m.put(stream + 0x10, 9)
        m.run(0x263fc)
    return 4


def verify_pcm_transmit(elf):
    """Execute stock header/Swap16Mem/send branch with synthetic ring/socket.

    Start after ring availability/packet sizing. The real ARM instructions
    create every RTP header byte and swap payload. Only sendto is intercepted.
    """
    import struct
    from unicorn.arm_const import (UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6,
                                    UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R11)
    from tools.firmware.emulate_p5092_si_manager import STOP
    m = Machine(elf)
    stream, source, peer = OBJECT, OBJECT + 0x2000, OBJECT + 0x3000
    expected = [None]
    assert plt_import(elf, 0x1b538) == 'Swap16Mem'
    assert plt_import(elf, 0x1891c) == 'sendto'
    def send():
        fd, wire, size, flags = m.args()
        header, pcm = expected[0]
        assert fd == 9 and flags == 0 and size == len(header) + len(pcm)
        assert m.get(STACK) == peer and m.get(STACK + 4) == 28
        assert bytes(m.u.mem_read(wire, size)) == header + b''.join(
            pcm[at:at+2][::-1] for at in range(0, len(pcm), 2)), (bytes(m.u.mem_read(wire, min(size, 32))).hex(), header.hex(), size)
        m.u.reg_write(m.pc, STOP)
    def swap():
        source_at, count, destination, _ = m.args()
        assert bytes(m.u.mem_read(source_at, count)) == expected[0][1], (hex(source_at), count)
        m.u.reg_write(m.pc, 0x741f4)
    m.calls[0x1b538] = swap
    m.calls[0x1891c] = send
    cases = 0
    for n in (2, 320, 640, 1440):
        pcm = bytes(at % 256 for at in range(n))
        for seq, timestamp in ((0, 0), (65535, 0xffffff00)):
            header = struct.pack('>BBHII', 0x80, 100, seq, timestamp, 0)
            expected[0] = header, pcm
            m.u.mem_write(source, pcm)
            m.put(stream + 0xb14, source)
            m.put(stream + 0xb20, 0xffff)
            m.put(stream + 0x2e0, 9)
            m.put(stream + 0xb48, 28)
            m.put(STACK + 0x10, 100)
            m.put(STACK + 0x14, STACK + 0x30)
            m.put(STACK + 0x1c, STACK + 0x3c)
            for reg, value in ((UC_ARM_REG_R4, stream), (UC_ARM_REG_R5, timestamp),
                               (UC_ARM_REG_R6, n), (UC_ARM_REG_R7, 0),
                               (UC_ARM_REG_R8, seq), (UC_ARM_REG_R11, peer)):
                m.u.reg_write(reg, value)
            m.run(0x23a30)
            cases += 1
    return cases


def verify(path):
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    elf = SavedELF(path, EXPECTED_SHA256)
    for address, name in IMPORTS.items():
        assert plt_import(elf, address) == name
    m = Machine(elf)
    key = bytes(range(16))
    iv = bytes(range(16, 32))
    context, key_at, iv_at, src, out = (OBJECT + i * 0x1000 for i in range(5))
    m.u.mem_write(key_at, key)
    m.u.mem_write(iv_at, iv)
    selected, calls = [], []

    def select(encrypt):
        p, ctx, _, _ = m.args()
        assert ctx == context and bytes(m.u.mem_read(p, 16)) == key
        selected.append(encrypt)
        m.ret()

    def copy():
        dst, p, n, _ = m.args()
        m.u.mem_write(dst, bytes(m.u.mem_read(p, n)))
        m.ret(dst)

    def cbc(encrypt):
        p, dst, n, vector = m.args()
        assert m.get(m.u.reg_read(m.sp)) == context
        assert n and n % 16 == 0
        assert bytes(m.u.mem_read(vector, 16)) == iv, 'IV was not reset per packet'
        assert vector != context + CBC_IV_OFFSET, 'stock IV must not be mutated'
        cipher = Cipher(algorithms.AES(key), modes.CBC(iv))
        operation = cipher.encryptor() if encrypt else cipher.decryptor()
        data = bytes(m.u.mem_read(p, n))
        result = operation.update(data) + operation.finalize()
        m.u.mem_write(dst, result)
        # Emulate the primitive updating its IV; packet wrapper must isolate it.
        m.u.mem_write(vector, result[-16:] if encrypt else data[-16:])
        calls.append((encrypt, n))
        m.ret()

    m.calls.update({0x1A3D4: lambda: m.ret(),
                    0x1A440: lambda: select(False), 0x18A54: lambda: select(True),
                    0x18E5C: copy, 0x1A02C: lambda: cbc(False),
                    0x1A3E0: lambda: cbc(True)})
    cases = 0
    for encrypt in (False, True):
        assert m.run(CBC_INIT, context, key_at, iv_at, int(encrypt)) == 0
        assert selected[-1] == encrypt and m.get(context + CBC_ENCRYPT_OFFSET) == encrypt
        for n in (0, 1, 15, 16, 17, 31, 32, 33, 257):
            plain = bytes(i % 256 for i in range(n))
            blocks = n - n % 16
            cipher = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
            sealed = cipher.update(plain[:blocks]) + cipher.finalize() + plain[blocks:]
            expected, wire = (sealed, plain) if encrypt else (plain, sealed)
            for _ in range(2):
                m.u.mem_write(src, wire or b'\0')
                m.u.mem_write(out, bytes(n + 16))
                before = len(calls)
                assert m.run(CBC_UPDATE, context, src, n, out) == 0
                assert bytes(m.u.mem_read(out, n)) == expected
                assert len(calls) - before == bool(blocks)
                assert bytes(m.u.mem_read(context + CBC_IV_OFFSET, 16)) == iv
                cases += 1
    # QNX's exported ASBD is nine 32-bit words. These literal expectations
    # establish signed/packed S16LE device format; RTP wire byte order requires
    # the separate receive/send Swap16Mem call sites, not an ASBD inference.
    import struct
    assert plt_import(elf, AEABI_ULCMP) == '__aeabi_ulcmp'
    def compare():
        low, high, other_low, other_high = m.args()
        a, b = low | (high << 32), other_low | (other_high << 32)
        m.ret((a > b) - (a < b))
    m.calls[AEABI_ULCMP] = compare
    for bits, expected in ((0x10, (16000, 0x6c70636d, 12, 2, 1, 2, 1, 16, 0)),
                           (0x8000, (48000, 0x6c70636d, 12, 4, 1, 4, 2, 16, 0))):
        assert m.run(AUDIO_FORMAT_TO_ASBD, bits, 0, out, out + 64) == 0
        assert struct.unpack('<9I', bytes(m.u.mem_read(out, AUDIO_ASBD_BYTES))) == expected
        assert m.get(out + 64) == 16
    pcm_cases = verify_pcm_receive(elf)
    transmit_cases = verify_pcm_transmit(elf)
    return {'status': 'PASS', 'pcm_rtp_cases': pcm_cases, 'pcm_transmit_cases': transmit_cases, 'firmware_sha256': elf.sha256, 'synthetic_cases': cases,
            'verified': ['AES-128 CBC full blocks', 'plaintext tail', 'IV reset per packet',
                         'exported four-argument init/update ABI', 'PCM16k mono and PCM48k stereo ASBD',
                         'main/alt RTP payload BE16 to jitter LE16 without a cipher call',
                         'main PCM transmit header and LE16 to BE16 send without a cipher call'], 'hardware_validated': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.library), indent=2))
