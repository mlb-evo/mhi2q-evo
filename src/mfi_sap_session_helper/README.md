# mfi_sap_session_helper

Offline preparation for wired P5092 AirPlay. This isolated program retains one
stock MFi SAP context across `/auth-setup` Exchange and the later `SETUP et=16`
ekey decryption. The QNX development manager now embeds the same entry as its
separate `--session-worker` mode; its USB worker supplies fd3 via MSS1. No new
installed helper file is required. The previously installed USB-only binary
does not contain this integration. The standalone helper remains a development
artifact with the same backend/protocol and entry implementation.

The backend checks the existing pinned `/eso/lib/libairplay.so` fingerprint,
loads Create/Exchange/Decrypt/Delete and retains the exact SAP object. The
Decrypt ABI and state guards are checked against saved ARM code. No private key
is exported; only the auth response and decrypted media master key cross the
private Unix socket. The existing one-shot wireless `mfi_sap_helper` remains a
separate program and IPC profile.

The program accepts only `--session-worker`; its owner supplies a duplex socket
on fd3 and diagnostics on stderr. It closes extra descriptors, marks fd3 CLOEXEC,
installs TERM/INT cleanup, ignores SIGPIPE and restores/unblocks its own alarm
signal. Native operations have the existing 35-second alarm. Idle SAP persists
until CLOSE, EOF or cancellation. Cooperative teardown calls Delete exactly once;
forced kill cannot guarantee that the native destructor ran.

Private MSS1 IPC is defined in `src/common/mfi/mfi_sap_session_protocol.h`:
24-byte big-endian header with version, operation, status, request ID, epoch and
length. Serial EXCHANGE/DECRYPT/CLOSE requests bind to one nonzero epoch and
strictly increasing request IDs. This profile accepts the captured 33-byte
prefix-1 auth request, bounded 40..8192-byte response and 16-byte ekey. These
are current project/profile bounds, not claims about every iPhone variant.

Build: `sh scripts/build_wired_sap_session.sh`. Generated helper, client/protocol
objects, wired security/screen archive, link probe and source/hash manifest are under
`build/wired-sap-session/`; this is a development output, not an install bundle
or full project rebuild. No HU commands are needed for this preparation.

Tests: `sh scripts/test_wired_sap_session.sh` runs sanitizer-enabled actual
helper/client processes with a synthetic backend, literal IPC vectors and a
real-process adapter for the QNX fd map. It checks context retention, replay,
invalid metadata, EOF, cancellation, forced reap, positive fcntl success,
blocked inherited signals, stale epoch and key wiping. It does not exercise
stock Exchange/Decrypt or Apple trust on the HU.
