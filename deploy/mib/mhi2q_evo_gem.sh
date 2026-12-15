#!/bin/sh
# MHI2Q-EVO actions for the GEM menu and the M.I.B. SD packages.
#   mhi2q_evo_gem.sh status|install|restore|collect
# Runs from the installed hooks directory (GEM menu) or from the SD bundle
# (M.I.B. -> Advanced Settings -> Run Custom Script). The installer itself is
# install_native_wireless.sh from the SD bundle; this script only finds the
# bundle, keeps a log on the card and shows the result.
# HU shell: no printf, mkdir, dirname, cmp or cksum.
set -u
unset LD_PRELOAD
PATH=/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin
export PATH

SD_ROOTS="/fs/sda0 /fs/sdb0"
BUNDLE_DIR=mod/mhi2q-evo
LOG_DIR=mod/mhi2q-evo-logs
INSTALLER=install_native_wireless.sh
INSTALLED_BUILD=/mnt/app/root/hooks/mhi2q_evo.build
# Same boot-local logs as scripts/native_wireless_deploy.py LOGS.
LOGS="carplay-si-loader.log carplay-si-hook.log bt_loader_launcher.log bt_loader_probe.log bt_sdp_probe.log bt_wireless_receiver.log carplay_java.log carplay_java.log.1 carplay_media_hook.log carplay_video_start.log carplay_video_service.log carplay_video_service.log.1 carplay_video_probe.log carplay_video_probe.log.1 carplay-manager.log maneuver_render.log"

[ "$#" = 1 ] || { echo 'usage: mhi2q_evo_gem.sh status|install|restore|collect'; exit 2; }
action=$1
case "$action" in status|install|restore|collect) ;; *) echo "Unknown action: $action"; exit 2;; esac
case $0 in */*) self=${0%/*} ;; *) self=. ;; esac
self=$(cd "$self" && pwd) || exit 1

# GEM and M.I.B. run scripts on MMX. Forward a launch from RCC once: on MMX
# the check below is false, so this never loops.
if [ ! -d /mnt/app/eso/hmi/lsd ] && [ -d /net/mmx/mnt/app/eso/hmi/lsd ]; then
    exec on -f mmx /bin/sh "$self/mhi2q_evo_gem.sh" "$action"
fi

regular() { [ -f "$1" ] && [ ! -L "$1" ]; }

# The SD bundle: this script's own directory when run from the card,
# otherwise mod/mhi2q-evo on SD1, then SD2.
bundle=
if regular "$self/$INSTALLER"; then
    bundle=$self
else
    for root in $SD_ROOTS; do
        if regular "$root/$BUNDLE_DIR/$INSTALLER"; then bundle=$root/$BUNDLE_DIR; break; fi
    done
fi
# The log folder ships in every SD package; HU shell cannot create directories.
logs=
if [ -d "${self%/*}/mhi2q-evo-logs" ]; then
    logs=${self%/*}/mhi2q-evo-logs
else
    for root in $SD_ROOTS; do
        if [ -d "$root/$LOG_DIR" ]; then logs=$root/$LOG_DIR; break; fi
    done
fi
stamp=$(date +%Y%m%d-%H%M%S 2>/dev/null) || stamp=nodate
[ -n "$stamp" ] || stamp=nodate

echo "MHI2Q-EVO: $action"
if regular "$INSTALLED_BUILD"; then echo "Installed build: $(cat "$INSTALLED_BUILD")"
else echo 'Installed build: none'; fi

need_bundle() {
    if [ -z "$bundle" ]; then
        echo "No MHI2Q-EVO bundle found. Copy the package's mod folder to the SD card ($BUNDLE_DIR)."
        exit 1
    fi
    if regular "$bundle/mhi2q_evo.build"; then echo "SD build: $(cat "$bundle/mhi2q_evo.build")"; fi
    echo "SD bundle: $bundle"
}
need_logs() {
    if [ -z "$logs" ]; then
        echo "No log folder found. Copy the package's mod folder to the SD card ($LOG_DIR)."
        exit 1
    fi
    if ! (: > "$logs/$stamp-$action.log") 2>/dev/null; then
        echo "Cannot write to $logs; check that the SD card is not write-protected."
        exit 1
    fi
}

case "$action" in
status)
    need_bundle
    # check classifies the installed files and changes nothing.
    sh "$bundle/$INSTALLER" check 2>&1
    exit $?
    ;;
install|restore)
    need_bundle
    need_logs
    log=$logs/$stamp-$action.log
    # Back must not interrupt a replacement in progress.
    trap '' 2
    echo "Running $action. This takes a few minutes; output follows when it ends."
    sh "$bundle/$INSTALLER" "$action" > "$log" 2>&1
    status=$?
    cat "$log"
    if regular "$bundle/readback.report"; then
        cp "$bundle/readback.report" "$logs/$stamp-$action-report.txt" ||
            echo "WARNING: cannot copy the readback report to $logs"
    fi
    if [ "$status" = 0 ]; then
        echo "$action finished. Restart the MMI normally with USB disconnected."
    else
        echo "$action stopped (status $status). Log: $log"
    fi
    exit "$status"
    ;;
collect)
    need_logs
    saved=0
    for name in $LOGS; do
        if regular "/tmp/$name"; then
            cp "/tmp/$name" "$logs/$stamp-$name" && saved=$((saved + 1)) || echo "Cannot copy /tmp/$name"
        fi
    done
    for path in /tmp/carplay-manager.log.[0-9]*; do
        if regular "$path"; then
            cp "$path" "$logs/$stamp-${path##*/}" && saved=$((saved + 1)) || echo "Cannot copy $path"
        fi
    done
    { echo NATIVE_SYSTEM_BEGIN; date; echo NATIVE_PROCESSES_BEGIN; pidin ar; echo NATIVE_SYSTEM_END; } \
        > "$logs/$stamp-native-system.log" 2>&1
    rm -f "$logs/$stamp-$action.log"
    echo "Saved $saved logs and a process snapshot to $logs ($stamp-*)."
    echo 'Logs in /tmp are cleared on restart: collect before restarting the MMI.'
    ;;
esac
