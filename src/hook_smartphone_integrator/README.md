# Native smartphone_integrator hook — P5092

`sh scripts/build_si_hook.sh` builds `build/si-wireless/libsi_wireless.so` and
`si_loader_launcher`. `sh scripts/build_native_wireless_receiver.sh` creates the
separate native-SI receiver profile while preserving the ordinary wireless
bundle. `python3 scripts/package_native_wireless.py` assembles the complete
experimental package. These are local builds; HU validation remains mandatory.

User MMI disconnect of a project WLAN row follows normal cleanup: set
DEACTIVATED, stop/drain an active managed child before replay, revoke its endpoint
and retain the visible row without automatic retry. An explicit later connect
clears user intent and may start a fresh attempt.

**2026-11-09:** the external-receiver ownership path is removed: the CSI1 socket
server (`ipc.c`, `/tmp/carplay-si.sock`), the session planner (`session.c`), the
wireless manager (`manager.c`), the native owner state machine (`native_owner.c`,
`si_p5092_owner_bind`) and the external-WLAN callback-gate mode. No receiver has
spoken CSI1 since the WLAN receiver became a managed `carplay_manager` session.
Wi-Fi and USB both run through the managed SI child (`child_*.c`, `p5092_child.c`)
with BT offers from `bt_bootstrap.c`/`bt_discovery.c`. `native_owner.h` keeps only
the native owner-context offsets and internal report values used by that path;
`si_p5092_owner_context_bind` binds the controller context for it. Before stock
takes native ownership (USB connect, a USB CarPlay row, factory/finalize/update
jobs) the runtime still advances the callback-gate revision.

The constructor checks all executable PT_LOAD bytes of the pinned SI, UTIL and
COMM before transactionally installing 22 ARM entry gateways. It prepares
native ABI bindings before patching, substitutes original RX trampolines in
private APIs, and binds the controller/proxy on the first genuine SI Creator
event. A failed patch rollback terminates before SI main; a fingerprint refusal
leaves native entries untouched. Inherited preload in other processes does not
start workers or open the SI socket.

`runtime.c` wires `records.c`, `callback_gate.c`, the BT bootstrap/discovery and
the managed child session. Native list, fields, FSM and DSI mutations execute
only on SI's event thread, after the complete Creator main/internal/deleting
tail. The queue tracks both pending wake and outstanding event lifetime;
executing an old event can schedule another wake before the old deleting
callback runs. Callback gateways copy scalar arguments, preserve native ABI,
reject stale revisions and queue foreign-thread callbacks for SI.

CarPlay process callbacks constructed after runtime binding receive an immutable
launch identity before native ProcessTNG init/start. The producer copies that
identity into the private SI queue; the deleting destructor retires the source.
Late exits cannot acquire a newer launch identity at the app-ID-only controller
front door, including when the allocator reuses the callback address. Managed
exits always defer to SI; other app IDs retain their stock route. These gateways
do not enable WLAN child launch or relax the external wireless lifecycle guards.
See common SI lifecycle.

`child_lifecycle.c` supplies the separate `SI_CHILD` control core for a future
native backend: read-only admission, transport preparation, common launch,
proxy/init/setup/media phases and stop/cleanup/barrier before replacement. It
uses the actual native callback launch token. The queue carries that token to
the dedicated owned handler for timer/proxy/job events as well as process exit;
untagged lifecycle and native takeover inputs cannot bypass this owner mode.
The current runtime does not select this core. Native context/producer adapters
and the WLAN manager descriptor are still required; today's manager setup
launches a USB worker for NEW and must not be used as WLAN setup. The new core
is compiled by the SI checks/build scripts and verified with synthetic backends
in `tests/si_child_lifecycle_test.c`; those backends do not validate native ABI.

