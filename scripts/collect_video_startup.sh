#!/bin/sh
# Read-only HU snapshot, fed to ssh on stdin by collect_airplay_video.sh.
# Do not execute the service or launch wrapper: either would change the evidence.
PATH="$PATH:/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin"
export PATH
H=/mnt/app/root/hooks

echo '=== video startup time ==='
date
echo; echo '=== enable and stop gates ==='
if [ -f "$H/carplay_video_auto.enabled" ]; then
    echo 'ENABLE present'
else
    echo 'ENABLE absent: supervisor skips launch'
fi
if [ -e /tmp/carplay_supervisor.stop ]; then
    echo 'STOP present: supervisor skips launch'
else
    echo 'STOP absent'
fi
echo; echo '=== installed dependencies ==='
for name in carplay_video_supervisor.sh carplay_video_service carplay_video_decoder dmdt_capture; do
    path=$H/$name
    ls -l "$path" 2>&1 || :
    if [ ! -f "$path" ]; then
        echo "DEPENDENCY missing-or-not-regular $path"
    elif [ ! -r "$path" ]; then
        echo "DEPENDENCY unreadable $path"
    elif [ ! -x "$path" ]; then
        echo "DEPENDENCY not-executable $path"
    else
        echo "DEPENDENCY ready $path"
    fi
done
echo; echo '=== installed supervisor ==='
if [ -r "$H/carplay_video_supervisor.sh" ]; then cat "$H/carplay_video_supervisor.sh"; fi
echo; echo '=== service library candidates (no binary execution) ==='
# Standard graphics/service dependencies; this is a path inventory, not proof
# that the QNX loader can resolve every transitive dependency or symbol.
for library in libscreen.so.1 libEGL.so.1 libGLESv2.so.1 libsocket.so.3 libc.so.3; do
    library_found=0
    for directory in /proc/boot /lib /usr/lib /eso/lib /mnt/app/usr/lib /mnt/app/armle/lib /mnt/app/armle/lib/dll /mnt/app/armle/usr/lib; do
        path=$directory/$library
        if [ -e "$path" ] || [ -L "$path" ]; then
            ls -l "$path" 2>&1 || :
            library_found=1
        fi
    done
    [ "$library_found" = 1 ] || echo "LIBRARY no candidate in standard paths: $library"
done
echo; echo '=== processes ==='
pidin ar
echo; echo '=== pid, singleton and receiver endpoints ==='
for path in /tmp/carplay_video_service.pid /tmp/carplay_video_supervisor.lock /tmp/carplay-video-service.lock /dev/name/local/carplay-video-service /tmp/carplay-video-control.sock /tmp/carplay-video-control.sock.main; do
    ls -l "$path" 2>&1 || :
done
if [ -r /tmp/carplay_video_service.pid ]; then
    read video_pid < /tmp/carplay_video_service.pid
    case "$video_pid" in
        ''|*[!0-9]*) echo 'PIDFILE invalid';;
        *)
            echo "PIDFILE pid=$video_pid"
            if [ -d "/proc/$video_pid" ]; then
                echo 'PIDFILE process exists; confirm identity in pidin listing'
            else
                echo 'PIDFILE process absent (stale pidfile)'
            fi;;
    esac
fi
echo; echo '=== configuration path resolution ==='
ls -ld /etc /etc/eso /etc/eso/production /ramdisk /ramdisk/etc /mnt/system/etc /mnt/system/etc/eso /mnt/system/etc/eso/production /armle /armle/scripts 2>&1 || :
echo; echo '=== configuration directory entries and imagefs candidates ==='
ls -l /etc/eso/production /mnt/system/etc/eso/production /proc/boot 2>&1 || :
echo; echo '=== process names for filesystem server PID lookup ==='
pidin -F '%a %N' 2>&1 || :
# Preserve full JSON objects: grep alone loses exec, external, timeout and mode.
# Collect both the runtime IPL path and the installer target; they may differ.
for directory in /etc/eso/production /mnt/system/etc/eso/production; do
    for name in framework.json dsistartup.json servicemgr_restart.json servicemgr.json; do
        path=$directory/$name
        echo; echo "=== CONFIG $path ==="
        ls -l "$path" 2>&1 || :
        if [ -r "$path" ]; then cat "$path"; else echo 'CONFIG unreadable'; fi
        # A separate shell owns FD 3, so it cannot overwrite a caller's FD.
        # pidin fds reports the actual resource-manager connection for the open
        # pathname. This is provenance for this reader, not proof of which
        # configuration servicemgr loaded earlier or of an IPL file override.
        if [ -f "$path" ] && [ -r "$path" ]; then
            echo "CONFIG source FD 3: $path"
            sh -c '
                exec 3<"$1" || exit 1
                pidin -p "$$" fds || exit 1
                echo "CONFIG source reader completed"
            ' config-source "$path" 2>&1 || echo "CONFIG source reader failed: $path"
        else
            echo "CONFIG source unavailable: $path"
        fi
    done
done
echo; echo '=== servicemgr open connections (configuration may already be closed) ==='
pidin -p servicemgrmibhigh fds 2>&1 || :
echo; echo '=== imagefs memory ranges ==='
pidin syspage=asinfo 2>&1 || :
echo; echo '=== boot startup references ==='
for path in /etc/boot/startup.sh /mnt/system/etc/boot/startup.sh /etc/boot/boot.sh; do
    echo "$path"
    grep -n -e servicemgr -e dsistartup -e carplay_video -e IPL_CONFIG_FILE_FRAMEWORK "$path" 2>&1 || :
done
echo; echo '=== full boot and sourced environment scripts (read only) ==='
# Full function bodies AND call sites are necessary: move_etc_to_ramdisk is
# invoked only by swdl_startup in the saved P5092 startup.sh, not normal_startup.
for path in /etc/boot/boot.sh /mnt/system/etc/boot/boot.sh /etc/boot/startup.sh /mnt/system/etc/boot/startup.sh /armle/scripts/env.sh /armle/scripts/common.sh; do
    echo; echo "=== SCRIPT $path ==="
    ls -l "$path" 2>&1 || :
    if [ -f "$path" ] && [ -r "$path" ]; then cat "$path"; else echo 'SCRIPT unreadable'; fi
done
echo; echo '=== mount state ==='
mount
echo; echo '=== startup attempt log (including early launch exits) ==='
for path in /tmp/carplay_video_supervisor.log /tmp/carplay_video_manual_start.log /tmp/carplay_video_start.log /tmp/carplay_video_start.log.1 /tmp/carplay_video_service.log /tmp/carplay_video_service.log.1; do
    echo; echo "$path"
    if [ -r "$path" ]; then cat "$path"; else echo 'LOG absent'; fi
done
