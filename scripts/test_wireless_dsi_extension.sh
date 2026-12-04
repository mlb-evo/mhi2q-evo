#!/bin/sh
# Local shared-Agent coordinator/descriptor tests, no HU/native readiness claim.
set -eu
cd "${0%/*}/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/dsi-extension.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
sources="tests/wireless_dsi_extension_test.c src/carplay_manager/dsicarplay/dsicarplay_provider.c
src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c
src/carplay_manager/airplay/clock.c src/carplay_manager/iap2/iap2_phone.c
src/carplay_manager/iap2/iap2_now_playing.c src/common/async_log.c"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    $sources -o "$work/extension"
"$work/extension"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -pthread \
    -Dfcntl=wd_test_fcntl -DWD_TEST_FCNTL_SHIM $sources \
    tests/wireless_dsi_fcntl_shim.c -o "$work/extension-fcntl"
"$work/extension-fcntl"
