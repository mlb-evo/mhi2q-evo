#!/bin/sh
# Read-only inventory for locating P5092 vehicle-data services below Java DSI.
# Save stdout on the workstation. No firmware, configuration or ECU writes.
# --rcc also runs the same inventory on the HU's RCC node via QNX 'on'.

case "${1-}" in
    '') lane_include_rcc=0 ;;
    --rcc) lane_include_rcc=1 ;;
    -h|--help)
        echo 'Usage: /bin/sh collect_lane_sources.sh [--rcc]'
        echo 'Lists service/library/configuration paths and sizes; reads no configuration contents.'
        exit 0 ;;
    *) echo 'Usage: /bin/sh collect_lane_sources.sh [--rcc]' >&2; exit 2 ;;
esac
[ "$#" -le 1 ] || { echo 'Too many arguments.' >&2; exit 2; }

if [ "$(uname -s 2>/dev/null)" != QNX ]; then
    echo 'Run this collector on the QNX head unit, or send it to SSH stdin.' >&2
    exit 2
fi

PATH=${PATH:+$PATH:}/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/armle/bin:/armle/usr/bin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin
export PATH

# Keep the payload literal: it contains no host-provided paths or executable input.
lane_payload=$(cat <<'LANE_NODE_SCRIPT'
PATH=${PATH:+$PATH:}/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/armle/bin:/armle/usr/bin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin
export PATH
echo
echo '=== Node ==='
uname -a
echo
echo '=== Available read-only inspection tools ==='
for lane_tool in pidin use strings ls on; do
    command -v "$lane_tool" 2>/dev/null || echo "Unavailable: $lane_tool"
done

# Direct children only. No recursive flash traversal, device reads or hash scans.
# Include all names here so an opaque service name is not silently filtered out.
for lane_dir in \
    /proc/boot /usr/apps /usr/bin /usr/lib \
    /eso/bin /eso/bin/apps /eso/lib /etc/eso/production \
    /mnt/app/eso/bin /mnt/app/eso/bin/apps /mnt/app/eso/lib \
    /mnt/system/etc/eso/production \
    /mnt/app/eso/hmi/lsd/jars; do
    [ -d "$lane_dir" ] || continue
    echo
    echo "=== Directory: $lane_dir ==="
    ls -ln "$lane_dir" 2>&1
done

echo
echo '=== Known IPC/Qnet directory names (entries only) ==='
for lane_dir in /dev/name/local /dev/name/global /net; do
    [ -d "$lane_dir" ] || continue
    echo
    echo "$lane_dir"
    ls -1 "$lane_dir" 2>&1
done
echo
echo '=== Node inventory complete ==='
LANE_NODE_SCRIPT
)

echo 'P5092 lane/rear-radar source inventory v2'
echo
echo '=== Local node ==='
/bin/sh -c "$lane_payload"
lane_local_status=$?
echo
echo "Local inventory exit: $lane_local_status"

if [ "$lane_include_rcc" -eq 1 ]; then
    echo
    echo '=== RCC node (QNX on -f rcc) ==='
    if command -v on >/dev/null 2>&1; then
        on -f rcc /bin/sh -c "$lane_payload"
        lane_rcc_status=$?
        echo
        echo "RCC inventory exit: $lane_rcc_status"
        [ "$lane_rcc_status" -eq 0 ] || exit "$lane_rcc_status"
    else
        echo 'QNX on is unavailable; RCC was not inspected.' >&2
        exit 3
    fi
fi

echo
echo 'No configuration contents, live sensor values or lane geometry were captured.'
exit "$lane_local_status"
