#!/bin/sh
# Synthetic input and mock COMM only; never connects to firmware.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/iap2-phone.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/iap2_phone_test.c src/carplay_manager/iap2/iap2_phone.c -o "$work/codec"
"$work/codec"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/iap2_now_playing_test.c src/carplay_manager/iap2/iap2_now_playing.c -o "$work/now-playing"
"$work/now-playing"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/iap2_application_router_test.c src/carplay_manager/iap2/iap2_application_router.c \
    src/carplay_manager/iap2/iap2_now_playing.c src/carplay_manager/iap2/iap2_phone.c -o "$work/router"
"$work/router"
${CC:-cc} -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_phone_publication_test.c src/carplay_manager/dsicarplay/dsicarplay_provider.c \
    src/carplay_manager/profile/modes.c src/carplay_manager/airplay/plist.c \
    src/carplay_manager/airplay/clock.c src/carplay_manager/iap2/iap2_phone.c src/carplay_manager/iap2/iap2_now_playing.c \
    src/common/async_log.c -o "$work/publication"
"$work/publication"
echo "iAP2 phone/music/artwork: literal codec/state/router vectors and native mock-COMM publication PASS"
