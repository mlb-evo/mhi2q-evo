# Repository Guidelines

## Manual Head-Unit Workflow

- The agent must never connect to `mmi` or the head unit, including read-only SSH, SCP, diagnostics, or probes. The user performs all head-unit connections manually. Work from local code, saved firmware, and user-provided captures.
- Prepare complete replacement files locally. Never patch file fragments on the head unit with scripts or remote commands.
- This applies to every file, including all firmware JSON/configuration files: retain full local copies of both the captured original and the proposed replacement for review. Installation replaces each file in full; do not generate or modify its contents at runtime on the head unit.
- Keep reviewable replacement configuration sources and their full originals under `deploy/` so they can be versioned in Git. `build/` is only for generated artifacts and packaged copies.
- M.I.B. SD path (user-approved 2026-12-04): the same verified bundle is also packaged for an M.I.B. SD card (`scripts/package_mib.py`, sources in `deploy/mib/`). The user copies it to the card and runs it from GEM; the installer runs from the card, replaces complete files and writes `readback.report`. The GEM menu (`mhi2q_evo.esd` and its scripts) is an ordinary profile target, absent in the factory state. SSH `deploy.sh` remains supported. An SD update accepts only whole checksum sets of earlier builds embedded at build time.
- PF profiles use the single reviewed `deploy/wireless/firewall/pf*.conf` copies; the build checks that each carries exactly the WCP block generated from the port definitions (`scripts/wireless_firewall.py`). The repository keeps no PF originals; restore uses the factory copies install keeps on the unit. Do not download installed PF policies or create per-session PF captures. Replace complete files from the repository. Retain installer locking, stage verification and the installer's on-unit check of each installed target.
- Do not modify the installed stock `framework.json`. SI/DSICarplay providers must use the unchanged stock COMM configuration; do not package a replacement for the installed framework file.
- User-approved exception (2026-10-07): the existing `WIRELESS_BT_HANDOFF=1` component may retain `deploy/wireless/handoff/framework.json`, the complete reviewed private copy with the `wireless_handoff` COMM agent and its reply worker priority. The stock framework is not kept in the repository: `scripts/stock_framework.py` pins its size, CRC-32 and checksums (user decision 2026-12-05). The BT hook may embed and materialize the complete reviewed bytes as the read-only `/tmp/wcp-bt-framework-PID.json` file; only `bluetooth_handoff_helper` may select this copy through its process-local `IPL_CONFIG_FILE_FRAMEWORK`. Do not edit or generate configuration fields at runtime, install this copy over the stock framework, or apply its override to SI/DSICarplay or other firmware processes. This exception preserves the current handoff implementation; it does not authorize further framework changes.
- Do not modify firmware `startup.sh` or the firmware boot chain. Resolve project startup problems through project-owned components without changing this boot script.

## Project Structure & Module Organization

This repository integrates CarPlay with Audi MHI2Q firmware and the instrument cluster.

- `src/carplay_manager/telephony/`: VC telephone lists and call-control encoders; DIO hook is retired. `src/hook_btstack/`: wireless `btstack` library `libbt_wireless.so` (installed as `libbt_loader_probe.so`); intermediate standalone BT probes are retired. Hook folders use `hook_PROCESS_NAME` for the host process receiving the hook; keep shared variant sources together and list all artifacts in the component README.
- `src/bt_loader_launcher/`: standalone preload launcher; `java_patch/`: supported Java patch sources.
- `src/carplay_manager/cluster/`: shared CPHB channel and navigation/phone publication coordinator; `src/carplay_manager/route_guidance/`: independent iAP2 navigation publisher for the Java RGI/BAP bridge; `src/maneuver_render/`: GLES cluster maneuver renderer (upstream luka-dev port, launched by `carplay_video_service`). `src/common/`: shared source libraries (`airplay/`, `crypto/`, `iap2/`, `mfi/`, `wireless_audio/`), geometry, video configuration, QNX Screen code and file/identity helpers. See `src/common/README.md` for ownership.
- `src/carplay_video_decoder/`, `src/carplay_video_service/`, `src/dmdt_capture/`: standalone decoder, automatic video service and textual DisplayManager capture programs. Each has a README. Shared intent/IPC contracts live in `src/common/carplay_video/`; wireless video processing is private to `src/carplay_video_service/wireless_video/`; initialization artwork belongs to `src/carplay_video_service/resources/`.
- `scripts/`: build, test, and deployment entry points; `deploy/unified_manager/`: the single SI configuration (factory file with the reviewed CarPlay child).
- `src/carplay_manager/airplay/`: transport-independent AirPlay source library (HTTP/RTSP, plist, control records, clocks/timing format and pairing). Keep receiver state, sockets and firmware providers out of this library. Cross-process stream IDs remain in `src/common/airplay/stream.h`.
- `src/carplay_manager/`: USB and WLAN adapters live in `usb/` and `wlan/`. Native DSI and source shared within the manager live alongside them. Keep cross-process contracts and libraries used by multiple components in `src/common/`. Research executable adapters belong in `tools/`, host fixtures in `tests/`.
- `src/mfi_auth_helper/`, `src/mfi_sap_helper/`, `src/identity_source_capture/`, `src/wireless_net_observer/`: standalone native programs, with a README in each directory. `third_party/`: vendored dependencies.
- `tools/`: host patching/research tools; `tools/firmware/`: saved-firmware inspectors, emulators and shared firmware readers; `tools/wireless/`: Python control model and replay driver. Reserve `services/` for independent external server applications.
- `tests/`: C, Java, and Python regression tests and Java stubs.
- `docs/`: architecture, installation and confirmed platform constraints (start at `docs/README.md`); `assets/`: visual references; `build/`: generated deployable artifacts.

