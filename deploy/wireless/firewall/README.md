# P5092 wireless receiver PF profiles

These four complete configuration files are installed in
`/mnt/system/etc/`. Each retains its own network profile and adds
scoped WLAN TCP/UDP allowances from `src/carplay_manager/wlan/ports.h` before
the uap0 quick block. That reviewed block also includes link-local IPv6
`carplay0` media rules: main TCP42104, buffered media TCP42112 and PCM
UDP42106–42109, matching `src/carplay_manager/usb/airplay/ports.h`.
Wired event TCP5001 and timing UDP6020 use the existing stock CarPlay allowances.
The PCM service binds these fixed endpoints before SETUP succeeds. No ephemeral
UDP range or blanket USB pass rule is added.

The build checks that each profile carries exactly one `WCP` block, equal to
the block `scripts/wireless_firewall.py` generates from the port definitions,
directly before the uap0 quick block. The rest of each file is reviewed as a
whole. The repository keeps no PF originals: install keeps a verified copy of
each factory profile on the unit, and restore returns it.

Changes take effect through normal MMI reboot and profile selection; no live
reload or firmware startup.sh changes are made.
