#!/bin/sh
# Host only. Independent cryptography vectors, never private audio or HU access.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-audio.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${PAIR_TEST_PYTHON:-python3}" - "$work/vectors" <<'PY'
import sys,struct
from pathlib import Path
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
key=HKDF(algorithm=hashes.SHA512(),length=32,salt=b'DataStream-Salt18446744073709551615',info=b'DataStream-Output-Encryption-Key').derive(bytes(range(32)))
data=bytearray()
for index,counter in enumerate((0,1,2,65,2**64-1,3,3,3,4)):
    header=struct.pack('>BBHII',0x90 if index==8 else 0x80,100,counter&65535,0xffffffff,8 if index==5 else 7)
    nonce=struct.pack('<Q',counter)
    plain=b'\x01\x02\x03' if index==6 else b'\x01\x02\x03\x04'
    packet=header+ChaCha20Poly1305(key).encrypt(bytes(4)+nonce,plain,header[4:])+nonce
    data+=bytes([len(packet)])+packet
Path(sys.argv[1]).write_bytes(data)
packets=bytearray()
for counter in range(18):
    header=struct.pack('>BBHII',0x80,100,counter,(0xfffffff0+counter*480)&0xffffffff,7)
    nonce=struct.pack('<Q',counter)
    packets+=header+ChaCha20Poly1305(key).encrypt(bytes(4)+nonce,bytes([counter])*1920,header[4:])+nonce
Path(sys.argv[1]+'udp').write_bytes(packets)
PY
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    src/common/wireless_audio/wireless_audio_codec.c tests/wireless_audio_codec_test.c -o "$work/test"
"$work/test" "$work/vectors"

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    src/common/wireless_audio/wireless_audio_codec.c src/carplay_audio_service/audio_session.c \
    tests/wireless_audio_session_test.c -o "$work/session"
"$work/session" "$work/vectors"udp
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    src/common/wireless_audio/wireless_audio_codec.c src/carplay_audio_service/pcm_output.c \
    src/common/async_log.c tests/carplay_pcm_output_test.c -o "$work/qnx-mock"
"$work/qnx-mock"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs tests/carplay_phone_playout_test.c \
    src/carplay_audio_service/pcm_output.c src/common/async_log.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    src/common/wireless_audio/wireless_audio_codec.c \
    third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c \
    -o "$work/phone-playout"
"$work/phone-playout"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -Itests/audio_qnx_stubs third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/common/iap2/iap2_tunnel_key.c \
    src/common/wireless_audio/wireless_audio_codec.c tests/wireless_audio_driver_stub.c \
    src/common/async_log.c tests/wireless_audio_fcntl_test.c -o "$work/fcntl-contract"
"$work/fcntl-contract"
echo 'Audio fd contract: positive setter success, actual flags, negative failure/errno and cleanup PASS'

# The PCM adapter shares this receive/queue implementation with wireless.
sh scripts/test_wired_pcm.sh

sh scripts/test_pcm_playout.sh

sh scripts/test_speech_playout.sh
