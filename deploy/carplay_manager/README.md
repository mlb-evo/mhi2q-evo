# USB Identify/MFi review profile

This is an experimental profile for the first `carplay_manager` USB bootstrap.
The review-only directory has no installer. The separate install/restore bundle
requires full current HU originals and remains pending hardware validation.
Stock SI, USB preparation, framework.json and firmware startup.sh remain in place.
DSICarplay/HMI, AirPlay, media and OLD connector support are not implemented yet.

## Complete configuration and provenance

`smartphone_integrator.json.original` is the complete captured installed SI
configuration, not a pristine factory file. The saved `/etc` and `/mnt/system`
copies were identical: 7468 bytes, SHA-256
`9b6a1c6ba99e8bc9fd01ed01b1141c75772f1544f0f9a01c2e58d93a23a09855`.
Source: `local_logs/wireless-visit.hjhiu93v/files/mnt/system/etc/eso/production/`.
The capture already selects the project `carplay_startup.sh` supervisor.

The complete replacement changes only `children.carplay.exec` to
`carplay_manager` and `children.carplay.cleanupScript` to the empty string.
The child path, environment, watchdog and retry/stop timings are retained.
The retired supervisor cleanup must not act on the new process generation.
Restoration must put back the complete captured original and its existing
supervisor dependencies. Do not call this recovery a factory reset.

## Reviewed future destination mapping

| Local bundle filename | Destination | Purpose |
| --- | --- | --- |
| `carplay_manager` | `/mnt/app/root/hooks/carplay_manager` | Direct SI child and isolated USB session worker |
| `identity_provider` | `/mnt/app/root/hooks/identity_provider` | Live config identity and nvsku serial helper |
| `mfi_auth_helper` | `/mnt/app/root/hooks/mfi_auth_helper` | Stock MFi certificate/signature backend |
| `smartphone_integrator.json` | `/mnt/system/etc/eso/production/smartphone_integrator.json` | Complete SI child replacement configuration |
| `smartphone_integrator.json.original` | same configuration path, on recovery only | Complete saved pre-experiment configuration |

The helper destination paths are shared with the wireless profile. A future
installer must retain and verify their installed full originals for recovery,
and must refuse coexistence with the native wireless Agent owner or stock DIO.
Changing SI JSON alone does not disable the BT native receiver or SI hook.
Use unchanged stock SI executable for this test; restore the active native
wireless experiment through its retained recovery bundle first. This profile
does not replace SI or disable project hooks by altering firmware at runtime.

## Local packaging and acceptance boundary

`python3 scripts/package_carplay_manager.py` creates the new
`build/p5092-carplay-manager-review/` directory from compiled development
artifacts and the two reviewed full configuration files. It checks source
provenance, all three executable hashes/ARM ELF headers and the exact allowed
configuration changes. It refuses to overwrite an existing review directory.
This is not the full project build or native-SI installation package.

`install_carplay_manager.sh` performs whole-file install/restore with shared
installer locks, saved full original backups, verified adjacent stages, SI config
commit last, active config readback and grouped full-file readback. Rollback puts
back config first and restores previous helpers or removes previously absent
files. Failed rollback retains transaction locks; only the same bundle may use
`restore --resume`. Its persistent locks permit reacquiring the cleared /tmp
video lock after reboot. Unknown installed files, symlinks, changed dependencies,
foreign locks, active Agent owners and native wireless enables are rejected.
The installer does not stop firmware processes or alter SI/BT executables.

The bundle-only `file_verifier` is compiled from the existing SI launcher source;
only its independent `--cksum FILE` mode is invoked. It is never installed or
selected as an SI child. It supplies POSIX CRC/size without a HU shell cksum.
These checks detect compatibility and transfer errors; host-side retained-bundle
SHA-256 verification remains required. Locks/checks cannot protect against
arbitrary unrelated firmware writers.

`scripts/package_carplay_manager_install.py --baseline DIRECTORY` requires the
full current originals/explicit absence markers and stock SI/BT/framework
captures. The current SI config must match the captured original; a different
config requires a new full local original and reviewed replacement. The
unchanged stock framework copy is verification input only and is never installed.
See the manual workflow
for the complete filename mapping and single-directory upload/readback steps.

First manual acceptance: native Agent/service registration with SI; valid NEW
connector context; actual USB Detect/SYN/Identify acceptance; certificate and
20-byte signing challenge; AA05 and SETUP_COMPLETED; unplug/replug and helper
cleanup. Logs must distinguish link, Identify and authenticated readiness.
No STARTED, display or audio success is expected at this stage. Three bootstrap
attempts are bounded by 75 seconds each inside the child; SI watchdog and its
own supervision remain active and may terminate an attempt earlier.

## Updating only the runtime binary

`scripts/package_carplay_manager_update.py` freezes a runtime-only update from
the retained previous bundle, its verified actual install readback and a new
candidate bundle. It permits only carplay_manager bytes to differ. Helpers,
SI JSON, stock prerequisites and recovery dependencies must remain identical.
The validated `runtime-only` marker restricts installer stage/commit/rollback/
restore/readback to `/mnt/app/root/hooks/carplay_manager`. Other supplied files
are references for preflight and are never installed by this profile.

The previous runtime is included in full as `carplay_manager.original`; an
additional checked backup is copied before replacement. Update installation
requires phone disconnected and no Agent owner. It takes the same shared
locks and uses verified adjacent whole-file staging. A complete USB-profile
rollback is unnecessary for a runtime-only change.

Restore of this update returns the **previous experimental runtime**, not the
factory profile. To uninstall the USB experiment completely, first restore
this update, then restore its retained previous full bundle. Upload/readback
still use one recursive SCP for the complete directory, even though there is
only one installed replacement target.

A subsequent runtime-only update may use the previous runtime-only bundle and
its single `readback.carplay_manager` as the verified installed baseline. Helper
and configuration references must still match the candidate and are verified
by the installer before replacement. Each update retains the immediately
previous complete runtime binary; restore updates in reverse order before
using the initial full-install restore.
