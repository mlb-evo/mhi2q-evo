# Complete deployment configuration sources

Each configuration the bundle installs is kept here as one complete reviewed
file: the factory file with the change below. Factory files are not kept in
the repository; the build checks the reviewed change and the contract holds
the factory checksums.

| File | Reviewed change against the factory file |
| --- | --- |
| [`unified_manager/smartphone_integrator.json`](unified_manager/README.md) | CarPlay child launches `carplay_manager` |
| [`servicemgr/dsistartup.json`](servicemgr/README.md) | one `on_startup_normal` command starts the video supervisor |
| [`wireless/firewall/pf*.conf`](wireless/firewall/) | wireless allowances on top of the luka-dev policy |

`framework.json` and `startup.sh` stay unchanged. The only framework copy is
the private Bluetooth handoff file in `wireless/handoff/`; the stock file is
pinned by size and checksums in `scripts/stock_framework.py`.

The user performs all head-unit connections. Installers replace whole files;
configuration is never generated or edited in fragments on the HU. Generated
package copies belong under `build/`.
