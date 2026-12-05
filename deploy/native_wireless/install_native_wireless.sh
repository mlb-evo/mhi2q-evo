#!/bin/sh
# One native wireless SI profile; restore returns the factory state.
# Unused luka-dev files left by earlier builds are removed by both install and
# restore. profile-targets.txt says per target what install does (install or
# remove) and what restore returns it to (original or absent).
# check only classifies the installed files against this bundle; it changes nothing.
# The bundle may run from its app-partition staging directory (SSH upload) or
# from an M.I.B. SD card. Readback links exist only in app-partition staging;
# FAT cannot hold them, so both write the readback.report checksum list.
set -eu
LD_LIBRARY_PATH=/eso/lib:/mnt/app/usr/lib:/mnt/app/armle/lib:/mnt/app/armle/lib/dll:/mnt/app/armle/usr/lib
export LD_LIBRARY_PATH
umask 077
[ "$#" = 1 ] || [ "$#" = 2 ] || exit 2
case "$1" in install|restore|check) mode=$1;; *) exit 2;; esac
resume=0
if [ "$#" = 2 ]; then [ "$1:$2" = restore:--resume ] || exit 2; resume=1; fi
B=$(CDPATH= cd "${0%/*}" && pwd)
H=/mnt/app/root/hooks
PFCTL=/mnt/app/armle/sbin/pfctl
LOCKS="/tmp/carplay_video_auto.install-lock /mnt/app/eso/bin/apps/btstack.loader-lock $H/carplay-manager.install-lock"
# Entry points start the profile: SI and btstack launchers, Java patch, SI and
# DSI startup configuration. Install commits them after every other target;
# restore and rollback return them to the base first. A partial set never runs.
ENTRY='si_loader_launcher bt_loader_launcher carplay_hook.jar smartphone_integrator.json dsistartup.json'
# Launchers of earlier builds started their hooks only while these files existed.
LEGACY_ENABLE="$H/si_wireless.enabled $H/bt_loader_probe.arm $H/carplay_video_auto.enabled"
fail() { echo "STOP: $*" >&2; exit 1; }
regular() { [ -f "$1" ] && [ ! -L "$1" ]; }
entry() { case " $ENTRY " in *" $1 "*) return 0;; esac; return 1; }
absent() { [ ! -e "$1" ] && [ ! -L "$1" ]; }
# Whether this mode leaves the target absent: leaves_absent INSTALL FACTORY.
leaves_absent() { if [ "$mode" = install ]; then [ "$1" = remove ]; else [ "$2" = absent ]; fi; }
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
if [ "$mode" != check ]; then
    for path in /dev/eso/dio_manager /tmp/wcp-dsicarplay-provider.lock; do absent "$path" || fail "Active CarPlay owner: $path"; done
fi
# Validate complete payloads/originals before mounting or acquiring any lock.
while IFS='|' read -r name target permissions install factory; do
    # The covered contract says whether install has a payload and whether the
    # factory state has the file; the bundle must agree with it.
    case "$install" in
        install) verify "$B/$name" "$B/$name.cksum" || fail "Payload differs: $name";;
        remove) absent "$B/$name" || fail "Removed file present in payload: $name";;
        *) fail "Invalid install action: $name";;
    esac
    case "$factory" in
        original) verify "$B/$name.original" "$B/$name.original.cksum" || fail "Original differs: $name";;
        absent) absent "$B/$name.original" || fail "Unexpected original: $name";;
        *) fail "Invalid factory state: $name";;
    esac
    regular "$target" || absent "$target" || fail "Nonregular target: $target"
done < "$B/profile-targets.txt"
previous=0
if ! absent "$B/previous-profile"; then
    verify "$B/previous-profile" "$B/previous-profile.cksum" &&
        [ "$(cat "$B/previous-profile")" = native-si-app-image-base-v1 ] || fail 'Previous profile differs'
    while IFS='|' read -r name target permissions install factory; do
        regular "$B/$name.previous.cksum" || fail "Previous checksum missing: $name"
    done < "$B/profile-targets.txt"
    previous=1
