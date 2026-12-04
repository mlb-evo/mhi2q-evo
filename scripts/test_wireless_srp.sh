#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/wireless-srp.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -O2 -fPIC -shared \
    -DMBEDTLS_CONFIG_FILE='"airplay/pairing/pair_mbedtls_config.h"' \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include \
    third_party/mbedtls/library/bignum.c \
    third_party/mbedtls/library/bignum_core.c \
    third_party/mbedtls/library/constant_time.c \
    third_party/mbedtls/library/platform_util.c \
    third_party/monocypher/monocypher.c \
    third_party/monocypher/monocypher-ed25519.c \
    src/carplay_manager/airplay/pairing/pair_srp.c src/carplay_manager/airplay/pairing/pair_setup.c \
    src/carplay_manager/airplay/pairing/pair_tlv8.c src/common/crypto/crypto_primitives.c -o "$tmp/srp.so"
python3 tests/wireless_srp_test.py "$tmp/srp.so"

if [ -n "${PAIR_TEST_PYTHON:-}" ]; then
    "$PAIR_TEST_PYTHON" tests/wireless_pair_setup_test.py "$tmp/srp.so"
fi
