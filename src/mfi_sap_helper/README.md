# mfi_sap_helper

Provides the stock MFi response needed by the wireless receiver when an iPhone
sends AirPlay `/auth-setup`. The receiver passes the request to this executable,
then returns its result as the HTTP response. This is part of the runtime
connection path, not a standalone diagnostic.

The helper loads the validated P5092 `/eso/lib/libairplay.so` and calls
`APSMFiSAP_Create`, `APSMFiSAP_Exchange` and `APSMFiSAP_Delete` for one exchange.
It runs in a child process with a deadline, keeping the stock-library call out
of the receiver process. The adapter in
[`mfi_sap_child.c`](../carplay_manager/wlan/mfi_sap_child.c) checks the child's exit and
binary `SAP1` response. It now starts/polls/cancels a nonblocking job; the
receiver event loop continues SI heartbeat and cancellation while the phone
waits. Success requires both EOF and successful child exit, with a validated
frame. Cancellation kills the child and reaps with WNOHANG on later ticks; no
blocking wait remains in the adapter. A successful response alone does not prove that the
phone accepted authentication.

The receiver permits this exchange after pair verification and before session
SETUP, once per receiver session. Certificate retrieval and iAP2 challenge
signing belong to [mfi_auth_helper](../mfi_auth_helper/README.md), a separate
helper with a different API and response format.

## Build and use

Run `bash scripts/build_wireless_receiver.sh` from the repository root.
It cross-compiles `build/wireless-receiver/mfi_sap_helper`, the receiver and
network observer using Docker/QNX. `scripts/build_wireless_bundle.sh` embeds
the helper into the Bluetooth library, whose runtime writes it to `/tmp` and
passes its path to the receiver. No manual helper launch is needed.

The library fingerprint check is shared in
[`mfi_backend.c`](../common/mfi/mfi_backend.c); IPC sizes and magic are defined
in [`mfi_helper_protocol.h`](../common/mfi/mfi_helper_protocol.h).
`tests/wireless_receiver_test.py` exercises `/auth-setup` with a synthetic helper.
Host tests and QNX compilation do not exercise the real MFi library on the HU.


The SAP job has a 38000 ms absolute helper deadline; native startup keeps its
existing 9000 ms budget and cancels SAP if it expires first. The deferred response
belongs to the original SI generation/control epoch, not just an fd number.
Subsequent control requests stay in bounded input buffers until the SAP response
owns the encrypted TX queue. New connections cannot overwrite an unreaped child.
`network_sap` diagnostics record start/spawn duration, complete, failure,
cancellation and reap without request/response bytes.

`sh scripts/test_wireless_sap_job.sh` covers the actual receiver/job with
self-spawned synthetic SAP1 helpers, encrypted control and real CSI1 sockets:
slow result beyond lease, response ordering/partial write, fragmented/invalid
output, EOF without exit, deadline, startup/PREEMPT/IPC cancellation, stale epoch
and reconnect. It is also part of the full receiver host suite.
