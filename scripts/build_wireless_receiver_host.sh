#!/bin/sh
# Host build for independent simulated iPhone tests; not an installer.
set -eu
[ -z "${WIRELESS_VIDEO:-}" ] || { echo "WIRELESS_VIDEO retired; select screens with --video=main|cluster|both|none"; exit 2; }
[ -z "${WIRELESS_HOST_VIDEO:-}${WIRELESS_HOST_MAIN:-}" ] || { echo "WIRELESS_HOST_VIDEO/WIRELESS_HOST_MAIN retired; select screens with --video"; exit 2; }
cd "$(dirname "$0")/.."
mkdir -p build/wireless-receiver
out=${1:-build/wireless-receiver/receiver-host}
port_flags=${WIRELESS_HOST_TEST_FLAGS:-}
if [ "${WIRELESS_HOST_FIXED_PORTS:-0}" = 1 ]; then port_flags=-DWCP_TEST_FIXED_PORTS; fi
sh scripts/test_crypto_primitives.sh build/wireless-receiver
# A host source that wraps channel I/O includes session/channel.c itself.
host_source=${WIRELESS_HOST_SOURCE:-tests/wireless_receiver_harness.c}
shared_filter=
# shellcheck disable=SC2086
if grep -q 'session/channel.c"' $host_source; then
    shared_filter='/^src\/carplay_manager\/session\/channel.c$/d'
fi
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -dynamiclib -g -fsanitize=address,undefined \
    tests/wireless_dnssd_mock.c -o build/wireless-receiver/libdnssd-test.dylib
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    $port_flags -DWCP_TEST_LOOPBACK_INFO -DWCP_TEST_DNSSD_NO_DAEMON \
    -DWCP_TEST_DNSSD_LIBRARY_DEFAULT=\""$PWD/build/wireless-receiver/libdnssd-test.dylib"\" \
    -DMBEDTLS_CONFIG_FILE='"airplay/pairing/pair_mbedtls_config.h"' \
    -Isrc/carplay_manager -Isrc/common -Ithird_party/mbedtls/include -Ibuild/wireless-receiver \
    $(cat src/carplay_manager/airplay/sources.list src/carplay_manager/dsicarplay/sources.list src/carplay_manager/shared_sources.list | sed "$shared_filter") \
    $(sed "/^src\/carplay_manager\/wlan\/receiver.c$/d" src/carplay_manager/wlan/sources.list) \
    $host_source -lz -lm -o "$out"
