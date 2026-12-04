#!/bin/bash
set -euo pipefail
[ "$#" = 0 ] || exit 2
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
umask 077
mkdir -p local_logs
video_out=$(mktemp -d "$PWD/local_logs/airplay-live.XXXXXX")
ssh mmi 'sh -s' < scripts/collect_video_startup.sh > "$video_out/video-startup-state.log" 2>&1 || echo 'Video startup snapshot incomplete' >&2
# Runs on the Mac; never creates directories or changes services on the HU.
# Collect rotated logs too: the supervisor may have restarted a crashed process.
for source in /tmp/maneuver_render.log /tmp/maneuver_render.log.1 /tmp/carplay_video_service.log.1 /tmp/carplay_video_probe.log.1 /tmp/carplay_hook.log.1 /tmp/carplay_wrapper.log.1 /tmp/carplay_java.log /tmp/carplay_java.log.1 /tmp/carplay_video_service.log /tmp/carplay_video_probe.log /tmp/carplay_hook.log /tmp/carplay_wrapper.log /tmp/carplay_alt_video.endpoint; do
    scp -O "mmi:$source" "$video_out/" || echo "Unavailable: $source" >&2
done
# Capture the CarPlay session owner and OS diagnostics as well as the decoder.
# Finite read-only commands; no PPS subscription, reset, or filesystem creation on HU.
ssh mmi 'sh -s' > "$video_out/system-state.log" 2>&1 <<'HU_DIAGNOSTICS' || echo "System snapshot incomplete" >&2
PATH="$PATH:/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin"
export PATH
echo; echo '=== time ==='
date
echo; echo '=== processes ==='
pidin ar
echo; echo '=== video service dependencies and IPC ==='
for path in /mnt/app/root/hooks/carplay_video_auto.enabled /mnt/app/root/hooks/carplay_video_supervisor.sh /mnt/app/root/hooks/carplay_video_service /mnt/app/root/hooks/carplay_video_decoder /mnt/app/root/hooks/dmdt_capture /tmp/carplay_supervisor.stop /tmp/carplay_video_service.pid /tmp/carplay-video-control.sock /tmp/carplay-video-service.lock; do
    ls -l "$path" 2>&1 || :
done
echo; echo '=== video service registration ==='
for path in /mnt/system/etc/eso/production/framework.json /mnt/system/etc/eso/production/dsistartup.json /mnt/system/etc/eso/production/servicemgr_restart.json; do
    echo "$path"
    grep -n carplay_video "$path" 2>&1 || :
done
echo; echo '=== network counters ==='
netstat -in
echo; echo '=== USB driver state ==='
if [ -r /ramdisk/pps/device/usb-1.0.1 ]; then
    grep drivers_ /ramdisk/pps/device/usb-1.0.1
fi
echo; echo '=== system log ==='
if command -v sloginfo >/dev/null 2>&1; then sloginfo; else echo 'sloginfo unavailable'; fi
HU_DIAGNOSTICS
# Extract startup/exit evidence on the Mac; retain the complete sloginfo above.
python3 - "$video_out/system-state.log" "$video_out/video-startup-events.log" <<'PY_EVENTS'
from pathlib import Path
import re
import sys
pattern = re.compile(r'carplay[_-]video|servicemgr|StartExecJob|procstart|'
                     r'dsistartup|TIMEOUT_STARTUP|exec.*fail', re.I)
with Path(sys.argv[1]).open(errors='replace') as source, Path(sys.argv[2]).open('w') as output:
    for line in source:
        if pattern.search(line):
            output.write(line)
PY_EVENTS
for report in carplay_video_service.log carplay_video_probe.log carplay_java.log; do
    if [ -f "$video_out/$report" ]; then
        echo "Log: $report"
        cat "$video_out/$report"
    fi
done
echo "Collection saved: $video_out"
