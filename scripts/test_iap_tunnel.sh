#!/bin/sh
# Host-only, synthetic ChaCha20-Poly1305 data via OpenSSL 3 oracle.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/iap-tunnel.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
ssl=${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}
python3 - "$tmp/iap2_tunnel_key_vectors.h" <<'PY'
import hashlib,hmac,sys
from pathlib import Path
rows=[]
for seed in (0,1,2**63,2**64-1):
    salt=b'DataStream-Salt'+str(seed).encode('ascii')
    prk=hmac.new(salt,bytes(range(32)),hashlib.sha512).digest()
    key=hmac.new(prk,b'DataStream-Output-Encryption-Key\x01',hashlib.sha512).digest()[:32]
    rows.append('{UINT64_C(%d),{%s}}'%(seed,','.join(str(x) for x in key)))
Path(sys.argv[1]).write_text('static const struct {uint64_t seed;unsigned char key[32];} key_vectors[]={'+','.join(rows)+'};\n')
PY
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I"$tmp" -I"$ssl/include" -L"$ssl/lib" src/carplay_manager/wlan/iap2_tunnel_rx.c \
    src/common/iap2/iap2_tunnel_key.c \
    tests/iap2_tunnel_rx_test.c -lcrypto -o "$tmp/tunnel-test"
"$tmp/tunnel-test"
echo 'Type-130: HKDF Python/OpenSSL vectors, AEAD, fragmentation, tamper, bounds and lifetime checks passed'
