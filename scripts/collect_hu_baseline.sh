#!/bin/sh
# Read-only, best-effort inventory for the target QNX HU.
# Run through SSH stdin; save stdout/stderr on the workstation, not on the HU.
# Does not switch display contexts, enable logging, restart services or mount filesystems.

PATH=${PATH:+$PATH:}/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/bin:/mnt/app/armle/usr/sbin:/eso/bin/apps:/mnt/app/eso/bin/apps
export PATH

if [ "$(uname -s 2>/dev/null)" != QNX ]; then
    echo 'This collector must run on the QNX head unit.' >&2
    exit 2
fi

section()
{
    printf '\n=== %s ===\n' "$1"
}

run()
{
    printf '\n$'
    # The target's printf printed only the first argument for the repeated format.
    for cp_diag_arg do
        printf ' %s' "$cp_diag_arg"
    done
    printf '\n'
    "$@" 2>&1
    cp_diag_status=$?
    [ "$cp_diag_status" -eq 0 ] || printf '[exit %s]\n' "$cp_diag_status"
    return 0
}

file_info()
{
    [ -f "$1" ] || return 0
    run ls -l "$1"
    # Portable CRC and byte count, not a cryptographic build identity.
    if command -v cksum >/dev/null 2>&1; then
        run cksum "$1"
    fi
}

section 'System and available diagnostics'
run date
run uname -a
run id
for cp_diag_tool in pidin dmdt use cksum tail; do
    command -v "$cp_diag_tool" 2>/dev/null || printf 'Unavailable in PATH: %s\n' "$cp_diag_tool"
done
run df
run pidin ar

section 'Display diagnostic help (does not invoke dmdt)'
if [ -f /eso/bin/apps/dmdt ]; then
    run use /eso/bin/apps/dmdt
fi

section 'Installed RGI files'
for cp_diag_file in \
    /mnt/app/root/hooks/carplay_startup.sh \
    /mnt/app/root/hooks/carplay_cleanup.sh \
    /mnt/app/root/hooks/carplay_processes.sh \
    /mnt/app/root/hooks/libcarplay_hook.so \
    /mnt/app/root/hooks/maneuver_render \
    /mnt/app/eso/hmi/lsd/jars/carplay_hook.jar \
    /mnt/system/etc/eso/production/smartphone_integrator.json \
    /mnt/system/etc/eso/production/dio_manager.json; do
    if [ -f "$cp_diag_file" ]; then
        file_info "$cp_diag_file"
    else
        printf 'Not found at expected path: %s\n' "$cp_diag_file"
    fi
done

section 'Candidate stock binary paths (limited directory scan)'
# Firmware layouts differ. Missing files here do not prove a library is absent.
for cp_diag_dir in /eso/bin/apps /mnt/app/eso/bin/apps; do
    for cp_diag_file in "$cp_diag_dir/dio_manager" "$cp_diag_dir/dmdt"; do
        file_info "$cp_diag_file"
    done
done
for cp_diag_dir in /eso/lib /mnt/app/eso/lib /usr/lib /lib /proc/boot /mnt/app/armle/usr/lib; do
    for cp_diag_file in \
        "$cp_diag_dir"/libairplay.so* \
        "$cp_diag_dir"/libNme*.so* \
        "$cp_diag_dir"/libdm_modMain.so* \
        "$cp_diag_dir"/libdisplayinit.so* \
        "$cp_diag_dir"/libscreen.so* \
        "$cp_diag_dir"/libEGL.so* \
        "$cp_diag_dir"/libGLESv2.so* \
        "$cp_diag_dir"/libOmx*.so*; do
        file_info "$cp_diag_file"
    done
done

section 'Existing RGI log tails (logging settings unchanged)'
for cp_diag_file in \
    /tmp/carplay_hook.log \
    /tmp/carplay_java.log \
    /tmp/carplay_java.log.1 \
    /tmp/maneuver_render.log \
    /tmp/carplay_wrapper.log; do
    section "$cp_diag_file"
    if [ -f "$cp_diag_file" ]; then
        run ls -l "$cp_diag_file"
        run tail -n 120 "$cp_diag_file"
    else
        printf 'Not found: %s\n' "$cp_diag_file"
    fi
done

section 'Inventory complete'
echo 'Display contexts, surface geometry and AirPlay negotiation still require separate inspection.'
