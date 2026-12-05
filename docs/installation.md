# Building, installing and restoring

There is one supported installation: **native wireless SI** with the SI-owned
`carplay_manager`, packaged as `build/p5092-native-wireless`. It targets MHI2Q
units running firmware **P5092** (`MU1329-MHI2Q_ER_AUG22_P5092`). Stock binaries
are pinned by SHA-256, so other firmware versions are refused by the build and
by the installer.

> **Warning.** Installation replaces firmware files on the head unit. Before a
> factory file is replaced for the first time, the installer keeps a verified
> copy next to it (`TARGET.original`); restore uses these copies. If they are
> lost, follow [manual factory restore](#manual-factory-restore).

## Prerequisites

Host (macOS or Linux):

- Docker. Java builds in `eclipse-temurin:8-jdk-jammy`. Native code builds in
  a local `qnx65-armv7-toolchain:latest` image with the QNX 6.5 ARMv7
  toolchain. That image is not distributed with this repository; you must
  build it yourself from a QNX 6.5 SDP installation.
- Python 3 with [Unicorn](https://www.unicorn-engine.org/) (used to execute
  firmware code in ABI checks). Packages installed into `build/host-python-deps`
  are picked up automatically.
- An SSH host alias `mmi` that reaches a root shell on the head unit (with
  `scp -O` support). Getting shell access to the unit is outside this project.

## Firmware inputs

The build links against, patches and verifies real firmware files. They are
copyrighted and are **not** in this repository. Extract them from your own unit
or firmware update package and place them at these paths:

| Path | Contents |
| --- | --- |
| `../carplay-nav/MU1329-MHI2Q_ER_AUG22_P5092-JTB-07407.02.17119309C5/advanced/` | P5092 firmware update package; `MU1329-FW-images/MMX2/app/70/default/app.img` supplies the stock SI/BT executables (identical to the factory image) |
| `local_logs/p5092-analysis/P5092-lsd.jar` | HMI `lsd.jxe` converted to a JAR, including the OSGi classes |
| `local_logs/p5092-comm-libraries.hg55x9j0/files/lib/` | Stock `libcomm.so`, `libutil.so` and related libraries |
| `local_logs/carplay-manager-baseline/p5092-carplay-manager-capture/` | Captured baseline of the files the package manages |

`local_logs/` is ignored by Git.

**Known limitation:** packaging also reads recovery inputs left by earlier
project builds: `build/car-test-20261004/p5092-airplay-auto/` (previous video
binaries) and `build/si-wireless/rollback-inputs/carplay_hook.jar.*` (previously
installed Java patch). A clean clone does not have them yet, so the final
packaging step cannot be reproduced without them.

`scripts/build_java.sh` also accepts any
other firmware JAR explicitly (`./scripts/build_java.sh path/to/lsd.jar`); it
must contain the OSGi classes.

## Build

From the repository root:

```sh
python3 scripts/build_native_wireless.py
```

This is the only installation build. It rebuilds the Java patch, the SI and BT
hooks and launchers, the manager with its embedded helpers, the audio and video
services, the decoders and the maneuver renderer. It runs the ARM ABI checks
and assembles `build/p5092-native-wireless`. It then verifies manifest hashes,
fresh artifacts, the embedded BT helpers and the packaged JAR, and writes
`build/native-wireless-build-verification.json`. The same verified payload is
packaged for M.I.B. SD cards as `build/p5092-native-wireless-mib.zip`
([Install from an SD card](#install-from-an-sd-card-mib)). The other `scripts/build_*.sh`
are internal stages.

The Java build also inserts the voice-button branch into the stock SDS class
with `tools/java_patch/PatchVoiceButton.java`. An unrecognised branch layout
fails the build.

## Install

```sh
./scripts/deploy.sh install
```

The first install needs a unit in the factory state for every file the profile
manages. A unit still on the luka-dev `app.img` is rejected before any change.

The bundle's `profile-targets.txt` lists every target with its destination, what
install does with it and what restore returns it to. Disconnect USB/CarPlay and
end any calls while files are replaced.

The wrapper remounts the app partition, uploads the whole bundle to
`/mnt/app/root/hooks/` with one recursive SCP and runs the installer. The
installer validates every file, dependency and input before replacing anything,
using locks, stage checks and installed readback. The wrapper then downloads one
grouped readback and compares it with the local package. After a verified
install, restart the MMI normally.

Each run creates a frozen session under `local_logs/native-si-deploy.ID`. Keep it.

### Updating

Run the same command for a newer build. No restore or intermediate restart is
needed. The wrapper finds the one verified installed session and records the
checksums of its replacement files in the new session. On the unit, the installer
accepts only factory bytes, the new bytes or those exact previous bytes. Any other
file content stops the installation. After success, the previous session is
marked `superseded` but kept.

### Collecting logs

```sh
./scripts/deploy.sh collect
./scripts/deploy.sh collect --session /absolute/path/to/local_logs/native-si-deploy.ID
```

`collect` never writes to `/mnt/app`. It downloads the project logs that exist
in `/tmp`, plus a `pidin` process snapshot, with one SCP. Logs are cleared on
reboot, so collect before restarting. The main logs are:

| Log | Source |
| --- | --- |
| `/tmp/carplay-manager.log` | `carplay_manager` (USB and Wi-Fi sessions) |
| `/tmp/carplay-si-loader.log`, `/tmp/carplay-si-hook.log` | SI launcher and hook |
| `/tmp/bt_loader_launcher.log`, `/tmp/bt_loader_probe.log` | BT launcher and hook |
| `/tmp/carplay_video_service.log`, `/tmp/carplay_video_start.log` | Video service |
| `/tmp/maneuver_render.log` | Maneuver renderer |
| `/tmp/carplay_java.log` (`.1` = previous) | Java patch |

## Install from an SD card (M.I.B.)

Without SSH, install from an SD card prepared with
[M.I.B.](https://github.com/Mr-MIBonk/M.I.B._More-Incredible-Bash) and with GEM
enabled. The package contains the same payload as `deploy.sh install`.

1. Unzip `build/p5092-native-wireless-mib.zip`. Copy the `mod` folder of
   `install_MoreIncredibleBash` to the top level of the M.I.B. SD card,
   replacing `custom.sh` and `command.sh`. Copy without macOS `._` files
   (for example `cp -X` or `COPYFILE_DISABLE=1`).
2. Disconnect USB and wireless CarPlay and end any calls. Insert the card in SD1.
3. In GEM, run **m.i.b. → Advanced Settings → Run Custom Script** (M.I.B.
   V3.7.1 and older: **Run individual script**). Wait until the output ends;
   do not press Back or remove the card.
4. Restart the MMI normally. GEM now has a **MHI2Q-EVO** screen.

The **MHI2Q-EVO** screen in GEM has these entries; install, restore and status
use the bundle in `mod/mhi2q-evo` on the card:

| Entry | Action |
| --- | --- |
| Check installed build and SD card for updates | shows the installed build and the card's build, and whether the card's build is installed, can update it, or the unit is in an unknown state; changes nothing |
| Install or update from SD card | installs the card's build; an update needs no restore |
| Restore factory state from SD card | the same restore as `deploy.sh restore`; removes the menu |
| Save CarPlay logs to SD card | copies the `/tmp` logs and a process snapshot to `mod/mhi2q-evo-logs` |

Every run keeps its log and the installer's `readback.report` in
`mod/mhi2q-evo-logs` on the card. To verify a report on the host:

```sh
python3 scripts/verify_mib_report.py REPORT build/p5092-native-wireless-mib/install_MoreIncredibleBash/mod/mhi2q-evo --mode install
```

An SD update accepts only an earlier build the bundle knows. See
[`deploy/mib/README.md`](../deploy/mib/README.md#updating-without-a-host-session)
to accept a build installed over SSH. Without a menu, use
`uninstall_MoreIncredibleBash` to restore and `logs_MoreIncredibleBash` to
collect logs in the same way as step 1–3.

## Restore

```sh
./scripts/deploy.sh restore
./scripts/deploy.sh restore --session /absolute/path/to/local_logs/native-si-deploy.ID
```

Restore returns the unit to the factory state: it copies the factory files
(stock SI and BT executables, SI and DSI startup configuration, PF profiles)
back from the `TARGET.original` copies the first install kept on the unit,
removes every other file it manages, including the RGI Java patch, and then
removes the copies. The bundle itself carries no factory files. The stock PF profiles do not allow SSH on ppp,
wlan or dbg: after a restore and reboot, SSH on those interfaces stops working.
Restore does not depend on old staging on the unit. A failure before commit
leaves the installed build in place. A failure after replacement has started
rolls back to the factory state, which also ends SSH access after reboot. If the rollback does not finish, it keeps
its locks, and the wrapper resumes it automatically on the next restore.
Persistent accessory identity is retained. Restart the MMI after restore.

## Manual factory restore

Needed only when install or restore stops with `No factory copy of TARGET` or
`Factory copy differs`: a factory file was replaced and its `TARGET.original`
copy on the unit is missing or damaged. The factory files come from the
MU1329 `MHI2Q_ER_AUG22_P5092` firmware, not from the unit or the repository:

- a full build extracts the stock `smartphone_integrator` and `btstack` from
  `app.img` into `build/native-wireless-recovery/`;
- copy `smartphone_integrator.json` and `dsistartup.json` (`etc/eso/production/`)
  and `pf.conf`, `pf.ecm0.conf`, `pf.mlan0.conf`, `pf.ppp0.conf` (`etc/`) from the
  firmware `efs-sys/10/default/system.img` into the same folder.

Check every file before the upload: `cksum` of each must equal the last column
of its row in `build/p5092-native-wireless/profile-targets.txt`
(`smartphone_integrator` is the `si_loader_launcher` row, `btstack` the
`bt_loader_launcher` row).

1. On the unit, remount both partitions:

   ```sh
   mount -uw /net/mmx/mnt/app
   mount -uw /net/mmx/mnt/system
   ```

2. On the host, upload the folder with one recursive SCP:

```sh
scp -O -r build/native-wireless-recovery mmi:/mnt/app/root/hooks/
```

3. On the unit, put each factory file back through a staged copy and remove
   the damaged factory copies:

   ```sh
   R=/mnt/app/root/hooks/native-wireless-recovery
   for f in smartphone_integrator btstack; do
       cp $R/$f /mnt/app/eso/bin/apps/$f.factory-new && chmod 755 /mnt/app/eso/bin/apps/$f.factory-new &&
           mv /mnt/app/eso/bin/apps/$f.factory-new /mnt/app/eso/bin/apps/$f
   done
   for f in smartphone_integrator.json dsistartup.json; do
       cp $R/$f /mnt/system/etc/eso/production/$f.factory-new && chmod 644 /mnt/system/etc/eso/production/$f.factory-new &&
           mv /mnt/system/etc/eso/production/$f.factory-new /mnt/system/etc/eso/production/$f
   done
   for f in pf.conf pf.ecm0.conf pf.mlan0.conf pf.ppp0.conf; do
       cp $R/$f /mnt/system/etc/$f.factory-new && chmod 644 /mnt/system/etc/$f.factory-new &&
           mv /mnt/system/etc/$f.factory-new /mnt/system/etc/$f
   done
   rm -f /mnt/app/eso/bin/apps/smartphone_integrator.original /mnt/app/eso/bin/apps/btstack.original
   rm -f /mnt/system/etc/eso/production/smartphone_integrator.json.original /mnt/system/etc/eso/production/dsistartup.json.original
   rm -f /mnt/system/etc/pf.conf.original /mnt/system/etc/pf.ecm0.conf.original /mnt/system/etc/pf.mlan0.conf.original /mnt/system/etc/pf.ppp0.conf.original
   rm -rf $R
   ```

4. Run `./scripts/deploy.sh restore` (or the GEM restore entry). It checks
   every factory file against the bundle's checksums and removes the remaining
   profile files. A following install keeps new copies.

The stock PF profiles have no SSH allowances: after the next reboot SSH on ppp,
wlan and dbg stops working until the profile is installed again.

## Manual installation

The wrapper is the supported path. If you must run the steps by hand, keep each
transfer to one recursive SCP and never upload individual files.

1. On the unit, remount the app partition for staging:

   ```sh
   mount -uw /net/mmx/mnt/app
   ```

2. On the host, upload the whole bundle:

```sh
scp -O -r build/p5092-native-wireless mmi:/mnt/app/root/hooks/
```

3. On the unit, install from the uploaded directory:

   ```sh
   chmod 755 /mnt/app/root/hooks/p5092-native-wireless/si_loader_launcher /mnt/app/root/hooks/p5092-native-wireless/install_native_wireless.sh
   sh /mnt/app/root/hooks/p5092-native-wireless/install_native_wireless.sh install
   ```

4. Before restarting, read back the whole directory and verify it on the host:

```sh
scp -O -r mmi:/mnt/app/root/hooks/p5092-native-wireless build/native-si-install-readback
python3 scripts/verify_native_wireless_readback.py build/native-si-install-readback --mode install
```

To restore by hand, run `install_native_wireless.sh restore` from the same
uploaded bundle (append `--resume` only if a rollback explicitly kept its own
locks), then verify:

```sh
scp -O -r mmi:/mnt/app/root/hooks/p5092-native-wireless build/native-si-restore-readback
python3 scripts/verify_native_wireless_readback.py build/native-si-restore-readback --mode restore
```

## Checks in the car

Host tests do not prove behaviour on the unit. After installing, check each item
and record it separately as passed, failed (with the reason) or not tested:

| Area | Expected |
| --- | --- |
| Startup | Initialization screen, then CarPlay; no repeated launch/disappear cycles |
| Main screen (wired and wireless) | Correct 1024×480 picture, consent dialog not empty |
| Cluster | Full and Small views, car position and cropping; map shown only with VC map view **Traffic** |
| Route guidance / HUD | Route start and end, maneuvers, lanes, distance, HUD; Apple Maps and Google Maps |
| Appearance | Day / Night / Auto on main screen and cluster |
| Input | Rotary both ways, fast clicks, Select/Back press and release; touchpad; exactly one action per press |
| Steering wheel | Short voice press starts Siri; next/previous; roller zoom; OK hold ≥2 s opens the service menu |
| Focus | Leaving to stock radio or menus hands input back; returning restores it |
| Audio | Media, navigation prompts, Siri and calls, including the microphone |
| Phone | Cluster phone tab, recents and favourites, call controls |
| Continuity | 10 minutes of main screen and cluster together, including a static map |
| Reconnect | At least five disconnect/reconnect cycles without reboot |
| Reboot | New session after a cold start; no runtime writes to read-only partitions |
| After restore | Stock Bluetooth, stock USB CarPlay and stock screens work; no cluster RGI |
