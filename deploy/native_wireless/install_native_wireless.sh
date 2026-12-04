#!/bin/sh
# One native wireless SI profile; restore returns the reviewed app.img base.
set -eu
LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/lib/dll:/mnt/app/armle/usr/lib
export LD_LIBRARY_PATH
umask 077
[ "$#" = 1 ] || [ "$#" = 2 ] || exit 2
case "$1" in install|restore) mode=$1;; *) exit 2;; esac
resume=0
if [ "$#" = 2 ]; then [ "$1:$2" = restore:--resume ] || exit 2; resume=1; fi
B=$(CDPATH= cd "${0%/*}" && pwd)
H=/mnt/app/root/hooks
PFCTL=/mnt/app/armle/sbin/pfctl
LOCKS="/tmp/carplay_video_auto.install-lock /mnt/app/eso/bin/apps/btstack.loader-lock $H/carplay-manager.install-lock"
fail() { echo "STOP: $*" >&2; exit 1; }
regular() { [ -f "$1" ] && [ ! -L "$1" ]; }
absent() { [ ! -e "$1" ] && [ ! -L "$1" ]; }
checksum() { "$B/si_loader_launcher" --cksum "$1"; }
verify() { regular "$1" && regular "$2" && [ "$(checksum "$1")" = "$(cat "$2")" ]; }
[ -d "$H" ] && [ ! -L "$H" ] || fail 'Invalid hooks directory'
regular "$B/transaction-token" || fail 'Missing token'
token=$(cat "$B/transaction-token")
[ ${#token} = 32 ] || fail 'Invalid token'
case "$token" in *[!0-9a-f]*) fail 'Invalid token';; esac
verify "$B/single-profile" "$B/single-profile.cksum" && [ "$(cat "$B/single-profile")" = native-si-app-image-base-v1 ] || fail 'Unsupported profile'
verify "$B/profile-targets.txt" "$B/profile-targets.txt.cksum" || fail 'Target contract differs'
verify /etc/eso/production/framework.json "$B/framework.json.stock.cksum" || fail 'Stock framework differs'
if [ "$mode" = install ]; then
    verify /eso/bin/apps/pc "$B/pc.stock.cksum" && [ -x /eso/bin/apps/pc ] || fail 'Stock Wi-Fi password reader differs'
    verify /mnt/app/armle/sbin/uaputl "$B/uaputl.stock.cksum" && [ -x /mnt/app/armle/sbin/uaputl ] || fail 'Stock AP reader differs'
fi
for path in /dev/eso/dio_manager /tmp/wcp-dsicarplay-provider.lock; do absent "$path" || fail "Active CarPlay owner: $path"; done
# Validate complete payloads/originals before mounting or acquiring any lock.
while IFS='|' read -r name target permissions; do
    if [ "$name" = libcarplay_hook.so ] && regular "$B/$name.retired"; then
        verify "$B/$name.retired" "$B/$name.retired.cksum" && [ "$(cat "$B/$name.retired")" = absent ] || fail "Retirement marker differs: $name"
        absent "$B/$name" || fail 'Retired DIO library present in payload'
    else
        verify "$B/$name" "$B/$name.cksum" || fail "Payload differs: $name"
    fi
    if regular "$B/$name.original"; then
        absent "$B/$name.absent" && verify "$B/$name.original" "$B/$name.original.cksum" || fail "Original differs: $name"
    else
        verify "$B/$name.absent" "$B/$name.absent.cksum" && [ "$(cat "$B/$name.absent")" = absent ] || fail "Original/absence missing: $name"
    fi
    regular "$target" || absent "$target" || fail "Nonregular target: $target"
done < "$B/profile-targets.txt"
previous=0
if ! absent "$B/previous-profile"; then
    verify "$B/previous-profile" "$B/previous-profile.cksum" &&
        [ "$(cat "$B/previous-profile")" = native-si-app-image-base-v1 ] || fail 'Previous profile differs'
    while IFS='|' read -r name target permissions; do
        regular "$B/$name.previous.cksum" || fail "Previous checksum missing: $name"
    done < "$B/profile-targets.txt"
    previous=1
fi
owned=
replacing=0
success=0
system_mounted=0
app_mounted=0
original_matches() {
    if regular "$B/$1.original"; then verify "$2" "$B/$1.original.cksum"; else absent "$2"; fi
}
known() {
    original_matches "$1" "$2" ||
        { [ "$1" = libcarplay_hook.so ] && regular "$B/$1.retired" && absent "$2"; } ||
        verify "$2" "$B/$1.cksum" ||
        { [ "$previous" = 1 ] &&
            { verify "$2" "$B/$1.previous.cksum" ||
                { [ "$1" = libcarplay_hook.so ] && [ "$(cat "$B/$1.previous.cksum")" = absent ] && absent "$2"; }; }; }
}
active_views_known() {
    known si_loader_launcher /eso/bin/apps/smartphone_integrator &&
        known bt_loader_launcher /eso/bin/apps/btstack &&
        known smartphone_integrator.json /etc/eso/production/smartphone_integrator.json || fail 'Active firmware view differs'
}
rollback() {
    rollback_ok=1
    # Revert SI launch configuration before removing project-owned helpers.
    while IFS='|' read -r name target permissions; do
        if ! known "$name" "$target"; then rollback_ok=0; continue; fi
        if regular "$B/$name.original"; then
            recovery=$target.native-recovery.$token
            if ! absent "$recovery"; then rollback_ok=0; continue; fi
            if ! (set -C; : > "$recovery") || ! cp "$B/$name.original" "$recovery" ||
                ! verify "$recovery" "$B/$name.original.cksum" || ! chmod "$permissions" "$recovery" ||
                ! mv -f "$recovery" "$target" || ! original_matches "$name" "$target"; then rollback_ok=0; fi
        else
            rm -f "$target" || rollback_ok=0
            absent "$target" || rollback_ok=0
        fi
    done < "$B/profile-targets.txt"
    [ "$rollback_ok" = 1 ]
}
finish() {
    result=$?
    trap - 0
    if [ "$replacing" = 1 ] && [ "$success" = 0 ]; then
        echo 'Incomplete native SI transaction; restoring complete app.img-base originals.' >&2
        if rollback; then replacing=0; else echo 'Recovery incomplete; retain locks and run this bundle restore --resume.' >&2; fi
    fi
    if [ "$replacing" = 0 ] || [ "$success" = 1 ]; then
        while IFS='|' read -r name target permissions; do
            path=$target.native-new.$token
            if regular "$path"; then rm -f "$path" || result=1; fi
            recovery=$target.native-recovery.$token
            if regular "$recovery"; then rm -f "$recovery" || result=1; fi
        done < "$B/profile-targets.txt"
        for lock in $owned; do
            if regular "$lock" && [ "$(cat "$lock")" = "$token" ]; then rm -f "$lock" || result=1; fi
        done
    fi
    if [ "$system_mounted" = 1 ]; then mount -ur /net/mmx/mnt/system || result=1; fi
    if [ "$app_mounted" = 1 ]; then mount -ur /net/mmx/mnt/app || result=1; fi
    exit "$result"
}
trap finish 0
trap 'exit 1' 1 2 15
mount -uw /net/mmx/mnt/app || fail 'Cannot remount app'
app_mounted=1
for lock in $LOCKS; do
    if [ "$resume" = 1 ] && regular "$lock" && [ "$(cat "$lock")" = "$token" ]; then :;
    else absent "$lock" && (set -C; echo "$token" > "$lock") || fail "Cannot acquire installer lock: $lock"; fi
    owned="$lock $owned"
done
# Reject foreign bytes under the common lock, including on restore.
active_views_known
: > "$B/target-before.txt"
while IFS='|' read -r name target permissions; do
    known "$name" "$target" || fail "Unknown target; reset/recover the previous installation first: $target"
    if absent "$target"; then echo "absent|$target"; else echo "$(checksum "$target")|$target"; fi
done < "$B/profile-targets.txt" > "$B/target-before.txt"
mount -uw /net/mmx/mnt/system || fail 'Cannot remount system'
system_mounted=1
while IFS='|' read -r name target permissions; do
    path=$target.native-new.$token
    if [ "$mode" = restore ] && regular "$path"; then rm -f "$path"; fi
    absent "$path" || fail "Existing transaction stage: $target"
    source=$B/$name
    [ "$mode" = install ] || source=$B/$name.original
    if [ "$mode" = install ] && [ "$name" = libcarplay_hook.so ] && regular "$B/$name.retired"; then continue; fi
    if regular "$source"; then
        (set -C; : > "$path") || fail "Cannot claim target stage: $target"
        cp "$source" "$path" && chmod "$permissions" "$path" && verify "$path" "$source.cksum" || fail "Stage differs: $name"
        case "$target" in /mnt/system/etc/pf*.conf) "$PFCTL" -n -R -f "$path" || fail "PF syntax: $name";; esac
    fi