## Build, Test, and Development Commands

- User preference (2026-10-12): every request to build means a full rebuild of all project components and the single complete native wireless SI deployment bundle (SI-owned unified manager). Use `python3 scripts/build_native_wireless.py`; standalone receiver, Java-only, auto-video, shadow-BT and USB-only installation variants are retired. Rebuild Java, native hooks/launchers, receiver and embedded helpers, audio, video and renderers; regenerate the final `build/p5092-native-wireless` package. Verify manifest hashes and that the packaged manager contains the freshly built wireless core and the BT hook embeds freshly built helpers, with no standalone receiver image in unified BT, and the packaged Java JAR matches the current build. Report completion only after the actual installation package passes these checks; explicitly report any blocked component.

Run from the repository root unless specified:

- `./scripts/build_java.sh [stock.jar]`: build the Java patch; an explicit firmware JAR must include OSGi classes.
- `./scripts/build_renderers.sh`: build the maneuver renderer.
- `./scripts/build_airplay_video.sh`: build the decoder, automatic service, and capture utility.

Build scripts require Docker; native builds use `qnx65-armv7-toolchain`, while Java uses Temurin 8 and firmware dependencies described in `README.md`.


## Coding Style & Naming Conventions

- User preference (2026-10-29): before introducing any new option, configuration
  switch, compile-time flag or selectable mode, ask the user first. Prefer one
  explicit implementation for the sole supported deployment profile; do not add
  feature flags to preserve retired variants or as a shortcut around tests.

For diagnostic logging, always use `cp_log_printf` or `cp_log_puts` from `src/common/async_log.h`. Do not use direct stdio or `write` calls for diagnostic output. Initialize the process logger before workers/callbacks start and drain it on shutdown, including before `_exit`. Non-log protocol/data output remains separate.

After C/C++ edits, run the Docker Compose formatter on the affected code using the root `.clang-format`. Build the image once with `docker compose build clang-format`; format selected files with `docker compose run --rm --user "$(id -u):$(id -g)" clang-format -i -style=file path/to/file.c`. Use `--dry-run --Werror` instead of `-i` to check formatting. The image supplies clang-format 16; no host installation is required.

Follow the root `.clang-format` for first-party C/C++ source and headers. Format changed code with `clang-format -style=file`; use `clang-format -i -style=file path/to/file.c` when formatting an entire file intentionally. Keep formatting scoped to the task and do not reformat vendored code under `third_party/` or generated files. For Java and Python, match surrounding code with four-space indentation; use tabs for Makefile recipes. Use snake_case for C/Python names and PascalCase classes with camelCase Java methods. Preserve C99/QNX compatibility and Java 1.4 source/target compatibility.

Never hardcode protocol values in implementation logic. Define message IDs, field/TLV tags, flags and masks, wire states, opcodes, format identifiers, header sizes and protocol limits as named constants or enums in the owning protocol header (C) or constants module/class (Python/Java). Reuse existing definitions across encoders, decoders and callers; derive composite sizes from their constituent constants. Keep separate namespaces for fields with different meanings even when their numeric values coincide. During fixes, check touched protocol paths for remaining magic numbers and use or add the appropriate definitions. Keep mirrored language definitions consistent and verify wire compatibility with independent literal test vectors. Distinguish protocol requirements from internal policy such as timeouts and retry limits; name those separately with units. Do not invent protocol semantics for values whose meaning is unconfirmed; document the evidence and uncertainty.

