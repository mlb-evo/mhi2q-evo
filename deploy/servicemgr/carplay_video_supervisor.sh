#!/bin/sh
# Detached dsistartup child. Only boot-local mutable state; firmware stays RO.
unset LD_PRELOAD
H=/mnt/app/root/hooks
STOP=/tmp/carplay_supervisor.stop
LOCK=/tmp/carplay_video_supervisor.lock
RESTART_LIMIT=3
RESTART_DELAY_SECONDS=5
child=
sleep_child=
lock_owned=0
stopping=0
echo "video supervisor: invoked pid=$$"
date
enabled() { [ -f "$H/carplay_video_auto.enabled" ] && [ ! -e "$STOP" ]; }
enabled || { echo 'video supervisor: skip disabled-or-stopped'; exit 0; }
for name in carplay_video_service carplay_video_decoder dmdt_capture; do
    [ -f "$H/$name" ] && [ -x "$H/$name" ] || { echo "video supervisor: missing executable $H/$name"; exit 1; }
done
if ! (set -C; echo "$$" > "$LOCK"); then
    if [ -e "$LOCK" ] || [ -L "$LOCK" ]; then
        echo 'video supervisor: lock exists; not launching another service'
    else
        echo 'video supervisor: cannot create boot-local lock'
    fi
    exit 1
fi
lock_owned=1
shutdown() {
    stopping=1
    # Only signal child PIDs owned by this shell, never shared/stale pidfiles.
    [ -z "$child" ] || kill -TERM "$child" 2>/dev/null || :
    [ -z "$sleep_child" ] || kill -TERM "$sleep_child" 2>/dev/null || :
}
cleanup() {
    trap - 0
    shutdown
    [ -z "$child" ] || wait "$child" 2>/dev/null || :
    [ -z "$sleep_child" ] || wait "$sleep_child" 2>/dev/null || :
    if [ "$lock_owned" = 1 ]; then rm -f "$LOCK"; fi
}
trap shutdown 1 2 15
trap cleanup 0
start_service() {
    # Runs in the owned background child; only the parent cleans up its lock.
    trap - 0 1 2 15
    # Open a boot-local log before any gate. Previously early exits left no evidence
    # that startup had invoked the wrapper at all. Preserve its PID through exec.
    if ! exec >>/tmp/carplay_video_start.log 2>&1; then
        exit 1
    fi
    echo "video startup: preparing service"
    date
    [ -f "$H/carplay_video_auto.enabled" ] || { echo 'video startup: skip enable-marker-absent'; exit 0; }
    [ ! -e /tmp/carplay_supervisor.stop ] || { echo 'video startup: skip stop-marker-present'; exit 0; }
    for name in carplay_video_service carplay_video_decoder dmdt_capture; do
        [ -x "$H/$name" ] || { echo "video startup: missing executable $H/$name" >&2; exit 1; }
    done
    export GRAPHICS_ROOT=/proc/boot
    export IPL_CONFIG_DIR=/etc/eso/production
    export LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/lib/dll:/mnt/app/armle/usr/lib
    echo "video startup: exec $H/carplay_video_service $H"
    # Open the service log explicitly so a redirection failure reaches startup log.
    if ! exec >>/tmp/carplay_video_service.log 2>&1; then
        exit 1
    fi
    exec "$H/carplay_video_service" "$H" </dev/null
}
restarts=0
while [ "$stopping" = 0 ] && enabled; do
    start_service </dev/null &
    child=$!
    [ "$stopping" = 0 ] || shutdown
    echo "video supervisor: child-start pid=$child restarts=$restarts"
    wait "$child"
    status=$?
    # A signal can interrupt wait before the native service has reaped its
    # decoder children. Keep ownership until a second wait has completed.
    if [ "$stopping" = 1 ]; then wait "$child" 2>/dev/null || :; fi
    child=
    echo "video supervisor: child-exit status=$status"
    [ "$stopping" = 0 ] && enabled || break
    [ "$restarts" -lt "$RESTART_LIMIT" ] || { echo 'video supervisor: restart limit reached'; break; }
    restarts=$((restarts + 1))
    echo "video supervisor: retry=$restarts delay-seconds=$RESTART_DELAY_SECONDS"
    sleep "$RESTART_DELAY_SECONDS" &
    sleep_child=$!
    [ "$stopping" = 0 ] || shutdown
    wait "$sleep_child" || :
    if [ "$stopping" = 1 ]; then wait "$sleep_child" 2>/dev/null || :; fi
    sleep_child=
done
echo 'video supervisor: stopped'
