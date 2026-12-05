# M.I.B. SD packages and the GEM menu

The native wireless SI profile can be installed from an SD card with
[M.I.B. (More Incredible Bash)](https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash)
instead of SSH. The payload is the same verified bundle as
`build/p5092-native-wireless`; only the transport differs.

`python3 scripts/build_native_wireless.py` also writes
`build/p5092-native-wireless-mib/` and the same tree as
`build/p5092-native-wireless-mib.zip` (`scripts/package_mib.py`):

| Folder | `mod/custom.sh` runs |
| --- | --- |
| `install_MoreIncredibleBash/` | install or update (`mhi2q_evo_gem.sh install`) |
| `uninstall_MoreIncredibleBash/` | restore the factory state (`restore`) |
| `logs_MoreIncredibleBash/` | copy the CarPlay logs from `/tmp` to the card (`collect`) |

Each folder holds `mod/custom.sh`, the `command.sh` forwarder for M.I.B. up to
V3.7.1 ("Run individual script"), `mod/mhi2q-evo/` (the bundle, or only the menu
script for logs) and `mod/mhi2q-evo-logs/`. The head unit cannot create folders,
so the log folder ships with every package.

## Files

| Source | Installed as | Purpose |
| --- | --- | --- |
| `mhi2q_evo.esd` | `/mnt/app/eso/hmi/engdefs/mhi2q_evo.esd` | GEM screen `MHI2Q-EVO` under the GEM main screen |
| `mhi2q_evo_gem.sh` | `/mnt/app/root/hooks/mhi2q_evo_gem.sh` | status, install, restore and collect actions |
| `mhi2q_evo_{status,install,restore,collect}.sh` | `/mnt/app/root/hooks/` | one GEM entry each; GEM passes no arguments |
| generated `mhi2q_evo.build` | `/mnt/app/root/hooks/mhi2q_evo.build` | commit, build date and token prefix, shown by status |
| `custom-{install,uninstall,logs}.sh` | SD `mod/custom.sh` | M.I.B. "Run Custom Script" entry per package |
| `command.sh` | SD `mod/command.sh` | forwarder for older M.I.B. releases |

The menu files are ordinary targets of the single profile, absent in the
factory state: SSH and SD installs both install them, and restore removes them.
GEM reads its screens from `/ramdisk/engdefs` (firmware `gem.cfg`), so the menu
appears after the next MMI restart.

## Running from the card

`mhi2q_evo_gem.sh` runs on MMX (it forwards a launch from RCC with `on -f mmx`).
From the GEM menu it finds the bundle in `mod/mhi2q-evo` on SD1, then SD2. It
runs `install_native_wireless.sh` from the card and keeps each log and the
installer's `readback.report` in `mod/mhi2q-evo-logs/`. Back is ignored while
install or restore runs. Restore needs the card for the installer; the factory
files come from the `TARGET.original` copies install keeps on the unit.

The installer creates readback symlinks only when the bundle is staged in
`/mnt/app/root/hooks` (SSH upload); FAT cannot hold them. In both cases it
writes `readback.report` (cksum of every installed target). Verify a report
brought back from the card against the retained bundle:

```sh
python3 scripts/verify_mib_report.py /path/to/report build/p5092-native-wireless-mib/install_MoreIncredibleBash/mod/mhi2q-evo --mode install
```

`install_native_wireless.sh check` (the menu's status entry) classifies the
installed files as this build, the factory state, an earlier known build or
unknown, and changes nothing.

## Updating without a host session

An SD bundle accepts one earlier build as a whole as its update base. The
build embeds the checksum sets of up to 16 earlier builds from
`build/mib-history/`: every SD packaging records its own bundle there. To
accept a build installed earlier, for example over SSH from another checkout,
record its retained bundle before building:

```sh
python3 scripts/package_mib.py record /path/to/local_logs/native-si-deploy.ID/native-si-TOKEN-ID
```

Any other installed state stops the installer before it changes anything;
restore with the bundle that installed it first.
