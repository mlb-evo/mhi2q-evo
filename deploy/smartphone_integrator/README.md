# Direct SI CarPlay child

The single native-SI profile launches the manager directly for both USB and WLAN:

```text
smartphone_integrator + libsi_wireless
  -> carplay_manager --si-session /tmp/carplay-manager-session.sock
```

SI owns the actual manager PID, init/setup, watchdog and teardown. Transport/bootstrap arrives on the authenticated session channel.
There is no maneuver monitor, startup helper sourcing or DIO fallback.

The complete reviewed configuration is
[`../unified_manager/smartphone_integrator.json`](../unified_manager/smartphone_integrator.json).
`carplay_child.json` documents that file's CarPlay child entry; never install it
as a configuration fragment. The SI hook matches the complete reviewed bytes
before admitting managed USB/WLAN sessions. The inherited
`IPL_CONFIG_DIR_DIO_MANAGER` selects the unchanged native service configuration
used by our manager; it does not launch the stock executable.

Restore returns the factory `smartphone_integrator.json`, which launches
`dio_manager` directly. The active child has an empty `cleanupScript`. Video supervision is independent
under servicemgr. Firmware `startup.sh` and installed `framework.json` are
unchanged. Full-profile matching, bundle tests and native SI/manager lifecycle
checks cover direct launch locally; actual QNX/COMM/phone validation is manual.
