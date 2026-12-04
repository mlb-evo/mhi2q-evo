#!/bin/sh
# Host only: independently generated Python cryptography fixtures; no HU access.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-screen.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${PAIR_TEST_PYTHON:-python3}" - "$work/vectors" <<'PY'
import sys, struct
from pathlib import Path
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
key=HKDF(algorithm=hashes.SHA512(),length=32,salt=b'DataStream-Salt18446744073709551615',info=b'DataStream-Output-Encryption-Key').derive(bytes(range(32)))
plain=bytes.fromhex('00000003650102000000024103')
out=bytearray()
for counter,body in [(0,plain),(1,plain),(2**64-1,plain),(0,b'\0\0\0\x09\x65')]:
    header=struct.pack('<I',len(body)+16)+bytes(124)
    out+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),body,header)
Path(sys.argv[1]).write_bytes(out)
for width in (1,2,4):
    config=bytes([1,66,0,30,0xfc+width-1,0xe1,0,4,0x67,0x42,0,30,1,0,2,0x68,0xce])
    wire=struct.pack('<I',len(config))+b'\1'+bytes(123)+config
    for counter in (0,1):
        frame=(3).to_bytes(width,'big')+bytes.fromhex('650102')+(2).to_bytes(width,'big')+bytes.fromhex('4103')
        header=struct.pack('<I',len(frame)+16)+bytes(124)
        wire+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),frame,header)
    Path(sys.argv[1]+str(width)).write_bytes(wire)
wire=bytearray()
for counter,frame in ((2,plain[:4]+b'\x41'+plain[5:]),
                      (3,bytes.fromhex('00000003650708000000024103'))):
    header=struct.pack('<I',len(frame)+16)+bytes(124)
    wire+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),frame,header)
Path(sys.argv[1]+'resync').write_bytes(wire)
# Independently construct a baseline SPS with 1440x464 macroblocks, crop to 456.
def ue(v):
    word=bin(v+1)[2:]
    return '0'*(len(word)-1)+word
def ebsp(bits):
    bits+='1'
    bits+='0'*((-len(bits))%8)
    raw=int(bits,2).to_bytes(len(bits)//8,'big');out=bytearray();zeros=0
    for byte in raw:
        if zeros==2 and byte<=3:out.append(3);zeros=0
        out.append(byte);zeros=zeros+1 if byte==0 else 0
    return bytes(out)
sps=bytes([0x67])+ebsp(f'{66:08b}{0:08b}{30:08b}'+ue(0)+ue(0)+ue(0)+ue(0)+ue(1)+'0'+ue(89)+ue(28)+'11'+'1'+ue(0)+ue(0)+ue(0)+ue(4)+'0')
pps=bytes([0x68])+ebsp(ue(0)+ue(0)+'00'+ue(0)+ue(0)+ue(0)+'000'+ue(0)+ue(0)+ue(0)+'100')
config=bytes([1,66,0,30,255,225])+len(sps).to_bytes(2,'big')+sps+b'\1'+len(pps).to_bytes(2,'big')+pps
wire=struct.pack('<I',len(config))+b'\1'+bytes(123)+config
for counter in (0,1):
    header=struct.pack('<I',len(plain)+16)+bytes(124)
    wire+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),plain,header)
Path(sys.argv[1]+'geo').write_bytes(wire)
Path(sys.argv[1]+'sps').write_bytes(sps)
# Main supervisor uses the supported 1024x480 MMI geometry.
main_sps=bytes([0x67])+ebsp(f'{66:08b}{0:08b}{30:08b}'+ue(0)*4+ue(1)+'0'+ue(63)+ue(29)+'1100')
main_config=bytes([1,66,0,30,255,225])+len(main_sps).to_bytes(2,'big')+main_sps+b'\1'+len(pps).to_bytes(2,'big')+pps
main_wire=struct.pack('<I',len(main_config))+b'\1'+bytes(123)+main_config
for counter in (0,1):
    header=struct.pack('<I',len(plain)+16)+bytes(124)
    main_wire+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),plain,header)
Path(sys.argv[1]+'main').write_bytes(main_wire)

wire=struct.pack('<I',len(config))+b'\1'+bytes(123)+config
for counter in (0,1,2):
    frame=plain if counter==1 else plain[:4]+b'\x41'+plain[5:]
    header=struct.pack('<I',len(frame)+16)+bytes(124)
    wire+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+struct.pack('<Q',counter),frame,header)
    if counter==0:wire+=struct.pack('<I',len(config))+b'\1'+bytes(123)+config
Path(sys.argv[1]+'idr').write_bytes(wire)

PY
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/screen_aead_test.c \
    src/carplay_video_service/screen_aead.c src/common/crypto/aes.c \
    src/common/iap2/iap2_tunnel_key.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/test"
"$work/test" "$work/vectors"

"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_screen_rx_test.c src/carplay_video_decoder/media.c \
    src/carplay_video_service/main_video/geometry.c src/carplay_video_service/main_video/screen_parser.c src/carplay_video_service/screen_aead.c src/common/crypto/aes.c \
    src/common/iap2/iap2_tunnel_key.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/rx-test"
for width in 1 2 4; do
    "$work/rx-test" "$work/vectors$width" "$work/decoder.apv1"
done
"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_screen_live_test.c src/carplay_video_decoder/media.c \
    src/carplay_video_service/main_video/apv_delivery.c src/carplay_video_service/main_video/geometry.c src/carplay_video_service/main_video/screen_parser.c \
    src/carplay_video_service/screen_aead.c src/common/crypto/aes.c src/common/iap2/iap2_tunnel_key.c \
    src/common/crypto/crypto_primitives.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/live-test"
"$work/live-test" "$work/vectors4"
"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_screen_session_test.c src/carplay_video_decoder/media.c \
    src/carplay_video_service/main_video/session.c src/carplay_video_service/main_video/apv_delivery.c \
    src/carplay_video_service/main_video/geometry.c src/carplay_video_service/main_video/screen_parser.c src/carplay_video_service/screen_aead.c src/common/crypto/aes.c \
    src/common/iap2/iap2_tunnel_key.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/session-test"
"$work/session-test" "$work/vectors4" "$work/vectorsresync"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_decoder_child_test.c \
    src/carplay_video_service/main_video/decoder_child.c -o "$work/child-test"
"$work/child-test" "$work/child-test"
"${CC:-cc}" -D_POSIX_C_SOURCE=200809L -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_video_supervisor_test.c src/carplay_video_decoder/media.c \
    src/carplay_video_service/main_video/supervisor.c src/carplay_video_service/main_video/decoder_child.c \
    src/carplay_video_service/main_video/session.c src/carplay_video_service/main_video/apv_delivery.c \
    src/carplay_video_service/main_video/geometry.c src/carplay_video_service/main_video/screen_parser.c src/carplay_video_service/screen_aead.c src/common/crypto/aes.c \
    src/common/iap2/iap2_tunnel_key.c src/common/crypto/crypto_primitives.c \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/supervisor-test"
"$work/supervisor-test" "$work/supervisor-test" "$work/vectorsmain"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/common tests/wireless_screen_geometry_test.c \
    src/carplay_video_service/main_video/session.c src/carplay_video_service/main_video/apv_delivery.c \
    src/carplay_video_service/main_video/geometry.c src/carplay_video_service/main_video/screen_parser.c \
    src/carplay_video_service/screen_aead.c src/common/crypto/aes.c src/common/iap2/iap2_tunnel_key.c \
    src/common/crypto/crypto_primitives.c third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c -o "$work/geometry-test"
"$work/geometry-test" "$work/vectorssps" "$work/vectorsidr"
