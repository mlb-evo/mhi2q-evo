#!/bin/sh
# Host only. Optional output directory retains synthetic oracle header for QNX.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/wireless-crypto.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
ssl=${OPENSSL_PREFIX:-/opt/homebrew/opt/openssl@3}
cc=${CC:-cc}
$cc -std=c99 -Wall -Wextra -Werror -I"$ssl/include" -L"$ssl/lib" \
    tests/crypto_test_vectors.c -lcrypto -o "$tmp/vectors"
"$tmp/vectors" > "$tmp/crypto_test_vectors.h"
$cc -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -DCRYPTO_SELFTEST_MAIN -I"$tmp" \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/carplay_manager/airplay/pairing/pair_verify.c \
    src/carplay_manager/wlan/iap2_tunnel_rx.c src/common/iap2/iap2_tunnel_key.c \
    src/carplay_manager/wlan/crypto_selftest.c -o "$tmp/test"
"$tmp/test"
$cc -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -I"$tmp" third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/common/crypto/crypto_primitives.c src/carplay_manager/airplay/pairing/pair_verify.c \
    src/carplay_manager/wlan/iap2_tunnel_rx.c src/common/iap2/iap2_tunnel_key.c \
    src/carplay_manager/wlan/crypto_selftest.c \
    tests/wireless_platform_test.c -o "$tmp/platform"
"$tmp/platform"
if [ "$#" -eq 1 ]; then
    mkdir -p "$1"
    cp "$tmp/crypto_test_vectors.h" "$1/crypto_test_vectors.h"
fi
