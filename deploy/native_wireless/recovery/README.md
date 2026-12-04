# Native-SI rollback sources

The complete reviewed `smartphone_integrator.json` and `dsistartup.json` files
restore the user-approved app.img base. Their `.original` siblings retain full
earlier captured project configurations for review; they are not the rollback
payload and do not describe the current head unit. See source-provenance.json.

`scripts/native_wireless_recovery.py` extracts the pinned application files from
the saved app.img and combines them with these configurations and the canonical
`deploy/wireless/firewall/*.original` policies. Its generated output is internal
to the sole `build/p5092-native-wireless` installation/restore package; it has no
transport, reset, cleanup or separate installation entry point.

The approved base includes RGI/Java hooks and is not factory stock. The stock
framework and firmware boot scripts remain unchanged. Earlier MMI captures and
retired reset sources are archived locally under `local_logs/base-reset-archive/`;
existing frozen deployment/recovery sessions are retained separately.