done < "$B/profile-targets.txt"
# Prepare grouped SCP paths while the transaction can still stop without
# replacing firmware. Legacy SCP dereferences these links on the sender.
# The host hashes the installed bytes it receives, and the installer verifies
# the actual target separately while holding the install locks.
while IFS='|' read -r name target permissions; do
    proof=$B/readback.$name
    rm -f "$proof" "$proof.absent"
    if { [ "$mode" = restore ] && ! regular "$B/$name.original"; } ||
        { [ "$mode" = install ] && [ "$name" = libcarplay_hook.so ] && regular "$B/$name.retired"; }; then
        echo absent > "$proof.absent" || fail "Cannot stage absence proof: $name"
    else
        ln -s "$target" "$proof" && [ -L "$proof" ] || fail "Cannot stage readback link: $name"
    fi
done < "$B/profile-targets.txt"
# Verify the captured target state again after all staging, before any replacement.
while IFS='|' read -r expected target; do
    if [ "$expected" = absent ]; then absent "$target" || fail "Target appeared: $target";
    else regular "$target" && [ "$(checksum "$target")" = "$expected" ] || fail "Target changed: $target"; fi
done < "$B/target-before.txt"
for path in /dev/eso/dio_manager /tmp/wcp-dsicarplay-provider.lock; do absent "$path" || fail "Active CarPlay owner: $path"; done
verify /etc/eso/production/framework.json "$B/framework.json.stock.cksum" || fail 'Stock framework changed'
active_views_known
replacing=1
# Disable new launches until the full profile is committed and verified.
rm -f "$H/si_wireless.enabled" "$H/bt_loader_probe.arm" "$H/carplay_video_auto.enabled"
while IFS='|' read -r name target permissions; do
    case "$name" in si_wireless.enabled|bt_loader_probe.arm|carplay_video_auto.enabled) continue;; esac
    if [ "$mode" = install ] && [ "$name" = libcarplay_hook.so ] && regular "$B/$name.retired"; then rm -f "$target";
    elif [ "$mode" = restore ] && ! regular "$B/$name.original"; then rm -f "$target";
    else mv -f "$target.native-new.$token" "$target"; fi