`p5092_child.c` now binds a native backend to the control core during runtime
initialization. It gates the saved launch/ProcessHandling/init-info/service/stop/
free bodies and Running vtable. Admission requires a unique keyed CarPlay info,
empty process/dump references and either idle WLAN or genuinely prepared USB.
It invokes the common launch wrapper and native init-info/service boundaries;
native freeProcess handles deletion, while restart remains behind the core's
barrier. Stop is a request, not proof of exit. Context/PID replacement refuses
kill/free/restore. Restore itself must succeed before the owner mode is released.
Init/setup requires a real nonzero smartphone-app proxy, unchanged across
registration. Later proxy loss/replacement stops the child before accepting a
setup/media report, while preserving the replacement proxy and allowing own
process cleanup. This supplements immutable producer identity; it cannot
distinguish delayed reports on an unchanged/reused proxy address.
The runtime contract remains unavailable: real producer registrations/barrier
and child transport descriptor are not implemented or enabled. Offline native
adapter execution is covered by `emulate_p5092_child_adapter.py`; OS spawn,
COMM calls, Unicode assignment and producer/barrier proofs are mocked explicitly.

`child_timer.c` is a private monotonic timer source with an immutable launch
token and a separate non-reused registration serial. Tagged queue validation
runs on SI at drain, so cancellation/rearming also rejects an already queued
timeout within the same process launch. The producer never mutates native SI.
Stop joins it; its state remains alive until queued validators retire. Host
sanitizer tests execute the real worker and QNX object compilation is checked.
The verified native arm/cancel gateways now redirect only SI_CHILD app0 to
this source, using the real keyed app-info timeouts. Other apps/native/external
paths retain stock timers. Process exit/destruction retires only its captured
timer source; a foreign managed arm/cancel is refused. The worker starts lazily
on the first managed arm, so legacy paths start no timer worker. Native timeout
zero disables startup/stop types2..3; type1 has its original signed/default rule. Dump type4
zero remains immediate. Timer integration alone does not enable SI_CHILD:
reply/job/watchdog sources, AO barrier and transport descriptor are still pending.

`child_reply.c` provides a separate immutable reply/lifecycle receiver for a
launch and native registration. Its typed reply vtable preserves all six RPC
slots plus the existing reserved/destructor positions; lifecycle callbacks use
the actual `LifecycleImpl::notifyListener(this, event)` ABI. All scalar reports
carry captured launch/registration identity through the private queue. Native
proxy loss also invalidates queued positive app-state reports within the same
registration. Borrowed metadata never enters this scalar queue; its owned HMI
payload route remains separate work. Retirement closes submission, without
claiming COMM closure or allowing immediate free/reuse of the object.
Host foreign-thread tests and saved generated reply stub/COMM lifecycle ARM
dispatch into the compiled receiver are checked. Native constructor/closure
integration is still required before this receiver grants runtime admission.

`canonical_identity.c` changes only SI-scoped CarPlay identity. USB classification
uses the stock USB/Apple VID check plus blacklist and coding queries. Both
transports hash the same exact serial bytes without VID/PID; other device
identity remains stock. Native strings use owned native temporaries, verified
byte counts and native deep-copy/destruction. The wireless payload's exact-byte
count-copy encoding is 3; digest text uses ASCII encoding 2.

Verification: sanitizer suite `scripts/test_si_wireless.sh`; QNX builds and
saved-firmware ARM oracles under `tools/firmware/emulate_p5092_*`. The runtime
oracle executes the compiled O0 and O2 constructor, patched entries, Creator
tail, SI-only callback routing and the managed child path; OS/string/digest/
persisted operations are explicit mocks. Separate component oracles exercise real native Unicode/MD5,
persisted resolver and vector copy/recycle code. None certifies the HU loader,
cache synchronization or interoperability with every phone.

See research and
manual HU plan.
No firmware startup.sh, boot chain or global framework JSON is changed.


