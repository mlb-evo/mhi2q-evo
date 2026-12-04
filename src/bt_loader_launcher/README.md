# bt_loader_launcher

`bt_loader_launcher.c` builds the standalone executable
`build/wireless-receiver/bt_loader_launcher` through
`bash scripts/build_bt_wireless_support.sh` (run from the repository root).

When the hook library is installed, the launcher creates a session token, sets
the preload library and executes the original `btstack` with the same PID and
arguments. Without the library it runs `btstack` in the stock environment.
The preload library sources live in
[`../hook_btstack/`](../hook_btstack/README.md).

The launcher is an executable, not a `.so`. Launcher v4 has no arm file: the
installer commits it after the hook library, and restore returns the stock
`btstack` first. It passes a fresh 32-hex-character `BT_LOADER_TOKEN` on each
launch, read without blocking from `/dev/urandom`, or from clock and PID when the
random service is not up yet. The hook and `carplay_manager` use it only within
that boot (bootstrap record and authorization gate); earlier builds used the
constant, world-readable install token. It activates the hook on each btstack
launch until restore, creates no persistent state and ignores markers left by
v2 and v3. It preserves PID, argv and previous preload state.
Existing launcher/hook/worker logs in `/tmp` rotate to `.previous` before launch;
non-regular paths and symlinks are refused with stock fallback. Runtime arming
never writes to firmware partitions. Repeated phone connections within one
btstack lifetime remain subject to the worker's existing bounded session logic.
Host coverage
is in `tests/btstack_deploy_test.py`, also run by
`scripts/test_wireless_bridge.sh`.