fi
# Earlier builds an SD bundle may update without a host session: one checksum
# set per build, named by that build's transaction token.
known_builds=
if ! absent "$B/known-builds"; then
    verify "$B/known-builds" "$B/known-builds.cksum" || fail 'Known build list differs'
    while read -r id; do
        [ ${#id} = 32 ] || fail 'Invalid known build'
        case "$id" in *[!0-9a-f]*) fail 'Invalid known build';; esac
        [ "$id" != "$token" ] || fail 'Known build repeats this build'
        while IFS='|' read -r name target permissions install factory; do
            regular "$B/$name.known.$id.cksum" || fail "Known build checksum missing: $name"
        done < "$B/profile-targets.txt"
        known_builds="$known_builds $id"
    done < "$B/known-builds"
fi
selected=
owned=
replacing=0
success=0
system_mounted=0
app_mounted=0
original_matches() {
    if regular "$B/$1.original"; then verify "$2" "$B/$1.original.cksum"; else absent "$2"; fi
}
# Accepted target states: factory, this payload and, on update, the previous
# build or one known build. An earlier build that lacked or removed a target
# recorded it as absent: an expected checksum file holds cksum output or 'absent'.
expected_matches() {
    if [ "$(cat "$1")" = absent ]; then absent "$2"; else verify "$2" "$1"; fi
}
known() {
    original_matches "$1" "$2" ||
        verify "$2" "$B/$1.cksum" ||
        { [ "$previous" = 1 ] && expected_matches "$B/$1.previous.cksum" "$2"; } ||
        { [ -n "$selected" ] && expected_matches "$B/$1.known.$selected.cksum" "$2"; }
}
all_known() {
    while IFS='|' read -r name target permissions install factory; do
        known "$name" "$target" || return 1
    done < "$B/profile-targets.txt"
}
# Accept one earlier build as a whole, never a mix of files from several builds.
select_known_build() {
    selected=
    all_known && return 0
    for selected in $known_builds; do
        all_known && return 0
    done
    selected=
    return 1
}
all_installed() {
    while IFS='|' read -r name target permissions install factory; do
        if [ "$install" = remove ]; then absent "$target" || return 1;
        else verify "$target" "$B/$name.cksum" || return 1; fi
    done < "$B/profile-targets.txt"
    for path in $LEGACY_ENABLE; do absent "$path" || return 1; done
}
all_original() {
    while IFS='|' read -r name target permissions install factory; do
        original_matches "$name" "$target" || return 1
    done < "$B/profile-targets.txt"
    for path in $LEGACY_ENABLE; do absent "$path" || return 1; done
}
active_views_known() {
    known si_loader_launcher /eso/bin/apps/smartphone_integrator &&
        known bt_loader_launcher /eso/bin/apps/btstack &&
        known smartphone_integrator.json /etc/eso/production/smartphone_integrator.json || fail 'Active firmware view differs'
}
rollback() {
    rollback_ok=1
    # Revert the entry points before removing project-owned helpers.
    for phase in entry other; do
    while IFS='|' read -r name target permissions install factory; do
        if entry "$name"; then [ "$phase" = entry ] || continue; else [ "$phase" = other ] || continue; fi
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
    done
    rm -f $LEGACY_ENABLE || rollback_ok=0
    [ "$rollback_ok" = 1 ]
}
if [ "$mode" = check ]; then
    if all_installed; then echo 'STATE current: this build is installed.'
    elif all_original; then echo 'STATE factory: not installed; the unit has the factory files.'
    elif select_known_build; then echo 'STATE update: an earlier known build is installed; install updates it.'
    else echo 'STATE unknown: installed files are not from a known build; restore with the bundle that installed them.'; fi
    exit 0
fi
finish() {
    result=$?
    trap - 0
    if [ "$replacing" = 1 ] && [ "$success" = 0 ]; then
        echo 'Incomplete native SI transaction; restoring the complete factory state.' >&2
        if rollback; then replacing=0; else echo 'Recovery incomplete; retain locks and run this bundle restore --resume.' >&2; fi
    fi
    if [ "$replacing" = 0 ] || [ "$success" = 1 ]; then
        while IFS='|' read -r name target permissions install factory; do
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
select_known_build || :
active_views_known
: > "$B/target-before.txt"
while IFS='|' read -r name target permissions install factory; do
    known "$name" "$target" || fail "Unknown target; reset/recover the previous installation first: $target"
    if absent "$target"; then echo "absent|$target"; else echo "$(checksum "$target")|$target"; fi
done < "$B/profile-targets.txt" > "$B/target-before.txt"
mount -uw /net/mmx/mnt/system || fail 'Cannot remount system'
system_mounted=1
while IFS='|' read -r name target permissions install factory; do
    path=$target.native-new.$token
    if [ "$mode" = restore ] && regular "$path"; then rm -f "$path"; fi
    absent "$path" || fail "Existing transaction stage: $target"
    source=$B/$name
    [ "$mode" = install ] || source=$B/$name.original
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
rm -f "$B/readback.report"
case "$B" in
    "$H"/*)
        while IFS='|' read -r name target permissions install factory; do
            proof=$B/readback.$name
            rm -f "$proof" "$proof.absent"
            if leaves_absent "$install" "$factory"; then
                echo absent > "$proof.absent" || fail "Cannot stage absence proof: $name"
            else
                ln -s "$target" "$proof" && [ -L "$proof" ] || fail "Cannot stage readback link: $name"
            fi
        done < "$B/profile-targets.txt";;
esac
# Verify the captured target state again after all staging, before any replacement.
while IFS='|' read -r expected target; do
    if [ "$expected" = absent ]; then absent "$target" || fail "Target appeared: $target";
    else regular "$target" && [ "$(checksum "$target")" = "$expected" ] || fail "Target changed: $target"; fi
done < "$B/target-before.txt"
for path in /dev/eso/dio_manager /tmp/wcp-dsicarplay-provider.lock; do absent "$path" || fail "Active CarPlay owner: $path"; done
verify /etc/eso/production/framework.json "$B/framework.json.stock.cksum" || fail 'Stock framework changed'
active_views_known
replacing=1
# Earlier launchers stop loading their hooks first, so an update never runs a mix.
rm -f $LEGACY_ENABLE || fail 'Cannot remove earlier enable files'
commit() {
    while IFS='|' read -r name target permissions install factory; do
        if entry "$name"; then [ "$1" = entry ] || continue; else [ "$1" = other ] || continue; fi
        if leaves_absent "$install" "$factory"; then
            rm -f "$target"
            absent "$target" || fail "Absence differs: $name"
        else
            mv -f "$target.native-new.$token" "$target"
            suffix=
            [ "$mode" = install ] || suffix=.original
            verify "$target" "$B/$name$suffix.cksum" || fail "Installed target differs: $name"
        fi
    done < "$B/profile-targets.txt"
}
if [ "$mode" = install ]; then commit other; commit entry; else commit entry; commit other; fi
for path in $LEGACY_ENABLE; do absent "$path" || fail "Earlier enable file present: $path"; done
suffix=
[ "$mode" = install ] || suffix=.original
verify /eso/bin/apps/smartphone_integrator "$B/si_loader_launcher$suffix.cksum" &&
    verify /eso/bin/apps/btstack "$B/bt_loader_launcher$suffix.cksum" &&
    verify /etc/eso/production/smartphone_integrator.json "$B/smartphone_integrator.json$suffix.cksum" || fail 'Installed active firmware view differs'
sync
success=1
# The verified result is committed; the report is evidence for the host only.
if ! { echo mhi2q-evo-report-v1; echo "mode|$mode"; echo "token|$token"
        while IFS='|' read -r name target permissions install factory; do
            if absent "$target"; then echo "absent|$target"; else echo "$(checksum "$target")|$target"; fi
        done < "$B/profile-targets.txt"; } > "$B/readback.report"; then
    echo "WARNING: cannot write $B/readback.report; the installation itself is verified." >&2
fi
echo 'Complete native wireless SI profile verified; restart MMI normally with USB disconnected.'
