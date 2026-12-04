#!/bin/sh
# User-only diagnostic via SSH stdin. Never changes installed firmware files.
# Disconnect the phone first; only the child launched here is signalled.
set -u
manager=/mnt/app/root/hooks/carplay_manager
for path in /dev/eso/dio_manager; do
    if [ -e "$path" ] || [ -L "$path" ]; then
        echo "STOP: existing Agent owner: $path"
        exit 1
    fi
done
if [ ! -f "$manager" ] || [ -L "$manager" ] || [ ! -x "$manager" ]; then
    echo 'STOP: installed carplay_manager unavailable'
    exit 1
fi
for utility in sleep kill; do
    command -v "$utility" >/dev/null || exit 1
done
unset LD_PRELOAD
LD_LIBRARY_PATH=/mnt/app/root/lib-target:/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/lib/dll:/mnt/app/armle/usr/lib
IPL_CONFIG_DIR_DIO_MANAGER=/etc/eso/production
export LD_LIBRARY_PATH IPL_CONFIG_DIR_DIO_MANAGER
echo DIAGNOSTIC_LOG_BEFORE
ls -l /tmp/carplay-manager.log 2>&1 || :
echo DIAGNOSTIC_SHELL_UMASK
umask
"$manager" </dev/null &
child=$!
echo "DIAGNOSTIC_PID=$child"
stop_child() {
    if kill -0 "$child" 2>/dev/null; then
        echo 'DIAGNOSTIC_STOP=TERM'
        kill -TERM "$child" 2>/dev/null || :
        sleep 2
        if kill -0 "$child" 2>/dev/null; then
            echo 'DIAGNOSTIC_STOP=KILL'
            kill -KILL "$child" 2>/dev/null || :
        fi
    fi
}
trap 'stop_child; wait "$child"; exit 1' 1 2 15
sleep 8
stop_child
wait "$child"
result=$?
trap - 1 2 15
echo "DIAGNOSTIC_EXIT=$result"
echo DIAGNOSTIC_LOG_AFTER
ls -l /tmp/carplay-manager.log 2>&1 || :
if [ -f /tmp/carplay-manager.log ] && [ ! -L /tmp/carplay-manager.log ]; then
    echo DIAGNOSTIC_APPLICATION_LOG
    cat /tmp/carplay-manager.log
fi
# This is a capture, not an acceptance test: preserve the manager exit code.
exit "$result"
