# Complete deployment configuration sources

Each configuration the bundle installs is kept here as one complete reviewed
file. The build checks it against the factory file in
[`native_wireless/factory/`](native_wireless/factory/README.md) and rejects any
difference other than the reviewed change:

| File | Reviewed change against the factory file |
| --- | --- |
| [`unified_manager/smartphone_integrator.json`](unified_manager/README.md) | CarPlay child launches `carplay_manager` |
| [`servicemgr/dsistartup.json`](servicemgr/README.md) | one `on_startup_normal` command starts the video supervisor |
| [`wireless/firewall/pf*.conf`](wireless/firewall/) | wireless allowances on top of the luka-dev policy |

`framework.json` and `startup.sh` stay unchanged; the only framework copy is
the private Bluetooth handoff file in `wireless/handoff/`.

The user performs all head-unit connections. Installers replace whole files;
configuration is never generated or edited in fragments on the HU. Generated
package copies belong under `build/`.
