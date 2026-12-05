# Single native wireless SI profile

The only new installation profile is `single-profile` (`native-si-app-image-base-v1`,
a historical identifier). `install_native_wireless.sh` handles install and
complete factory-state restore. All video/startup dependencies and full factory
originals or explicit absence markers are packaged together.

Restore returns the factory P5092 state: stock `smartphone_integrator`,
`btstack`, `smartphone_integrator.json`, `dsistartup.json` and the stock PF
profiles from [`factory/`](factory/README.md), and the absence of every other
target, including `carplay_hook.jar`. Stock PF does not allow SSH on ppp, wlan
or dbg, so after a restore and reboot the unit is no longer reachable by SSH on
those interfaces. Installation keeps SSH: its PF profiles extend the luka-dev
policy.

Install accepts only the factory state, its own payload or the verified
previous build recorded in `NAME.previous.cksum`. A unit still on the luka-dev
`app.img` is rejected before any change. The luka-dev files earlier builds left
in place and the profile does not use (`carplay_startup.sh`,
`carplay_processes.sh`, `carplay_cleanup.sh`, `flag_atlas.rgba` and
`libcarplay_hook.so`) have no payload: the bundle carries `NAME.retired`, and
install and restore both remove them. `carplay_hook.jar.bak` from the luka-dev
image is not a target and stays on the unit. No preinstalled auto-video or old HU staging is
required. Only the human user executes the installer/transport.

Source lists and installed destinations are owned by `scripts/single_profile_bundle.py`.
`profile-targets.txt`, `replacement-files.tsv`, and `restore-files.tsv` are generated
locally. The firmware JSON files are complete reviewed source files under deploy;
none are assembled or edited in fragments on MMI. Framework and firmware startup
are unchanged. PF originals come only from the common reviewed repository copies.

The transaction validates all payloads/originals, checks the unchanged framework
and quiescent native owner, takes common video/BT/manager locks, stages complete
files and PF syntax-checks them, rechecks the targets, then commits and verifies
each target. There are no enable files: the launchers start the hooks whenever
they are installed. Install therefore commits the entry points (SI and btstack
launchers, `carplay_hook.jar`, `smartphone_integrator.json`, `dsistartup.json`)
after every other target, and restore and rollback return them to the factory state
first, so a partial set never runs. The enable files of earlier builds
(`si_wireless.enabled`, `bt_loader_probe.arm`, `carplay_video_auto.enabled`)
are removed before the commit, which also stops earlier launchers from loading
a mixed set during an update. Failure restores the complete factory
files and absence. An incomplete rollback retains locks for explicit same-bundle
`restore --resume`. The host freezes and retains the bundle and verifies grouped
readback automatically. Persistent receiver identity is retained on restore.

The grouped readback uses temporary symlinks to the installed targets and small
absence files in the staging directory. The installer prepares these paths
before replacement. Legacy SCP follows the links on the sender and downloads
regular files, which the host checks against the frozen SHA-256 manifest. This
removes the extra installed-payload copy from the app partition, about 14.4 MiB
for the bundle in the 2026-11-29 disk-full capture. A link error stops the
transaction before target replacement.

Ordinary `deploy.sh install` also updates a verified current build directly.
The host verifies the previous retained bundle/install proof and requires the
same targets/framework/identity contract. It adds checksums of the previous
complete payloads to the new frozen bundle; the installer accepts these exact
bytes under the same locks, staging, recheck and rollback transaction. No old
PF originals are fetched and no arbitrary installed bytes are accepted. One
bundle upload and one automatic grouped readback complete the update; only one
normal restart is needed. Successful install or explicit restore supersedes the
previous session while retaining its complete local recovery files. Failed or
ambiguous updates retain recovery ownership and block another update. Failure
after commit still rolls back to the reviewed base, not to the previous build.

Old frozen sessions keep their own installers and original recovery semantics.
On restore, the host clears partial `readback.*` from a matching staging
directory before the bundle upload if all installer locks are absent. It
checks the session token and leaves captures, payloads and originals in place.
See [the single runbook](../../docs/installation.md).

The retired DIO library `libcarplay_hook.so` is never built, installed or
loaded; install and restore remove it. Frozen older bundles keep their own
contract. An update records a target the previous build lacked or removed as
`absent` in its `NAME.previous.cksum`.