Prepared SI host update after the captured EACCES: installation now includes the
full `smartphone_integrator.hook-host` at `/mnt/app/root/hooks/`. Only ELF program
header byte 0xac changes from 5 to 7, adding PF_W to the existing RX PT_LOAD;
all instructions, sections and virtual addresses are identical to pinned stock.
The full stock file remains separately at `smartphone_integrator.stock`.
With enable present, launcher execs the prepared copy with hook; without enable,
or if prepared copy is unavailable, it execs unchanged stock without adding hook.
Hook verifies the exact prepared image and restores executable SI pages to RX
before gateways/native main. Writable windows are scoped to entry patching;
cache/protection errors remain checked. Loader/mprotect behavior with PF_W is
an unverified HU hypothesis, not proof that integration is working. Restore the
previous retained session before installation. Neither startup.sh nor the boot
chain is changed. Check prepared-host launch, RX setup, gateway installation,
native bind and then phone activation; capture failures before another reboot.
# Native tracked lifetime

`child_native_lifetime.c/.h` preserves complete six-slot native Lifecycle
vtables in per-source copies and wraps only the final deleting destructor.
It records completion after the original returns for both ProxyTracked and
reply SvcTracked, including recursive proxy release of the service. A strong
native registration reference must remain pinned through attachment. Native
tables and bodies must pass the SI/COMM gates before this API is used.

SI's SvcTracked weak table selects its own inline D0 (`0x148afc`), rather than
COMM's separate D0. The ARM registration/lifetime oracle executes this saved
body and COMM ProxyTracked D0 (`0x9e618`) through the compiled adapter. Heap,
OS lifecycle cleanup, SharedPtr and atomics remain explicit mocks. The adapter
neither unregisters the original reply client nor proves pending RPC/AO closure;
production runtime admission remains unavailable. Destruction is a real fact
independent of wake success; the wake adapter must retain any scheduling fault
in the separate owner queue barrier.
# Controller queue fence

`si_native_scheduler_fence` submits an independent force-queued event with a
non-reused ticket. Ordinary wake coalescing never acknowledges it. Completion
requires the bound SI thread; refused/deleted markers leave a terminal queue
fault. The owner must retire and quiesce each producer before issuing a marker,
and associate the captured ticket with that retired launch. A controller fence
does not close broker/RPC workers or any other AO queue.

The runtime ARM fixture dispatches the compiled fence through saved enqueue and
complete Creator paths. `emulate_p5092_comm_fifo.py` separately executes actual
COMM ordinary append and thread-loop dequeue list operations, without a deque
mock. OS synchronization, allocation, SharedPtr and node deletion remain mocks;
concurrent scheduling and RPC callback reference lifetimes remain pending.

# Private reply registration owner

`child_registration.c/.h` combines the immutable reply receiver, both native
tracked lifetimes and a distinct controller fence. It constructs an ARM32 native
CarPlay proxy/reply pair, verifies actual listener/implementation/vtables, then
publishes only its borrowed CSmartphoneAppWrapper proxy field. The original
CarPlay global registration must already be retired; this component neither
replaces that original registry slot nor grants runtime admission itself.

Retirement first invalidates queued replies and withdraws its own borrowed
pointer, then unregisters the reply service, disconnects the proxy and releases
its native strong reference. Repeated retirement does not release twice. A
foreign proxy is preserved and quarantines this owner. Closure requires both
actual D0 returns and reply-producer quiescence before submitting the controller
fence. Ordinary wake cannot acknowledge the fence; deletion without execution
fails closure. Disposal also requires the process source/private gate drained.
The process-lifetime validator router must stop selecting the disposed source.

The `--owner` registration ARM oracle runs compiled owner code with the actual
saved constructor/unregister/disconnect/release and concrete RPC execute/D0.
It covers synchronous provisional alive, retirement of its queued positive ACK,
extra native references, failed fence and foreign pointer preservation. Broker,
OS liveness, heap/SharedPtr and queue scheduling are explicit boundary mocks.
Runtime wiring/admission and complete original registration retirement remain
pending; this is not a deployable activation switch.

