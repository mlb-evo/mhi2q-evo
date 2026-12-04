# Complete deployment configuration sources

The video startup replacement is `dsistartup.json`, with its full captured
`dsistartup.json.original` and review diff alongside. It invokes the project
supervisor through normal-startup `system-call`. The single native wireless SI builder
copies this replacement byte for byte; `--config-dir` supplies the target snapshot
for compatibility validation and input checksums. Unrelated edits require review.

`servicemgr/` contains the single installed project supervisor script and `startup.json`,
the expected command for host validation. Retired direct-registration and marker
probe deployment directories were removed. The completed probe's firmware
findings live in the research record.

`framework.json.original` and `servicemgr_restart.json.original` retain historical
captured backups. These configurations are no longer replacement payloads or
installation dependencies. Existing direct-registration entries remain inactive
because dsistartup no longer invokes their `procstart` command.

The user performs all head-unit connections. Installers replace whole files;
configuration is never generated or edited in fragments on the HU. Firmware
`startup.sh` remains unchanged. Generated package copies belong under `build/`.
Detached supervisor/service startup still requires hardware validation.
