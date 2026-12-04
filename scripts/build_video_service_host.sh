#!/bin/sh
# Host service uses no Screen/OMX; same receive and IPC implementation as QNX.
set -eu
[ -z "${CARPLAY_WIRELESS_MAIN:-}" ] || { echo "Use CARPLAY_VIDEO_MAIN instead of CARPLAY_WIRELESS_MAIN"; exit 2; }
cd "$(dirname "$0")/.."
out=$1
shift
sources=$(cat src/carplay_video_service/sources.list)
case "${CARPLAY_VIDEO_MAIN:-0}" in 0|1) ;; *) exit 2;; esac
main_flags=
if [ "${CARPLAY_VIDEO_MAIN:-0}" = 1 ]; then
    main_flags=-DCARPLAY_VIDEO_MAIN=1
    sources="$sources $(cat src/carplay_video_service/main_sources.list)"
fi
${CC:-cc} $main_flags -std=c99 -D_GNU_SOURCE -Wall -Wextra -Werror -pthread -g \
    -fsanitize=address,undefined "$@" $sources -o "$out"
