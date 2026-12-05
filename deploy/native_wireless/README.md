# Single native wireless SI profile

The only new installation profile is `single-profile` (`native-si-app-image-base-v1`,
a historical identifier). `install_native_wireless.sh` handles install and
complete factory-state restore. All video/startup dependencies are packaged
together. The bundle carries no factory files, only their checksums: before a
factory file is replaced for the first time, install keeps a verified copy at
`TARGET.original` on the unit (for example
`/mnt/system/etc/pf.conf.original`). An existing copy is never replaced; a copy
is made only from the unchanged factory file. Rollback and restore copy the
factory files back from these copies, and a successful restore removes them.
If a copy is missing and the file is no longer the factory one, install and
restore stop before any change; restore that file from the firmware first
([manual factory restore](../../docs/installation.md#manual-factory-restore)).

Restore returns the factory P5092 state: stock `smartphone_integrator`,
`btstack`, `smartphone_integrator.json`, `dsistartup.json` and the stock PF
profiles from [`factory/`](factory/README.md), and the absence of every other
target, including `carplay_hook.jar`. Stock PF does not allow SSH on ppp, wlan
or dbg, so after a restore and reboot the unit is no longer reachable by SSH on
those interfaces. Installation keeps SSH: its PF profiles extend the luka-dev
policy.

Install accepts only the factory state, its own payload or the verified
previous build recorded in `NAME.previous.cksum`. A unit still on the luka-dev
`app.img` is rejected before any change. The profile lists only the files it
installs; it does not touch files outside that list, including luka-dev files
earlier builds left. No preinstalled auto-video or old HU staging is required. Only the human user executes the installer/transport.

Source lists and installed destinations are owned by `scripts/single_profile_bundle.py`.
`profile-targets.txt` is generated locally and is the only list of targets in
the bundle. Each `profile-targets.txt` row is
`name|destination|mode|factory`: `factory` is the factory file's `cksum`
output (`CRC SIZE`, from the firmware images via
`scripts/native_wireless_recovery.py`) or `absent` (restore removes the
target). The file is covered
by its checksum, and the installer stops before any change when the bundle
contradicts it. There are no `NAME.retired` or `NAME.absent` marker files and
no separate `.tsv` listings. Contracts of earlier builds, with their marker
files, are read only by `scripts/single_profile_history.py` for updates and
recovery of installed builds; the build never uses them. The firmware JSON files are complete reviewed source files under deploy;
none are assembled or edited in fragments on MMI. Framework and firmware startup
are unchanged. PF originals come only from the common reviewed repository copies.

The transaction validates all payloads and factory copies, checks the unchanged framework
and quiescent native owner, takes common video/BT/manager locks, stages complete
files and PF syntax-checks them, rechecks the targets, then commits and verifies
each target. There are no enable files: the launchers start the hooks whenever
they are installed. Install therefore commits the entry points (SI and btstack
launchers, `carplay_hook.jar`, `smartphone_integrator.json`, `dsistartup.json`)
after every other target, and restore and rollback return them to the factory state
first, so a partial set never runs. The enable files of earlier builds are
removed before the commit, which also stops earlier launchers from loading a
mixed set during an update. Failure restores the complete factory
files (from the copies on the unit) and absence. An incomplete rollback retains locks for explicit same-bundle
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

Frozen older bundles keep their own contract. An update records a target the
previous build lacked or removed as `absent` in its `NAME.previous.cksum`.

The bundle carries only `framework.json.stock.cksum`, not the stock framework
file. Build manifests and ARM proofs stay in `build/`; `bundle-manifest.json`
records their SHA-256 under `build_proofs`.
