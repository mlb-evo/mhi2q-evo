#!/bin/sh
# Host only. Mock Screen lifecycle; no real graphics or HU access.
set -eu
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/main-mmi-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DCARPLAY_MAIN_DISPLAY -Itests/main_mmi_stubs \
    tests/main_mmi_surface_test.c src/carplay_video_decoder/main_surface.c -o "$work/surface"
"$work/surface"
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    tests/wireless_decoder_child_test.c \
    src/carplay_video_service/main_video/decoder_child.c -o "$work/child"
"$work/child" "$work/child"

"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DVS_SESSION_CONTROL_PORT=19842 tests/main_session_control_test.c \
    src/carplay_video_service/session_control.c src/common/carplay_video/intent.c \
    -o "$work/session-control"
"$work/session-control"

python3 tests/main_video_profile_test.py
