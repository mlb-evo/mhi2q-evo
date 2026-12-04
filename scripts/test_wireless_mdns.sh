#!/bin/sh
# Host-only DNS-SD API fixture. Never connects to an installed daemon.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/wireless-mdns-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
profile_sources='src/carplay_manager/profile/info.c src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c'
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined -dynamiclib \
    tests/wireless_dnssd_mock.c -o "$work/dnssd.dylib"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -DWCP_TEST_LOOPBACK_INFO -DWCP_TEST_DNSSD_NO_DAEMON \
    -DWCP_TEST_DNSSD_LIBRARY_DEFAULT='"unused"' \
    src/carplay_manager/dnssd/runtime.c src/common/async_log.c tests/wireless_mdns_test.c src/carplay_manager/wlan/carplay_control.c src/carplay_manager/wlan/mdns.c $profile_sources -o "$work/mdns"
"$work/mdns" "$work/dnssd.dylib" "$work/txt.bin"
python3 tests/wireless_discovery_profile_test.py "$work/txt.bin"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    src/common/async_log.c tests/wireless_mdns_owner_test.c src/carplay_manager/wlan/carplay_control.c $profile_sources -o "$work/owner"
"$work/owner"

${CC:-cc} -std=c99 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    src/carplay_manager/dnssd/runtime.c src/common/async_log.c tests/dnssd_runtime_test.c -o "$work/runtime"
"$work/runtime"
