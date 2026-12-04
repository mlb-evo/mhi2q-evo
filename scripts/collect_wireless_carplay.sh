#!/bin/sh
# QNX half of the wireless survey. Sent through SSH stdin; no HU file writes.
PATH=${PATH:+$PATH:}/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/bin:/mnt/app/armle/usr/sbin:/eso/bin/apps
export PATH
[ "$(uname -s 2>/dev/null)" = QNX ] || { echo 'QNX head unit required.' >&2; exit 2; }
wc_mode=${1:-snapshot}

# Bound each potentially slow diagnostic. Only our child processes are signalled.
run()
{
    printf '\n$'
    for wc_arg do printf ' %s' "$wc_arg"; done
    printf '\n'
    "$@" </dev/null 2>&1 &
    wc_child=$!
    (
        sleep 12
        echo '[deadline: stopping diagnostic]' >&2
        kill -TERM "$wc_child" 2>/dev/null
        sleep 2
        kill -KILL "$wc_child" 2>/dev/null
    ) </dev/null >/dev/null &
    wc_timer=$!
    wait "$wc_child"
    wc_rc=$?
    kill "$wc_timer" 2>/dev/null
    wait "$wc_timer" 2>/dev/null
    printf '[exit %s]\n' "$wc_rc"
}
section() { printf '\n=== %s ===\n' "$1"; }

