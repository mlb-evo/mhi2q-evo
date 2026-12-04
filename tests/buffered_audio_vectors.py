"""Independent original-construction ChaCha20-Poly1305 APAP vectors, plus
legacy buffered RTP vectors (IETF nonce, timestamp/SSRC AAD) in ARGV[1].rtp."""
from pathlib import Path
import struct
import sys
from Crypto.Cipher import ChaCha20_Poly1305

key = bytes(range(32))
header = struct.pack('>qI', -1024, 48000) + bytes.fromhex('ffffff')
nonce = bytes.fromhex('efcdab8967452301')


def packet(plain, extension=True, h=header):
    cipher = ChaCha20_Poly1305.new(key=key, nonce=nonce)
    cipher.update(h[:12] if extension else h[4:12])
    data, tag = cipher.encrypt_and_digest(plain)
    return h + data + tag + nonce


def tlv(tag, value):
    assert len(value) < 128
    return bytes([tag, len(value)]) + value


trim = tlv(4, struct.pack('>qI', 1, 1000)) + tlv(5, struct.pack('>qI', 2, 1000))
valid = packet(trim + b'\0\1\2\3')
vectors = [(1, valid), (1, packet(b'\1\2\3', False)),
           (1, packet(tlv(2, b'\x17') + tlv(8, b'\4\0') + b'\0abc')),
           (1, packet(tlv(63, b'unknown') + b'\0abc')),
           (0, valid[:-1]),
           (0, valid[:-9] + bytes([valid[-9] ^ 1]) + valid[-8:]),
           (0, packet(bytes.fromhex('80808080808080808002'))),
           (0, packet(b'\2\x7fshort')),
           (0, packet(tlv(2, b'\x41') + b'\0abc')),
           (0, packet(tlv(8, b'\3\xff') + b'\0abc')),
           (0, packet(tlv(2, b'\x17') + tlv(2, b'\x17') + b'\0abc')),
           (0, packet(b'\0' + bytes(2049))),
           (0, packet(b'\0abc', h=struct.pack('>qI', 0, 0) + bytes(3))),
           (0, packet(tlv(18, bytes.fromhex('05021210')) + b'\0abc')),
           (0, packet(tlv(11, bytes(11)) + b'\0abc')),
           (0, packet(tlv(4, bytes(11)) + b'\0abc')),
           (1, packet(tlv(17, bytes.fromhex('ffffffffffffffff')) + b'\0abc')),
           (1, packet(b'\0')),
           (0, packet(b'\2\1\x17'))]
Path(sys.argv[1]).write_bytes(b''.join(bytes([ok]) + struct.pack('>I', len(p)) + p
                                      for ok, p in vectors))


def rtp(plain, sequence=0xfedcba, timestamp=0x89abcdef, ssrc=0x01020304):
    """Shairport buffered RTP: 24-bit sequence in bytes 1-3, AAD = timestamp+SSRC,
    trailing 8-byte nonce zero-prefixed to 12 bytes; no length prefix here."""
    head = bytes([0x80]) + sequence.to_bytes(3, 'big') + struct.pack('>II', timestamp, ssrc)
    cipher = ChaCha20_Poly1305.new(key=key, nonce=bytes(4) + nonce)
    cipher.update(head[4:12])
    data, tag = cipher.encrypt_and_digest(plain)
    return head + data + tag + nonce


good = rtp(b'\1\2\3')
rtp_vectors = [(1, good),
               (0, good[:4] + bytes([good[4] ^ 1]) + good[5:]),
               (0, good[:-1]),
               # Authenticated empty record: the track-start marker of the
               # 2026-12-03 WLAN car log. Accepted with no access unit.
               (1, rtp(b'')),
               (0, rtp(b'')[:4] + bytes([rtp(b'')[4] ^ 1]) + rtp(b'')[5:])]
Path(sys.argv[1] + '.rtp').write_bytes(b''.join(bytes([ok]) + struct.pack('>I', len(p)) + p
                                                for ok, p in rtp_vectors))
