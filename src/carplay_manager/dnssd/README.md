# Shared DNS-SD platform runtime

Used by wired and wireless CarPlay adapters. This is a platform source library,
compiled into the existing executable. It is separate from `../airplay` and has no
new deployed binary, firmware configuration or global runtime instance.

`abi.h` declares the stock P5092 DNS-SD API. `runtime.*` implements:

- bounded DNS TXT encoding and dynamic API loading;
- private descriptor/CLOEXEC setup, connection and reference cleanup;
- address registration followed by service registration, shared callbacks and
  error state, selected or nonblocking polled event processing;
- daemon socket preflight, borrowed/owned daemon distinction and owned-child
  spawn, TERM/KILL escalation and reap.

Each adapter owns its own zero-initialized `cp_dnssd_client` and
`cp_dnssd_daemon`. There is no shared mutable singleton. The caller selects
interface, address family, record type, names, TXT values and service port.
Authorization, retry/deadline policy and media/session state stay with callers.
The module depends only on platform APIs and `common/async_log.h`; it knows no
CarPlay capability profile, receiver, USB interface, COMM or AirPlay protocol.

Callbacks execute only through the owner's event loop. A successful address
callback permits service registration; `published` means a successful service
callback, not phone discovery. Disconnect deallocates both references before
clearing callback state; unload then closes the library. Errors remain visible
until the caller decides to retry. Undefined output references on API errors
are never retained. All fcntl setters accept any nonnegative success value.

Daemon startup prepares its real runtime directory through native libc `mkdir`,
then validates it with `lstat` and applies the stock writable mode for privilege
drop. This preserves the wireless behavior before extraction into this module.
No shell `mkdir`, preparation script or firmware remount is used. An available daemon/live pid is borrowed and never signalled. An owned
foreground child remains in its parent's process group. QNX uses native spawn
with an explicit three-entry descriptor map (closed stdin/stdout are supported),
signal defaults and an empty signal mask. Darwin uses close-on-exec-by-default
spawn and explicitly inherits only open standard descriptors. This avoids
forking the multithreaded runtime and descriptor-enumeration races on these
platforms. No private fd is intentionally inherited, including fds lacking
CLOEXEC. Other POSIX hosts have a descriptor-close enumeration fallback.

`daemon_stop/reap` supports wired's asynchronous worker cleanup. Wireless's
existing synchronous close uses the bounded `daemon_finish` bridge; its adapter
supplies the grace period. Signal failures are logged, and pending cleanup is
reported rather than waiting indefinitely. The module never signals a pid from
a borrowed pidfile; only an unreaped child returned by its own spawn is owned.

Run `scripts/test_wireless_mdns.sh` for independent literal TXT/bounds checks and
wireless profile, callback, retry and daemon ownership fixtures. Run
`scripts/test_wired_sap_session.sh` for actual IPv6 discovery/control, descriptor
success shims and real owned-daemon TERM/KILL/reap tests, including QNX-map
adaptation and closed standard descriptors. `scripts/test_wireless_carplay_control.sh`
checks normal and positive-fcntl native discovery/connect-back paths.
`scripts/test_airplay.sh` derives dependency boundaries from compiler output.
These are local tests; no HU connection or on-unit validation is implied.

## Local verification (2026-10-28)

Wired SAP/control/IPv6/interface/DNS-SD, native-map and closed-stdio real-process
fixtures, normal/positive-fcntl CarPlayControl, wireless publication/daemon and
actual receiver core with a simulated iPhone pass. The unified runtime suite,
independent QNX wired archive/link and three compiler-derived boundary checks
pass. Deployment/recovery/full-bundle fixtures: 43 tests pass with fake transport.

The full ten-stage rebuild and final sixteen-artifact package checks pass,
including current BT helpers, exclusion of a standalone receiver image and Java
JAR. All 209 manager source hashes include the new common implementation and
headers; packaged manager bytes match the current build and contain the shared
runtime and preserved wireless readiness guard. The generated local report is
`build/dnssd-build-verification.json`. No on-unit validation was performed.
