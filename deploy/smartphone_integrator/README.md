# Direct SI CarPlay child

The single native-SI profile launches the manager directly for both USB and WLAN:

```text
smartphone_integrator + libsi_wireless
  -> carplay_manager --si-session /tmp/carplay-manager-session.sock
```

The project `carplay_startup.sh`, its process helper `carplay_processes.sh`,
repository original/provenance copies and wrapper tests are removed. SI owns the actual manager PID, init/setup, watchdog
and teardown. Transport/bootstrap arrives on the authenticated session channel.
There is no maneuver monitor, startup helper sourcing or DIO fallback.

The complete reviewed configuration is
[`../unified_manager/smartphone_integrator.json`](../unified_manager/smartphone_integrator.json).
`carplay_child.json` documents that file's CarPlay child entry; never install it
as a configuration fragment. The SI hook matches the complete reviewed bytes
before admitting managed USB/WLAN sessions. The inherited
`IPL_CONFIG_DIR_DIO_MANAGER` selects the unchanged native service configuration
used by our manager; it does not launch the stock executable.

The user clarified that factory SI directly launches `dio_manager`; there is no
factory `carplay_startup.sh`. The retained modified `app.img` includes an older
project wrapper and process helper. Packaging keeps those exact image-base files solely for the
existing complete install/restore target contract, obtaining it from the
verified generated base-reset bundle rather than a repository startup source.
The active configuration never invokes it. Frozen recovery sessions and the
saved firmware image remain unchanged.

`carplay_cleanup.sh` remains a legacy recovery resource;
the active child has an empty `cleanupScript`. Video supervision is independent
under servicemgr. Firmware `startup.sh` and installed `framework.json` are
unchanged. Full-profile matching, bundle tests and native SI/manager lifecycle
checks cover direct launch locally; actual QNX/COMM/phone validation is manual.
