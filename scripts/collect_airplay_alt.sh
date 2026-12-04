#!/bin/bash
# Run on Mac after disconnecting iPhone, before restarting MMI (which clears /tmp).
set -euo pipefail
[ "$#" = 0 ] || { echo 'Usage: bash scripts/collect_airplay_alt.sh' >&2; exit 2; }
case "$0" in */*) script_dir=${0%/*};; *) script_dir=.;; esac
cd "$script_dir/.."
umask 077
mkdir -p local_logs
capture_out=$(mktemp -d "$PWD/local_logs/airplay-alt.XXXXXX")
printf 'Saving to %s\n' "$capture_out"
for source in /tmp/carplay_hook.log /tmp/carplay_wrapper.log /tmp/carplay_alt.apv; do
    if ! scp -O "mmi:$source" "$capture_out/"; then
        printf 'Unavailable: %s (other collection continues)\n' "$source" >&2
    fi
done
if [ -f "$capture_out/carplay_hook.log" ]; then
    grep APALT "$capture_out/carplay_hook.log" || true
fi
if [ -s "$capture_out/carplay_alt.apv" ]; then
    if [ ! -x build/decode_airplay_capture ] || [ tools/airplay/decode_capture.swift -nt build/decode_airplay_capture ]; then
        swiftc -module-cache-path "${TMPDIR:-/tmp}/carplay-swift-cache" \
            tools/airplay/decode_capture.swift -o build/decode_airplay_capture
    fi
    if ! build/decode_airplay_capture "$capture_out/carplay_alt.apv" "$capture_out/first-frame.png" \
        > "$capture_out/decode.txt" 2>&1; then
        echo 'Offline decoding did not complete; capture and logs have been retained.' >&2
    fi
    cat "$capture_out/decode.txt"
fi
printf 'Collection saved: %s\n' "$capture_out"
