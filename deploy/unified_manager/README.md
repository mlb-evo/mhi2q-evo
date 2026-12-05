# SI-owned manager profile

`smartphone_integrator.json` is the only reviewed SI configuration. Install
replaces `/mnt/system/etc/eso/production/smartphone_integrator.json` with it in
full. SI launches the manager directly for both USB and WLAN:

```text
smartphone_integrator + libsi_wireless
  -> carplay_manager --si-session /tmp/carplay-manager-session.sock
```

The file is the factory configuration
([`../native_wireless/factory/smartphone_integrator.json`](../native_wireless/factory/smartphone_integrator.json))
with only these fields of `children.carplay` changed. The build rejects any
other difference (`CARPLAY_CHILD` in `scripts/unified_manager_bundle.py`).

| Field | Factory | Profile |
| --- | --- | --- |
| `exec` | `dio_manager` | `carplay_manager` |
| `path` | `/mnt/app/eso/bin/apps` | `/mnt/app/root/hooks` |
| `params` | empty | `--si-session /tmp/carplay-manager-session.sock` |
| `stopTimeout` | 3000 | 8000 |
| `restartDelay` | 2000 | 3000 |
| `cleanupScript` | `/etc/scripts/carplay_cleanup.sh` | empty |

The inherited `IPL_CONFIG_DIR_DIO_MANAGER` selects the unchanged native service
configuration used by the manager; it does not launch `dio_manager`.

SI owns the manager PID, init/setup, watchdog and teardown. Transport and
bootstrap arrive on the authenticated session channel; there is no startup
shell wrapper, maneuver monitor, DIO fallback or hook preload. The SI hook
embeds the complete reviewed bytes at build time and selects managed USB/WLAN
policy only when the installed file matches them exactly; nothing generates
configuration at runtime.

`unified-manager.profile` marks the bundle as this profile. Restore returns
the factory configuration from the copy install keeps on the unit. Firmware
`startup.sh` and the installed `framework.json` stay unchanged. Video
supervision runs separately under servicemgr. Local tests cover the full-file
match and the manager lifecycle; QNX/COMM/phone sessions are validated
manually on the head unit.
