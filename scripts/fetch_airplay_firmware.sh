#!/bin/bash
# Read stock P5092 AirPlay/Cinemo binaries over SSH. Run on the workstation.
# The HU only executes uname/cksum and serves files via legacy SCP.
set -euo pipefail

usage() {
    echo 'Usage: bash scripts/fetch_airplay_firmware.sh [ssh-alias|user@host]'
    echo 'Default: mmi (SSH config alias); output: a new local_logs/p5092-airplay.* directory.'
    echo 'Uses normal SSH authentication and host-key verification; writes nothing on the HU.'
}
case "${1-}" in
    -h|--help) usage; exit 0 ;;
esac
[ "$#" -le 1 ] || { usage >&2; exit 2; }
airplay_target=${1:-mmi}
case "$airplay_target" in
    ''|-*|*[!a-zA-Z0-9_@.:-]*) echo 'Invalid SSH destination.' >&2; exit 2 ;;
esac

for airplay_tool in ssh scp cksum cmp shasum mktemp; do
    command -v "$airplay_tool" >/dev/null || {
        echo "Required workstation tool is missing: $airplay_tool" >&2; exit 2;
    }
done
airplay_root=$(cd "$(dirname "$0")/.." && pwd)
umask 077
mkdir -p "$airplay_root/local_logs"
airplay_out=$(mktemp -d "$airplay_root/local_logs/p5092-airplay.XXXXXX")
trap 'echo "Collection incomplete; retained files: $airplay_out" >&2' ERR
printf 'Collecting from %s into %s\n' "$airplay_target" "$airplay_out"
airplay_ssh_options=(-o ConnectTimeout=8 -o ConnectionAttempts=1 -o ControlMaster=no -o ControlPath=none)

# This command is literal. No local argument becomes remote shell source.
airplay_manifest_command='set -e
test "$(uname -s)" = QNX
for airplay_file in \
    /eso/lib/libairplay.so \
    /eso/bin/apps/dio_manager \
    /mnt/app/armle/usr/lib/libNme.so \
    /mnt/app/armle/usr/lib/libNmeSDK.so \
    /mnt/app/armle/usr/lib/libNmeBaseClasses.so; do
    cksum "$airplay_file"
done'

ssh "${airplay_ssh_options[@]}" "$airplay_target" "$airplay_manifest_command" > "$airplay_out/remote-before.cksum"
mkdir "$airplay_out/firmware"
airplay_count=0
while read -r airplay_crc airplay_size airplay_source; do
    case "$airplay_source" in
        /eso/lib/libairplay.so|/eso/bin/apps/dio_manager|/mnt/app/armle/usr/lib/libNme.so|/mnt/app/armle/usr/lib/libNmeSDK.so|/mnt/app/armle/usr/lib/libNmeBaseClasses.so) ;;
        *) echo "Unexpected manifest path: $airplay_source" >&2; exit 1 ;;
    esac
    case "$airplay_crc:$airplay_size" in
        *[!0-9:]*|:*|*:) echo 'Invalid remote checksum.' >&2; exit 1 ;;
    esac
    airplay_name=${airplay_source##*/}
    airplay_copy="$airplay_out/firmware/$airplay_name"
    [ ! -e "$airplay_copy" ] || { echo 'Duplicate manifest entry.' >&2; exit 1; }
    scp -O "${airplay_ssh_options[@]}" "$airplay_target:$airplay_source" "$airplay_copy.part" < /dev/null
    read -r airplay_local_crc airplay_local_size airplay_unused < <(cksum "$airplay_copy.part")
    if [ "$airplay_local_crc" != "$airplay_crc" ] || [ "$airplay_local_size" != "$airplay_size" ]; then
        echo "Transfer checksum mismatch: $airplay_name" >&2
        exit 1
    fi
    mv "$airplay_copy.part" "$airplay_copy"
    printf '%s %s %s\n' "$airplay_local_crc" "$airplay_local_size" "$airplay_name" >> "$airplay_out/local.cksum"
    airplay_count=$((airplay_count + 1))
done < "$airplay_out/remote-before.cksum"
[ "$airplay_count" -eq 5 ] || { echo 'Expected exactly five stock binaries.' >&2; exit 1; }

ssh "${airplay_ssh_options[@]}" "$airplay_target" "$airplay_manifest_command" > "$airplay_out/remote-after.cksum"
cmp "$airplay_out/remote-before.cksum" "$airplay_out/remote-after.cksum"
(
    cd "$airplay_out/firmware"
    shasum -a 256 libairplay.so dio_manager libNme.so libNmeSDK.so libNmeBaseClasses.so
) > "$airplay_out/SHA256SUMS"
printf 'Source: %s\nCollected (UTC): %s\nFive copies match stable remote POSIX checksums.\n' \
    "$airplay_target" "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" > "$airplay_out/COMPLETE.txt"
trap - ERR
printf 'Verified collection: %s\n' "$airplay_out"