## Testing Guidelines

- User decision (2026-12-05): native-SI install/restore is self-contained and restore returns the factory P5092 state: stock `smartphone_integrator`, `btstack`, `smartphone_integrator.json`, `dsistartup.json` and stock PF (no SSH), and absence of every other target, including `carplay_hook.jar` and the whole luka-dev chain. User decision (2026-12-05): the bundle carries no factory files and nothing is downloaded from the unit; `profile-targets.txt` holds each factory file's cksum from `FACTORY_CKSUMS` (taken from the firmware images). User decision (2026-12-05): the repository keeps no factory files either; reviewed configurations are checked for their own change only. Install keeps a verified `TARGET.original` copy on the unit before the first replacement, only from the unchanged factory file and never over an existing copy; rollback and restore use these copies, and restore removes them. A missing copy of a replaced file stops install/restore before any change; the manual factory restore from the firmware is a separate instruction in `docs/installation.md`. Install accepts only the factory state, its own payload or a verified previous build of this profile; a unit still on the luka-dev `app.img` is rejected (user decision 2026-12-05, no luka-dev baseline). The profile contract lists only files the current bundle installs (user decision 2026-12-05): build scripts carry nothing for files earlier builds or luka-dev left; the user removes such files once with a separate manual command. Contracts of earlier builds live only in `scripts/single_profile_history.py` for updates/recovery of installed builds. Preserve local full snapshots and old frozen session recovery until verified.

Run relevant regression suites: `./scripts/test_airplay_alt.sh` (macOS, sanitizer-enabled C and Python checks), `./scripts/test_map_probe_java.sh`, and `./scripts/test_voice_button.sh [stock.jar]`. Deployment checks run with `python3 tests/deploy_test.py`.

Follow existing `*_test.c`, `*Test.java`, and Python test filenames. No coverage threshold is defined. Distinguish host verification from on-unit validation.

## Commit & Pull Request Guidelines

- User preference (2026-11-04): always write GitHub issue titles and bodies in English, regardless of the language used in chat.

- User preference (2026-10-13): commit completed, verified changes after each work increment; do not leave accumulated task changes uncommitted until a separate reminder.

Recent commits use short prefixed subjects such as `feat:` and `doc:`. Describe the behavior changed, affected firmware, validation commands/results, and remaining hardware checks in PRs. Link relevant issues and include screenshots for visual changes.

## Firmware & Local Data

Confirmed QNX 6.5 contract, already encountered on P5092: `fcntl()` setter
commands such as `F_SETFL` and `F_SETFD` may return a positive value on success.
Treat only a negative result as failure: use `fcntl(...) < 0`, never Boolean
truthiness or `!= 0`. This applies to regular files, sockets, pipes, logger
initialization, provider locks and helper/worker descriptors. Getter commands
retain their command-specific return meaning. When touching descriptor setup,
check the complete path and cover positive setter success with a regression
shim that performs the real operation before returning a positive value.
Summary: `docs/platform-constraints.md`.

Saved P5092 captures show ordinary project PID/lock files in `/tmp` reporting
`st_nlink == 2`; do not assume `st_nlink == 1` as a universal QNX boot-file
invariant. A link count alone does not establish the number of physical aliases.
Scope compatibility to the known boot-file profile and retain regular-file,
effective-owner, mode and opened-object identity checks. Keep ordinary host
hard-link rejection. Summary: `docs/platform-constraints.md`.

Confirmed on P5092: `/tmp` rejects `rename()` with EXDEV (errno 18), including source and destination in the same directory. Do not rely on temporary-file rename under `/tmp`. This evidence is specific to `/tmp`. User instruction (2026-10-12): cover art uses the existing `/var/app/icab/tmp` directory and the old hook scheme: checked inactive PNG slot, relative temporary symlink, rename over `coverart.png`, then retire the old slot. Do not create a `/37` subdirectory. ICAB symlink/rename behavior remains subject to manual HU validation. Summary: `docs/platform-constraints.md`; artwork details in `src/carplay_manager/coverart/README.md`.