done < "$B/profile-targets.txt"
while IFS='|' read -r name target permissions; do
    if [ "$mode" = install ]; then
        case "$name" in si_wireless.enabled|bt_loader_probe.arm|carplay_video_auto.enabled) continue;; esac
    fi
    if { [ "$mode" = restore ] && ! regular "$B/$name.original"; } ||
        { [ "$mode" = install ] && [ "$name" = libcarplay_hook.so ] && regular "$B/$name.retired"; }; then
        absent "$target" || fail "Restore absence differs: $name"
    else
        suffix=
        [ "$mode" = install ] || suffix=.original
        verify "$target" "$B/$name$suffix.cksum" || fail "Installed target differs: $name"
    fi
done < "$B/profile-targets.txt"
suffix=
[ "$mode" = install ] || suffix=.original
verify /eso/bin/apps/smartphone_integrator "$B/si_loader_launcher$suffix.cksum" &&
    verify /eso/bin/apps/btstack "$B/bt_loader_launcher$suffix.cksum" &&
    verify /etc/eso/production/smartphone_integrator.json "$B/smartphone_integrator.json$suffix.cksum" || fail 'Installed active firmware view differs'
if [ "$mode" = install ]; then
    for name in si_wireless.enabled bt_loader_probe.arm carplay_video_auto.enabled; do
        mv -f "$H/$name.native-new.$token" "$H/$name"
        verify "$H/$name" "$B/$name.cksum" || fail "Enable readback differs: $name"
    done
fi
sync
success=1
echo 'Complete native wireless SI profile verified; restart MMI normally with USB disconnected.'
