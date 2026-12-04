# bt_loader_launcher

`bt_loader_launcher.c` builds the standalone executable
`build/wireless-receiver/bt_loader_launcher` through
`bash scripts/build_bt_wireless_support.sh` (run from the repository root).

The launcher reads the installed arm token, sets the selected preload
library and executes the original `btstack` with the same PID and arguments.
It falls back to the stock environment when it cannot arm the experiment.
The preload library sources live in
[`../hook_btstack/`](../hook_btstack/README.md).

The launcher is an executable, not a `.so`. It reads its arm token from
`/mnt/app/root/hooks/bt_loader_probe.arm` without modifying the read-only file.
Launcher v3 activates the hook on each stock btstack launch until explicit
restore removes the launcher/arm. It creates no persistent consumed marker and
ignores markers left by v2. It preserves PID, argv and previous preload state.
Existing launcher/hook/worker logs in `/tmp` rotate to `.previous` before launch;
non-regular paths and symlinks are refused with stock fallback. Runtime arming
never writes to firmware partitions. Repeated phone connections within one
btstack lifetime remain subject to the worker's existing bounded session logic.
Host coverage
is in `tests/btstack_deploy_test.py`, also run by
`scripts/test_wireless_bridge.sh`.