# Explicitly scoped discovery. No recursive scan of user data or pairing stores.
candidates()
{
    for wc_dir in /etc/eso/production /mnt/system/etc/eso/production /etc/eso/presets; do
        for wc_file in "$wc_dir"/dio_manager.json "$wc_dir"/smartphone_integrator.json \
            "$wc_dir"/*bluetooth*.json "$wc_dir"/*wlan*.json "$wc_dir"/*wifi*.json; do
            [ ! -f "$wc_file" ] || printf '%s\n' "$wc_file"
        done
    done
    for wc_file in /etc/qversion /etc/project.txt /etc/hostapd*.conf /etc/wpa_supplicant.conf \
        /etc/uaputl*.conf /etc/wifidirect.conf /etc/dnsmasq*.conf /etc/dhcpd.conf \
        /etc/pf.conf /etc/pf.mlan0.conf /etc/wlan/*.ini \
        /etc/scripts/*ncm*.sh /etc/scripts/*mdns*.sh /etc/scripts/*wlan*.sh \
        /etc/scripts/*wifi*.sh /etc/scripts/*otg*.sh \
        /mnt/app/root/hooks/carplay_startup.sh /mnt/app/root/hooks/carplay_cleanup.sh; do
        [ ! -f "$wc_file" ] || printf '%s\n' "$wc_file"
    done
    for wc_dir in /eso/bin/apps /mnt/app/armle/usr/sbin /mnt/app/armle/bin \
        /eso/lib /mnt/app/armle/usr/lib /mnt/app/armle/usr/lib/cinemo \
        /mnt/app/armle/lib/dll /lib/dll /proc/boot; do
        for wc_file in "$wc_dir"/dio_manager "$wc_dir"/smartphone_integrator \
            "$wc_dir"/libairplay.so* "$wc_dir"/libNme*.so* "$wc_dir"/*bluetooth* \
            "$wc_dir"/*wlan* "$wc_dir"/*wifi* "$wc_dir"/*bth* "$wc_dir"/*80211* \
            "$wc_dir"/devnp-* "$wc_dir"/io-pkt* "$wc_dir"/*mdns* \
            "$wc_dir"/hostapd "$wc_dir"/wpa_supplicant; do
            [ ! -f "$wc_file" ] || printf '%s\n' "$wc_file"
        done
    done
}

case "$wc_mode" in
    manifest)
        candidates | while IFS= read -r wc_file; do cksum "$wc_file"; done
        exit 0 ;;
    capture)
        wc_iface=${2-}
        case "$wc_iface" in ''|*[!a-zA-Z0-9_.:-]*) exit 2;; esac
        command -v tcpdump >/dev/null 2>&1 || { echo 'tcpdump unavailable' >&2; exit 3; }
        # carplay0 may be created only AFTER USB is plugged in.
        wc_attempt=0
        until ifconfig "$wc_iface" >/dev/null 2>&1; do
            wc_attempt=$((wc_attempt + 1))
            [ "$wc_attempt" -lt 25 ] || { echo 'Interface did not appear' >&2; exit 4; }
            sleep 1
        done
        tcpdump -n -p -i "$wc_iface" -s 2048 -c 6000 -w - \
            'udp port 5353 or udp port 67 or udp port 68 or icmp6 or (tcp and not port 22)' \
            </dev/null &
        wc_capture=$!
        # Timer stderr/stdout detached so an interrupted SSH cannot leave a capture forever.
        (
            sleep 45
            kill -INT "$wc_capture" 2>/dev/null
            sleep 3
            kill -TERM "$wc_capture" 2>/dev/null
            sleep 2
            kill -KILL "$wc_capture" 2>/dev/null
        ) </dev/null >/dev/null 2>&1 &
        wc_watchdog=$!
        trap 'kill -INT "$wc_capture" 2>/dev/null' HUP INT TERM
        wait "$wc_capture"
        wc_rc=$?
        kill "$wc_watchdog" 2>/dev/null
        wait "$wc_watchdog" 2>/dev/null
        exit "$wc_rc" ;;
    inventory|snapshot) ;;
    *) echo 'Expected snapshot, inventory, manifest or capture.' >&2; exit 2 ;;
esac

section 'Time, platform, process arguments'
run date
run uname -a
run pidin ar
section 'Network interfaces, counters, routes, sockets'
run ifconfig -a
run netstat -in
run netstat -rn
run netstat -an
run arp -an
section 'Available diagnostics'
for wc_tool in pidin ifconfig netstat nicinfo sloginfo use tcpdump dns-sd \
    sdptool hciconfig hcitool btconfig hcidump hostapd_cli wpa_cli wlanconfig \
    uaputl mlanutl; do
    wc_path=$(command -v "$wc_tool" 2>/dev/null)
    [ -z "$wc_path" ] || printf 'TOOL %s %s\n' "$wc_tool" "$wc_path"
done
section 'Device and PPS names only'
for wc_dir in /dev /dev/socket /ramdisk/pps /ramdisk/pps/device /ramdisk/pps/iap2; do
    [ ! -d "$wc_dir" ] || run ls -l "$wc_dir"
done
section 'Optional read-only Bluetooth and AP queries'
if command -v hciconfig >/dev/null 2>&1; then run hciconfig -a; fi
if command -v hcitool >/dev/null 2>&1; then run hcitool dev; fi
if command -v sdptool >/dev/null 2>&1; then run sdptool browse local; fi
if command -v hostapd_cli >/dev/null 2>&1; then run hostapd_cli status; fi
if command -v wpa_cli >/dev/null 2>&1; then run wpa_cli status; fi
section 'Existing logs including rotated logs'
for wc_file in /tmp/carplay_hook.log /tmp/carplay_hook.log.1 /tmp/carplay_wrapper.log \
    /tmp/CinemoDioManager.log /tmp/*bluetooth*.log /tmp/*wlan*.log /tmp/*wifi*.log \
    /tmp/*hostap*.log /tmp/*mdns*.log; do
    if [ -f "$wc_file" ]; then
        section "$wc_file"
        run tail -n 1500 "$wc_file"
    fi
done
section 'System log buffer (no follow)'
run sloginfo

if [ "$wc_mode" = inventory ]; then
    section 'Driver information'
    run nicinfo
    section 'QNX usage text; utilities are NOT executed'
    for wc_tool in tcpdump nicinfo sdptool hciconfig hcitool btconfig hcidump \
        hostapd_cli wpa_cli wlanconfig uaputl mlanutl; do
        wc_path=$(command -v "$wc_tool" 2>/dev/null)
        [ -z "$wc_path" ] || run use "$wc_path"
    done
    section 'Candidate files'
    candidates
    section 'Configuration contents'
    for wc_file in /etc/eso/production/dio_manager.json \
        /etc/eso/production/smartphone_integrator.json \
        /mnt/system/etc/eso/production/dio_manager.json \
        /mnt/system/etc/eso/production/smartphone_integrator.json; do
        [ ! -f "$wc_file" ] || run cat "$wc_file"
    done
fi
section 'Complete'