Original registration transfer uses `si_child_registration_adopt_original` under
the SI_CHILD guard, before binding a managed process source. Native Proxy copy
pins the original tracked object; native empty-Proxy construction/assignment
then empties the old reference. Its outer registry object remains in place:
stock `0x1497c4` stops scanning at the first NULL outer slot. The ARM fixture
executes that scan and shows later apps still receive notifications with an
empty CarPlay reference, while removing the outer slot truncates lookup.

The transferred native reference follows the same unregister/disconnect/final
release/fence path. A queued old CCC pointer is cleared only after the fence;
a re-bound original reference or foreign borrowed pointer remains preserved
and quarantines the switch. This component requires an idle native context from
the caller; runtime switching and restoration/recreation on abort still need
actor integration. It does not automatically retire registrations at boot.

## Managed child session actor

`child_session.c/.h` combines original registration retirement, private per-launch
reply registration and the authenticated `child_transport.c` listener with the
existing native child lifecycle. A reservation holds SI_CHILD mode while the
original native D0s and queue fence finish; native launch follows
without an intervening return to native ownership. Cancellation before launch
uses the same cleanup path without inventing a process exit.

The actor opens the private reply before publishing the actual child descriptor.
The native adapter starts init/setup only on the current COMM proxy-ready event,
matching the stock SI child sequence. Descriptor ACK is parameter-delivery
telemetry and never grants native service readiness.
Stop retires transport and producers; teardown waits for process/source drain,
native registration closure and queue fence before restoring the original typed
registration in its retained outer registry slot. Native D1/C1 reconstruction
runs once. A disconnected restored proxy is valid because the manager service
may already be gone. An additional restoration fence drains generated stock
notifications while the SI_CHILD guard still applies.

Host actor tests use explicit native registration/transport boundary mocks;
the listener has real Unix parent/child tests, and the registration restoration
oracle executes saved ARM constructor/destructor and compiled fence logic.
`check_si_wireless_qnx.sh` also links the actual actor/registration/transport
components and the full runtime with `-z defs`. This is local verification.

Runtime now binds the actual controller factory/registry and intercepts the
native launch wrapper at `0x184b60` (28th gateway). Managed USB is selected only
by an exact full-file match of `deploy/unified_manager/smartphone_integrator.json`.
The build embeds those reviewed bytes; runtime only reads them. Current install
profiles remain unchanged. USB adoption occurs before original retirement so
the stock caller may record STARTING while the real process is still deferred.
The backend executes the original trampoline after retirement, without recursion.
Actual PID capture and readiness/ACK gates remain mandatory.

An optional gate control router delivers MMI/device/factory cancellation on SI,
including before PID allocation. Runtime queues native commands, stops/drains
the actor, then replays them after original registration/context restoration.
Selected-row removal and updates are delayed for the same reason. Updates retain
a native payload copy in stable slots, with native string construction/assignment
and destruction; a caller stack payload is never retained. Runtime shutdown prevents
new admissions and native replay before joining private producers.

Host tests cover pre-PID/foreign/stale control routing and exact full-file match.
The optimized ARM runtime oracle covers managed launch delegation and delayed
native forwarding with explicit actor/transport/profile boundaries. Separate
actor, saved ARM native adapter and real socket tests cover those components;
this does not constitute an end-to-end real COMM broker/HU session. Packaging
and BT ownership migration are still required before installing the new profile.

`bt_bootstrap.c` supplies the managed-profile CBT1 listener. A private worker
validates kernel peer credentials and birth, queues owned
OFFER/LOST values, and revalidates before an explicit SI acceptance ACK. Source
identity combines connection epoch with BT generation; loss invalidates it before
SI drains the reserved LOST slot. The SI runtime retains offers without publishing
WLAN rows or granting child admission yet. Failure leaves USB available; legacy
profiles do not start this listener. Worker shutdown precedes scheduler shutdown.
`test_si_bt_bootstrap.sh` exercises the actual local listener and positive setter
success; the production runtime ARM oracle uses an explicit listener boundary
fixture. Neither constitutes head-unit validation.

