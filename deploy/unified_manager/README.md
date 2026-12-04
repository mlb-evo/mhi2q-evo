# Unified SI-owned manager profile

This is the reviewed configuration source for the SI-owned USB/WLAN manager.
Both transports launch `carplay_manager --si-session
/tmp/carplay-manager-session.sock` directly from SI. There is no startup shell
wrapper, maneuver monitor, stock DIO fallback or hook preload in this path.
The native package builder supports `--unified --baseline CAPTURE_DIRECTORY` and
joins this complete configuration with the manager, SI hook/launcher, no-spawn BT
bootstrap and existing audio/video dependencies in `build/p5092-native-wireless`.
The complete local installation bundle was rebuilt and verified on 2026-10-26,
including fresh Java/native/audio/video/renderer artifacts and ABI reports.
HU installation/session validation remains pending. The single supported
installation package selects this unified profile; older profile notes below
describe retained migration/recovery history.

| Local file | Full replacement destination | Purpose |
| --- | --- | --- |
| `smartphone_integrator.json` | `/mnt/system/etc/eso/production/smartphone_integrator.json` | SI directly launches `carplay_manager --si-session /tmp/carplay-manager-session.sock` |
| `smartphone_integrator.json.original` | Same path, recovery only | Complete captured original, identical to the original in `deploy/carplay_manager/` |

The candidate preserves all fields from `deploy/carplay_manager/` except the
CarPlay child executable and parameters. SI still discovers/prepares USB, launches the actual
process and owns its PID/callback lifetime. Stock installed COMM configuration
and firmware boot scripts are unchanged.

The SI hook embeds the complete reviewed candidate bytes at build time. It
selects managed USB policy only when the installed complete file matches those
bytes; no runtime configuration generation or environment switch enables it.
This match selects policy. Actual native admission and transport credential
selftest still precede registration handover. Other profiles retain native
launch behavior; other applications use the original launch trampoline.

Gateway `0x184b60` accepts a deferred SI request after the actor retains the real
prepared USB context. No PID or readiness is synthesized. The actor waits for
original registration closure, then executes the original native launch wrapper.
The authenticated descriptor names the actual spawned PID. Init/setup waits for
both private proxy readiness and descriptor ACK.

MMI/device/factory requests use the SI queue. The actor stops and drains before
native forwarding. A selected row removal retains that row through cleanup. Updates retain a native
payload copy and apply it only after cleanup.
Duplicate MMI connect for the active device/app does not restart the process.

`unified-manager.profile` selects the installer's managed-file transaction. The
builder requires a verified full captured baseline, exact config bytes embedded
in the SI hook, fresh manager/BT source hashes and complete embedded BT helpers.
The installer stages all replacements before enabling launches, includes the
manager/config/helpers in rollback and grouped readback, and retains locks if
recovery fails. Restore returns full originals or verified absence. The installed
stock framework and firmware boot scripts are unchanged.

A legacy BT-owned receiver must not retain the shared native Agent while SI
starts the unified manager. The installer rejects an active provider and unknown
managed targets. See `docs/deploy/p5092-unified-manager-manual-test.md` for the
manual validation sequence; local packaging tests do not prove a session on HU.

For a direct upgrade from the reviewed USB-control profile, select
`--migration-capture local_logs/unified-current-profile` when packaging. All four
`migration.*` captures must match `usb-migration.json` exactly; unknown or partial
captures are rejected. The full reviewed USB configuration is retained as
`smartphone_integrator.json.usb-original`. The package uses these captured binaries
and this configuration as its `.original` recovery files, rather than absence
markers from the older stock baseline. The stock configuration remains included
as `smartphone_integrator.json.stock` for review only. Restore/failed-install
rollback returns the previous USB profile. Installed-target checks remain exact.

Normal unified installation now uploads a compact projection instead of the
complete local recovery directory. The projection contains replacements, checksum
metadata, absence markers and an exact recovery-source map. Original/stock bodies,
dependency copies, reports and documentation stay on the Mac. The map reuses
byte-matching originals already in the retained c1bd.../eed91... staging archive
and its four migration captures. Installer checks every source against the frozen
checksum sidecars before replacement and retains installed readback/rollback.
Do not remove that recovery archive while using this compact install mode.

A missing/mismatched local reference rejects projection creation before SSH;
there is no fallback to uploading originals. A missing/mismatched HU reference
stops the installer before changes. Explicit restore still uploads the retained
complete recovery bundle when originals are actually needed; it ignores any old
compact marker and does not depend on the reference archive surviving.
