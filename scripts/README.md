# Build, test and deployment entry points

The only installation target is `build/p5092-native-wireless`, using native SI
with the SI-owned unified carplay_manager. See the
[native-SI install/restore](../docs/installation.md).

The user runs `deploy.sh install`, `deploy.sh collect --session PATH`, or
`deploy.sh restore --session PATH`. The agent never runs HU transport.
Old Java-only, auto-video, manual-video, capture and shadow-receiver deployment
choices are retired. New-profile restore returns the factory state (stock PF: no
SSH). Old retained sessions keep their original full-file recovery contract.

`build_native_wireless.py` is the full rebuild entry point. It also runs
`package_mib.py`, which packages the verified bundle for M.I.B. SD cards
(`deploy/mib/`); `verify_mib_report.py` checks an installer report from the card.

`build_java.sh`, `build_renderers.sh`, `build_airplay_video.sh`,
`build_carplay_manager.sh`, `build_si_hook.sh`, and the wireless/audio/helper
builders are components of the one target.
Host builders and `test_*.sh` run
regressions locally. Protocol, media, input, Java, QNX and lifecycle tests remain
relevant even when their historical filenames mention an old probe.

`package_carplay_manager_install.py` supplies baseline validation used by the
unified package. Standalone auto-video packaging/installation and its installer-only tests are
removed. The BT-only installer (`wireless_receiver_probe.py`,
`btstack_deploy.py`) and restore of its `wireless-receiver.*`/`bt-loader-probe.*`
sessions are retired (user decision 2026-12-05). `hu_remote.py` keeps only the
SSH transport used by `hu_deploy_transport.py` and `collect_wireless_binding.py`.

New installs always upload full recovery bytes. Compact upload projections and
their cross-session recovery maps are removed. No installed staging directory
from another experiment is an installation dependency.

`native_wireless_recovery.py` extracts the pinned stock `smartphone_integrator`
and `btstack` from the firmware `app.img`: the SI and BT hook hosts are
prepared from them. Factory files are not kept in the repository or the
bundle; `FACTORY_CKSUMS` in `single_profile_bundle.py` holds their checksums,
and `stock_framework.py` pins the unchanged stock `framework.json`. It has no
transport or standalone reset/cleanup entry point.
The completed one-time reset sources/captures are archived locally; retained
frozen deployment sessions still contain their own complete restore payloads.