`si_child_session_start_bootstrap` retains an owned WLAN bootstrap snapshot across
original registration retirement and hands it to `child_transport` as a CSW1
launch grant. The channel binds the descriptor to the complete bootstrap ACK.
Only WLAN accepts this API; cleanup clears the retained copy. The caller must
admit a current accepted BT source matching selection epoch/generation and stop
on source loss before native STARTED. After that confirmed Wi-Fi transition,
bootstrap loss/replacement leaves the active SI-owned session intact. Runtime uses this API for current accepted BT sources.

`bt_discovery.c` owns managed WLAN rows separately from legacy external receiver
ownership. Current accepted BT offers use the existing native payload
and canonical identity APIs. A USB row takes precedence; source invalidation
revokes selection immediately and defers row cleanup until managed teardown.
Foreign row replacements are preserved. Runtime routes saved-intent auto launch
once per source and explicit MMI retries through the session actor; source is
rechecked during deferred prepare/launch/grant. MMI disconnect-current retains
the reserved WLAN ID before a PID exists. Creator completion refreshes snapshot
revision after cleanup so new MMI requests survive revision filtering.

Every CBT1 offer (version 2, no flags) requires the publisher to relinquish
receiver ownership. The sole shipping BT publisher consumes manager
endpoint/readiness status. Frozen shadow offers never activate this route. Tests use actual discovery/records with native
string/ID boundaries, plus a saved-ARM runtime fixture with explicit actor and
listener boundaries. This is not end-to-end HU validation.

Reverse manager endpoint status is read only from the authenticated child
channel, bound to the actual PID/launch/generation. Runtime forwards it to the
current BT source only after native setup completes; stop withdraws it before
cleanup. The BT listener worker uses a coalesced owned mailbox and serializes
status with ACK/heartbeat. Readiness files are not used as authority. The sole
production profile uses the SI-owned unified manager. Former optional BT build
branches have been removed.


P5092 registration binding uses the CarPlay **application** slot at
controller+0x58 (registry+0x28, app0), not the service-instance-indexed +0x60.
The latter belongs to app2 and creates COMM instance4; CarPlay creates instance2.
Full runtime proofs execute the saved registry store/factory dispatch independently
of the compiled binding fixture. Startup stage logs distinguish registry binding,
transport setup, discovery and launch-policy waits without weakening those checks.
See slot evidence and capture limits.

The original typed registration's outer vtable is 0x1c0e30, as written by the
saved SI constructor. Runtime proofs now pass that constructed object to the
compiled binding, in addition to testing synthetic rejection cases. The previous
0x1c0e78 expectation is explicitly rejected; other native identity checks remain.


Reply instance numbers are runtime COMM identities. The constructor's zero is
not a fixed identity guard for original or private registrations. Binding,
private open and original adopt/restore retain the fixed CarPlay service selector
and exact vtable/listener/reply-implementation/slot ownership checks. Native ARM
proofs execute reply-ID allocation and cover original restoration with a newly
assigned number, plus wrong-service/listener rejection.

The current COMM-only startup contract, private parameter ACK ordering and
remaining HU validation are documented in
p5092-comm-child-startup.

COMM child startup diagnostics include native registration construct/open,
private alive/lost callback acceptance, gate submission result and SI-thread
reply validation. Each record carries launch/revision/registration identity;
no native pointers or bootstrap payload are logged. See the capture analysis
and interpretation limits in
`p5092-comm-child-startup.md`.

Private CarPlay registration explicitly calls the pinned native Proxy::connect
only after layout checks, listener binding and borrowed-slot publication. The
constructor alone does not perform the stock registry's connection step. Native
alive remains the init/setup trigger. Original-wrapper restoration also connects
once before its fence; polling cannot issue duplicate connects. Connection
refusal and restoration retention are covered by the ARM registration oracles.

The existing diagnostic MMI-disconnect policy also covers discovery-owned WLAN
and SI_CHILD before/after setup. It checks row ownership before flag changes or
control queueing. Stop logs distinguish the initiating control/source event from
the first lifecycle stop transition; channel loss includes its actual transport
failure boundary. These records do not change native stop/escalation behavior.


