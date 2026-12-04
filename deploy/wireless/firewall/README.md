# P5092 wireless receiver PF profiles

These four complete configuration files are installed in
`/net/mmx/mnt/system/etc/`. Each retains its own stock network profile and adds
scoped WLAN TCP/UDP allowances from `wireless_ports.h` before the uap0 quick
block. That reviewed block also includes link-local IPv6 `carplay0` media rules:
main TCP42104, buffered media TCP42112 and PCM UDP42106–42109, matching `src/carplay_manager/usb/airplay/ports.h`.
Wired event TCP5001 and timing UDP6020 use the existing stock CarPlay allowances.
The PCM service binds these fixed endpoints before SETUP succeeds. No ephemeral
UDP range or blanket USB pass rule is added.
The `pf*.conf.original` files are the complete luka-dev policies these profiles
extend (stock plus SSH and SDIS allowances). Native-SI restore installs the
stock profiles from `../../native_wireless/factory/` instead.

Wireless installation replaces boot profiles with these local files.
The previous installed policy and active RAM copy need not match our sources.
Each profile has one reviewed configuration and one full `.original` here.
Installed originals are not downloaded, backed up or copied per session.
The installer prints
exact local filenames, destinations and purposes before uploading anything.
It locks installation, checks staged bytes and filter syntax, replaces complete
files and verifies installed readback. Only newly uploaded bytes are downloaded
for verification. A failed replacement restores the repository `.original`
files; it does not restore an arbitrary previous HU policy. Failed rollback
retains its lock and transaction stages for recovery.
Bluetooth restore leaves the installed standard PF profiles in place.

The automatic bundle also replaces differing PF files regardless of their
previous policy, retaining its normal original backups and restore behavior.
`--keep-pf` explicitly skips that replacement. JSON policy checks are unchanged.

Changes take effect through normal MMI reboot and profile selection; no live
reload or firmware startup.sh changes are made. Install-time validation uses
`pfctl -n -R -f`: filter rules only. A full `-n` also evaluates stock ALTQ queues
and may fail when an inactive interface such as ppp0 does not exist.
