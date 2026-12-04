# P5092 video startup through dsistartup

`dsistartup.json:on_startup_normal` runs the project-owned shell supervisor with
`system-call`. The command detaches it with `&` and redirects all standard streams
away from the servicemgr command job. The supervisor contains a child launch function that checks enable/stop gates
and dependencies, sets the graphics environment and `exec`s the native service.
The service retains the PID of the supervisor’s direct child; no separate
`carplay_video_start.sh` is needed.

`deploy/dsistartup.json` is the only complete video startup configuration
replacement. Framework and servicemgr restart policy are not installed or
restored by this package. `startup.json` is the expected normal-startup command
used by host validators; it is not a separate installation payload.

## Ownership and limits

The shell supervisor owns one child PID and waits for its exit. It makes at most
three retries, five seconds apart, per supervisor invocation. The retry count
never resets during that invocation. It checks enable/stop gates before initial
launch and each retry; the native service monitors the same gates while running.
Removing enable or creating `/tmp/carplay_supervisor.stop` stops the service and
prevents another launch. Ordinary phone/dio disconnect does not stop the video
service. Bluetooth readiness and USB owner IPC never start the service.

`/tmp/carplay_video_supervisor.lock` is created exclusively with shell noclobber;
an existing lock is preserved and prevents another supervisor. It is removed on
handled exit, including exhausted retries. SIGTERM/HUP/INT stop and reap only
this shell's owned child, then remove its lock. A forced SIGKILL or abrupt crash
can leave the lock until reboot. Do not remove a live supervisor's lock. The
native service retains its independent singleton guard. Repeated startup after
exhaustion is an explicit new invocation; there is no unbounded nested loop or
whole-HU reset policy. The shell supervisor itself is not watched by servicemgr.

The supervisor never writes to firmware partitions. Runtime mutable files are
under existing `/tmp`, including supervisor lock/log, launch log, native log and
PID file. It works with boot-time read-only `/mnt/app` and `/mnt/system` and never
remounts them. Its log redirection is part of the dsistartup command. The child launch function
opens its early log before checking gates, then redirects the service log.

The current native build marker `carplay-video-lifecycle=servicemgr-v1` identifies
the existing singleton/stop/readiness CLI contract. No C behavior changed in this
transition; that historical string does not mean servicemgr now tracks the PID.

## Migration and full originals

Validators accept the exact old service/supervisor `procstart`, the completed
marker probe, or the current startup command. Unknown project commands, duplicates,
non-normal startup references and unrelated dsistartup edits are rejected.
The retired deployment directories are removed; small compatibility definitions
remain in the host validator. Historical full originals remain under `deploy/`.

The framework and restart configurations need no replacement: the supervisor
starts its own child without servicemgr registration. Earlier project entries,
if still present, are not started by the new dsistartup command.

Packaging copies the complete reviewed dsistartup bytes and the single supervisor script.
Config installation keeps backups, checks under the installer lock, staging,
post-replacement checks and rollback.

## Firmware evidence and hardware checks

The marker probe succeeded on the tested P5092 HU:
`system-call` from normal dsistartup created a boot-local marker after MMI restart.
The old runtime `/etc` framework was served by PID1 and did not contain ID360,
while dsistartup resolved to the disk file. This startup path requires no custom
framework entry, IFS modification or firmware `startup.sh` edit.

A short echo probe does not validate detached long-lived process lifetime. The
actual supervisor/service cold boot, graphics readiness, IPC, read-only runtime,
on-unit retry/shutdown and reboot behavior still require hardware checks.

Host checks: `tests/video_servicemgr_test.py`, `tests/video_supervisor_test.py`,
`tests/airplay_auto_install_test.py`, `tests/deploy_test.py` and
`tests/swdl_package_test.py`. The auto uploader sends the entire directory in one recursive SCP connection
into app-partition staging; it never opens one upload connection per file.

## Validated merged supervisor startup (2026-10-01)

User-provided captures `airplay-live.vQEWxx` and `airplay-live.pFWBnI` confirm
startup of the merged script after MMI restart: supervisor PID 925777 launched
service PID 999466 at boot clock 00:00:04 with `restarts=0`. Both snapshots retain
the same live service PID and `VS ready`, with no child exit or retry in the
captured supervisor log. The second capture contains type111 receive readiness,
successful decoder preflight, decoder startup and approximately 27–30 fps display
output with zero dropped-window frames in the sampled decoder metrics.
This validates startup and the captured phone video session, not wireless
handoff, repeated reboot/reconnect, View switching or on-unit crash recovery.