A managed WLAN child in RUNNING has received producer-bound native STARTED for
its current launch. BT bootstrap loss or replacement then only releases the old
offer; it does not stop that Wi-Fi session. Queued validated COMM replies are
drained before deciding whether source loss aborts startup. The WLAN row stays
owned until the ordinary SI/manager teardown, and another BT offer cannot receive
its endpoint. BT/RFCOMM lifetime is not extended. Earlier bootstrap loss still
cancels the launch; manager/channel loss, service errors and SI takeover retain
normal stop behavior.

## USB cleanup after unplug

After the managed USB child and private producers drain, the backend calls the
stock media handler's USB finalization and retains the selected context/row
while its native SwitchPort job is pending. A subsequent SI AO fence drains
old FINALIZING/FINALIZED reports before selection release and another connect.
Handler conflicts or undrained jobs retain ownership; WLAN preserves its
existing cleanup. Logs report finalize begin/submission/completion or refusal,
then the released selection. See saved-firmware proof and HU follow-up.

## Connect admission and transport ownership

A new HMI connect cannot stop a reserved/starting/working USB or WLAN child.
Same-target connects are no-ops. Another phone remains discoverable; the stock
manual sequence must separately disconnect the current owner, then connect the
selected target. One target may wait for completed cleanup; additional connects
are consumed and never replayed as later takeover. BT autostart waits behind
held resources and pending control. Queue saturation by connect is a logged
admission refusal, not an owner failure. No user-origin bit exists in the stock
RPC; no Java patch or timing heuristic is added. Rejected requests receive no
false CONNECTED; stock HMI timeout behavior remains an on-unit check.

## Active wireless and USB arrival

A confirmed RUNNING WLAN session keeps transport ownership when USB is inserted.
Another phone receives an independent USB row in the stock selector without
stopping WLAN. Stock manual selection separately disconnects the owner, then
connects that row after completed cleanup. Connect alone cannot stop WLAN. For the same canonical phone, SI retains an owned USB
observation without overwriting its WLAN row. After cleanup it materializes the
USB row only if the native physical inventory still contains that detection ID;
this does not request a connection. Cable removal prunes the observation.
Stock discovery can also report the canonical phone as already attached and
skip USB row insertion entirely. Its later unplug still emits an internal
DeviceRemoved event independently of row removal. The USB discovery producer's
event is suppressed for the active WLAN ID before native Running handles it;
other device IDs, other producers and USB sessions retain stock delivery. No USB
CarPlay launch or transport ownership change is authorized by cable arrival.

Repeated USB observation of the running phone reuses its live verified serial /
canonical digest ID without stock history/collision/name mutation. The complete
stock deviceRemoved callback is intercepted before selected-app processing:
only matching raw USB detection runs stock descriptor/inventory retirement and
returns. This keeps repeated unplug/replug from changing the WLAN context or
creating another phone. Other serials, producer instances and USB sessions retain
stock paths. Both repeated-cycle ARM proofs are required for packaging.

Capture 50adfb21 still produces a second USB ID on real replug despite those
synthetic proofs. The duplicate is unresolved. `usb_identity` now reports the
exact fixed mismatch reason; `live_identity` compares native row/input metadata
to the retained validated bootstrap before resolution and around physical USB
cleanup. Logs contain equality/read bits and lengths, never identity values.
These additions are diagnostic only. See the lifecycle document for evidence
and the separate pending BT marker that prevents manual WLAN startup in the
companion wired-unplug capture.

USB unplug and current-phone MMI disconnect inhibit automatic WLAN launch even
for a new BT epoch. This intent is SI-process-local: explicit MMI connect, a new
physical USB attachment or SI startup clears it; metadata refresh does not.
Stock HMI remains responsible for distinguishing automatic activation from user
selection. Its rejection of another phone must not disconnect the active phone.
No Java patch or filesystem marker is added. Ignition/sleep behavior and manual
transport selection still require HU validation.
See transport ownership checks.