Confirmed on the MHI2Q/P5092 HU (2026-09-27): shell `printf` is unavailable (`sh: printf: cannot execute - No such file or directory`). Never invoke or require `printf` in HU shell scripts, SSH command strings, preflight, collection or recovery commands. For fixed textual delimiters use `echo; echo FIXED_MARKER`; do not rely on `echo -e` or arbitrary escape handling. This is a shell utility constraint, not a restriction on native C libc `printf`/`fprintf`/`snprintf` or host/macOS/Docker commands. Test remote command generation with shell printf unavailable. Do not ask the user to rediscover this constraint.

Confirmed utility constraints on the tested MHI2Q/P5092 HU (recorded 2026-09-26): `dirname`, `cksum`, and `cmp` are unavailable. Do not require or invoke these commands on the HU, including in preflight checks, installers, restore paths, and diagnostic scripts. Use shell parameter expansion for parent paths and host-side hashes/byte comparisons after reading files back over SSH. Keep installer locking and verification before and after replacement; host comparisons do not protect against arbitrary concurrent writers. These restrictions apply to the HU, not macOS/Docker. Treat them as established facts rather than asking the user to rediscover them on another visit. Summary: `docs/platform-constraints.md`.

MHI2Q does not support `mkdir` (returns `Function not implemented`). Never use it in scripts or command sequences executed on the head unit. Use existing directories and exclusive noclobber files (`set -C; : > "$lock"`) for shell locks, with `rm -f` cleanup. Distinguish an existing lock from failure to create one. Host/macOS and Docker build scripts may use `mkdir`.

Mandatory user workflow (2026-10-01): upload an entire deployment bundle directory in ONE recursive SCP invocation. Never loop over files with a separate SCP connection for each file: it is slow and the HU drops the connection. This applies to install and restore. Test that one bundle produces exactly one upload SCP command. Use the app-partition staging location `/mnt/app/root/hooks/` after install-time remount, then run the installer from the uploaded bundle directory. Do not fall back to per-file uploads after a failure. User decision (2026-12-05): there is no host readback of installed files; an install or restore that finishes without an installer error is complete.

Confirmed on the tested MHI2Q/P5092 HU (2026-10-01): the SCP receiver cannot create directories under `/tmp`. `scp -O -r build/p5092-system-call-probe mmi:/tmp/` failed with `scp: /tmp//p5092-system-call-probe: Function not implemented`. Do not stage new bundle directories under `/tmp`, and never invoke HU shell `mkdir`. This is not a reason to split a bundle into separate uploads: use app-partition directory staging instead. Runtime logs/locks remain under `/tmp`. Summary: `docs/platform-constraints.md`.

MHI2Q clears `/tmp` on reboot. Every copy-and-run instruction must include the complete set of binaries, helper scripts and input files required by that mode, plus executable permissions. Never assume files from an earlier test remain in `/tmp`, even for an incremental update. Check all dependencies before pausing services or changing head-unit state.

P5092 boot mount policy (recorded 2026-09-27): firmware `fstab` mounts `/mnt/app` and `/mnt/system` read-only, and `/mnt/persist` read-write. An install-time `mount -uw` must never be assumed to survive reboot. Runtime launchers, hooks and constructors must not require creating, updating, renaming or deleting files under `/mnt/app` or `/mnt/system`, including consuming an arm file. Keep deployable binaries and read-only configuration there; put persistent mutable state and cross-reboot one-shot markers in existing directories under `/mnt/persist`, and boot-local logs/locks in `/tmp`. Do not silently remount firmware partitions from runtime code. Check state-write failures, record the failing operation/errno and skip the experiment safely; For experiments explicitly designed as one-shot, claim state before the experimental action and retain it on failure. The wireless launchers start their hooks on every launch while the hook files are installed, until explicit restore; there are no enable or arm files, and the installer orders the commit instead (entry points last on install, first on restore). Do not add consumed markers to that mode. Test the boot-time read-only case, not only the writable installer environment. Summary: `docs/platform-constraints.md`.

Back up original firmware files before deployment. Keep generated binaries, reconstructed class trees, credentials, and raw unit/phone logs out of commits. User preference (2026-12-04): keep `docs/` minimal and public-facing: `architecture.md`, `installation.md` and `platform-constraints.md`. Add newly confirmed firmware constraints to `platform-constraints.md` and component details to the component README. Do not add per-experiment research notes, run logs or audits to `docs/`; earlier research is kept outside the public repository.
