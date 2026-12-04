# Build, test and deployment entry points

The only installation target is `build/p5092-native-wireless`, using native SI
with the SI-owned unified carplay_manager. See the
[native-SI install/restore](../docs/installation.md).

The user runs `deploy.sh install`, `deploy.sh collect --session PATH`, or
`deploy.sh restore --session PATH`. The agent never runs HU transport.
Old Java-only, auto-video, manual-video, capture and shadow-receiver deployment
choices are retired. New-profile restore returns the factory state (stock PF: no
SSH). Old retained sessions keep their original full-file recovery contract.

`build_native_wireless.py` is the full rebuild entry point.

`build_java.sh`, `build_renderers.sh`, `build_airplay_video.sh`,
`build_carplay_manager.sh`, `build_si_hook.sh`, and the wireless/audio/helper
builders are components of the one target. The DIO hook build is retired; its saved image original is recovery-only.
Host builders and `test_*.sh` run
regressions locally. Protocol, media, input, Java, QNX and lifecycle tests remain
relevant even when their historical filenames mention an old probe.

`package_carplay_manager_install.py` supplies baseline validation used by the
unified package. Standalone auto-video packaging/installation and its installer-only tests are
removed. Frozen old sessions contain their own complete recovery installers.
`wireless_receiver_probe.py`, `btstack_deploy.py`, and `hu_remote.py` remain only
where imported or required to recover retained old installations. Local session
bundles must not be deleted before stock recovery is verified.

New installs always upload full recovery bytes. Compact upload projections and
their cross-session recovery maps are removed. No installed staging directory
from another experiment is an installation dependency.

`native_wireless_recovery.py` supplies pinned factory originals and the accepted
luka-dev `app.img` state to the full native rebuild and final package. It has no
transport or standalone reset/cleanup entry point. Complete factory configs live
under `deploy/native_wireless/factory/`, the luka-dev configs under
`deploy/native_wireless/luka-base/` and `deploy/wireless/firewall/*.original`.
The completed one-time reset sources/captures are archived locally; retained
frozen deployment sessions still contain their own complete restore payloads.
