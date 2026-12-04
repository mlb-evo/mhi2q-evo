#!/bin/sh
# Manual, bounded live video test. Existing Java ctx81/lease monitor is required.
set -eu
[ "$#" -le 3 ] || exit 2
probe_mode=${1:-show}
probe_overlay=${2:-hud}
probe_seconds=${3:-20}
case "$probe_seconds" in
  ''|*[!0-9]*|????*) echo "Duration must be 10..300 seconds" >&2; exit 2;;
esac
[ "$probe_seconds" -ge 10 ] && [ "$probe_seconds" -le 300 ] || {
  echo "Duration must be 10..300 seconds" >&2; exit 2;
}
case "$probe_overlay" in hud|clean) :;; *) echo "Second argument must be hud or clean" >&2; exit 2;; esac
case "$probe_mode" in show|decode) :;; *) echo 'usage: sh run_airplay_video.sh [show|decode] [hud|clean] [10..300 seconds]' >&2; exit 2;; esac
case "$0" in
  */*) probe_script_dir=${0%/*}; probe_script_dir=${probe_script_dir:-/} ;;
  *) probe_script_dir=. ;;
esac
decoder_dir=$(CDPATH= cd "$probe_script_dir" && pwd) || exit 1
probe_dmdt=${DMDT:-$decoder_dir/dmdt_capture}
[ -x "$decoder_dir/carplay_video_decoder" ] || { echo "Missing executable: $decoder_dir/carplay_video_decoder" >&2; exit 1; }
[ -x "$probe_dmdt" ] || { echo "Missing executable: $probe_dmdt (copy dmdt_capture beside the runner)" >&2; exit 1; }
# QNX ksh returns 1 when unsetting an absent variable; set -e would exit silently.
# An exported empty value also keeps the probe and diagnostics free of preload hooks.
LD_PRELOAD=
LD_LIBRARY_PATH="/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/lib/dll:/mnt/app/armle/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
IPL_CONFIG_DIR=${IPL_CONFIG_DIR:-/etc/eso/production}
GRAPHICS_ROOT=${GRAPHICS_ROOT:-/proc/boot}
export LD_PRELOAD LD_LIBRARY_PATH IPL_CONFIG_DIR GRAPHICS_ROOT

probe_inventory=$("$probe_dmdt" gd 2>&1) || {
  echo "$probe_inventory" >&2
  echo "Cannot read displayables through PTY; stopping" >&2
  exit 1
}
[ -n "$probe_inventory" ] || { echo "Empty displayable inventory; ID 3 occupancy is unknown; stopping" >&2; exit 1; }
echo "$probe_inventory"
# Require a complete, recognized inventory. Refuse an occupied ID, regardless of type.
echo "$probe_inventory" | awk '
  /^displaymanager knows [0-9]+ displayables:/ { expected=$3; header=1 }
  $1 ~ /^-?[0-9]+$/ { count++; if ($1 == 3) occupied=1 }
  END {
    if (occupied) { print "ID 3 is already registered; stopping"; exit 1 }
    if (!header || expected != count) { print "Incomplete/unrecognized inventory; stopping"; exit 1 }
  }
' || exit 1
"$probe_dmdt" gs


set -- --live "--seconds=$probe_seconds"
[ "$probe_overlay" != clean ] || set -- "$@" --no-overlay
[ "$probe_mode" != show ] || set -- "$@" --display
probe_pid=
stop_probe() { if [ -n "$probe_pid" ]; then kill -15 "$probe_pid" 2>/dev/null || :; fi; }
trap 'stop_probe' 0 1 2 15
"$decoder_dir/carplay_video_decoder" "$@" > /tmp/carplay_video_probe.log 2>&1 &
probe_pid=$!
probe_result=0
wait "$probe_pid" || probe_result=$?
if kill -0 "$probe_pid" 2>/dev/null; then stop_probe; wait "$probe_pid" || :; fi
probe_pid=
trap - 0 1 2 15
"$probe_dmdt" gd || :
"$probe_dmdt" gs || :
echo "Live video test exit=$probe_result; log: /tmp/carplay_video_probe.log"
exit "$probe_result"
