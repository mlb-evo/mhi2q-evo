# luka-dev app.img state accepted before installation

The units this profile is installed on carry the luka-dev `app.img`. Its files
are accepted at each target before the first installation
(`NAME.luka-base.cksum` in the bundle) and are never restored: restore returns
the factory state from [`../factory/`](../factory/README.md).

`smartphone_integrator.json` is the complete luka-dev configuration (it launches
`carplay_startup.sh`). The PF profiles of that state are
`../../wireless/firewall/*.original`; the application files are extracted from
the saved luka-dev `app.img` by `scripts/native_wireless_recovery.py`.
`dsistartup.json` of that image equals the factory file.

The `.original` siblings retain full earlier captured project configurations for
review only. See `source-provenance.json`.
