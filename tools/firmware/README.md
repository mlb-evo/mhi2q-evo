# Firmware research tools

Host-only inspection and emulation of saved firmware. These tools do not
connect to the HU or deploy artifacts. They reconstruct selected firmware
behavior; findings do not by themselves prove a complete live CarPlay session.
Original captures, firmware and generated reports stay outside commits.

`bt_peer_name.h` retains the historical P5092 name-cache walker as offline
research. `tests/bt_peer_name_test.c` exercises its guards with synthetic memory;
the production BT hook uses its separate live Remote Name path.

`inspect_p5092_stock_rgi.py NAVIGATION OUTPUT` inventories locally extracted
stock navigation resources, active EU guidance XML references and ELF string
anchors, plus active KDX/EVX settings and derived arrow proportions/camera rays.
It records component positions and actual geometry-config references, excluding
commented-out examples and without inventing defaults for absent fields.
It carves CRC-validated PNGs from the 328x181 guidance CFF into a new
local directory; it does not decode the CFF directory, PSF records or native
control flow. See stock RGI resources.

`query_p5092_psf_area.py MAP2D PATHFINDER LATITUDE LONGITUDE RADIUS OUTPUT`
reads all six present road-index groups (7122 records) of the reviewed Baltic
Basic sample, projects GPS with constants from the saved firmware, selects real
intersecting axes and exports the nearest connected junction. Native checks cover
forward/inverse projection and every loaded road block, including packed tables.
`p5092_psf_coordinates.py` owns the stock projection adapter and its ARM check.
The generic native storage/spatial API and live CarPlay selection remain separate.
The geometry-entry category is converted to the original KDK XML class: 4096
native category fixtures and all 2077 loaded sample edges agree. Lane count and
elevation remain undecoded.
See GPS query and C preview.

`inspect_p5092_psf_roads.py MAP2D PATHFINDER OUTPUT` reads the first 56-entry
road index of the reviewed Baltic P450 package, following its manifest from
Mib2 AdvancedMap2D to Mib1 Basic. It decodes narrow/wide coordinates, queries
raw-coordinate bounds and resolves node IDs across these clusters, retaining
outside references explicitly. It exports the index, road network, verification
report and first-cluster junction SVG. `verify_p5092_psf_roads.py` executes saved
P5092 ARM to compare every LZMA block, schema, record, endpoint ID and coordinate.
Both map and firmware are hash-pinned; other PSF index trees, GPS conversion,
CarPlay matching and a live map provider remain out of scope.
See real PSF roads.

`emulate_p5092_kdk_input.py PATHFINDER` checks the hash-pinned KDK-to-PSF call
chain and concrete adapter vtable, then runs eleven synthetic ARM cases for
area-record adaptation, KDK loading admission and copying edge points/flags.
PSF queries, base-edge loading, trace enablement and delete are explicit mocks;
it does not read a real map, build a full KDK graph or render a frame.
See KDK input findings.

`emulate_p5092_si_child_lifecycle.py` executes hash-pinned native common child
launch/state/timer decisions, PID/reference success-tail storage, process cleanup,
process-dead payload handling and guarded WLAN init-info. Its synthetic cases
also expose repeated-launch admission and stale same-app process-dead hazards.
Spawn, PID-path helper, native destructors, timer/event delivery and object
construction are explicit mocks; it enables no live hooks or HU processes.
See common SI lifecycle.

`emulate_p5092_child_adapter.py` executes the compiled native SI_CHILD backend
with saved SI launch wrapper, mapper, init-info builder, stop and freeProcess.
It checks admission, PID/reference replacement, request/ACK separation, failed
kill remaining owned, cleanup barrier and stale launch rejection. OSAL spawn,
COMM, Unicode assignment, publication and producer proofs are explicit mocks;
the runtime backend is bound but its admission contract remains unavailable.

`emulate_p5092_si_timers.py SI` executes saved timer registration, manager
add/remove, due-time scan, expiry producer, event payload copy/dispatch and
the preceding OSAL callback/job path. Six synthetic cases distinguish queued
generic ticks from already-created app expiries and show identical expiry
payloads across two same-app launches. Clock, OSAL rescheduling, allocation,
queue retention/order and receiver/listener lookup are mocks. It proves neither
a real AO barrier nor QNX concurrency and installs no timer hooks.
Additional synthetic thread cases execute native AO registration lookup,
cached manager selection and timer constructor: SI AO 1, another AO and an
unregistered thread. They verify routing selection, not actual thread execution.

`emulate_p5092_si_service_sources.py SI` executes proxyAlive/proxyLost, shared
smartphone-app reply conversion, native app-state event copy/dispatch and reply
registration destruction. Five cases show identity loss after proxy replacement,
reply generation with a null current proxy, and held reports after releasing
registration references. Tracked lookup, queue, allocation, atomic decrement and
tracked proxy deletion are mocks; actual COMM unregister/shutdown is unproven.

`emulate_p5092_child_reply.py FACTORY COMM ORACLE` executes saved smartphone-app
reply switch/read/call paths and `LifecycleImpl::notifyListener` into the compiled
private reply receiver and callback queue. Checks signed watchdog cookie, five
scalar/no-argument RPCs, metadata callback slot, unknown RPC and source loss/
retirement. Serializer readers, tracing/string glue, metadata decoding, thread/
mutex and logger are mocks. Metadata ownership, broker registration and final
native closure are not covered by this ABI check.

`inspect_p5092_sdis.py` rechecks selected tablet integration anchors in locally
extracted P5092 libraries: four pinned hashes, seventeen ARM instructions and selected
interface strings. Optional saved system configuration and reconstructed Java
JAR inputs report SDIS transport ports and class presence. It never connects to
the HU or executes firmware; it does not verify COMM framing, CP credentials or
tablet interoperability. Optional `--connection-manager` checks seven MAC/DHCP/PF
admission anchors and resolves PF argument literals in that saved binary.
See COMM bootstrap and
SDIS findings
for the library map, API and remaining client-side requirements.

`inspect_sdis_3344.py` checks the user-provided tablet OTA archive, pinned
gateway/native members and credential-loader strings. Host OpenSSL reports only
public CA metadata. The client certificate lives outside that OTA tree and the
gateway loads its private key through engine `tz`; the tool does not reproduce
key access or CP. See tablet identity findings.

`inspect_p5092_screen_opcodes.py` verifies the pinned libairplay screen opcode
name/dispatch tables and the type5 full-body discard path. It uses the shared
ELF reader and PLT resolver, requires no disassembler package and does not
execute firmware. Run with a saved `libairplay.so` path; its stock AES finding
does not by itself establish wireless ChaCha counter behavior.

| Group | Purpose |
| --- | --- |
| `inspect_*.py` | ELF/image inspection, pinned instruction checks, protocol/identity/loader/media and Bluetooth research |
| `emulate_*.py` | Run selected saved ARM routines with synthetic dependencies using Unicorn |
| `compare_p5092_identify_config.py` | Compare saved DIO message arrays with a captured Identify exchange |

Each CLI documents its input paths through `--help`. Run from the repository root:

`inspect_p5092_broker_exit.py` pins the saved brokerproxy CounterProbe singleton,
static destructor and captured fault instruction. Its Unicorn replay compares
a live probe with a synthetic deletion/use interleaving. It establishes the
exit hazard, not the complete captured thread schedule. Input is the saved
`libbrokerproxy.so`; no HU access is performed.

```sh
python3 tools/firmware/inspect_p5092_cm_context.py --help
python3 tools/firmware/emulate_p5092_sdp_query.py --help
python3 tools/firmware/compare_p5092_identify_config.py --help
```

Absolute script paths also work from another directory. Relative firmware/input
arguments are resolved against the caller's working directory. Package imports
use `tools.firmware` (the ELF reader is
`tools.firmware.inspect_p5092_wireless_path.SavedELF`). Actual emulation requires
Unicorn; many checks require the
specific firmware files and hashes named by their CLI.

`emulate_p5092_bt_handoff_proxy.py` bounds execution to the saved Bluetooth
mode encoder, replacing serializer primitives, ownership and locking with host
callbacks. It verifies the method ID and nullable address-array traversal. It
does not encode COMM bytes, register a client, run the broker or change Bluetooth.
`tests/p5092_bt_handoff_proxy_test.py PROXY` checks its synthetic traces against
literal expectations; both commands require the pinned P5092 proxy library.

`inspect_p5092_comm_runtime.py LIBRARY_DIRECTORY` validates the captured P5092
COMM/iplcommon libraries and client initialization/serializer call boundaries.
It reads dynamic symbols and relocations even without section headers.
`--emulate-primitives` runs bounded original scalar/string writers with
preallocated buffers. `--emulate-handoff` combines original proxy field
traversal with those writers, checking argument payloads, excluding the COMM
envelope. `tests/p5092_comm_runtime_test.py LIBRARY_DIRECTORY` checks thirteen
primitive and three argument vectors; it also requires the captured factory.
No broker, agent registration or Bluetooth operation executes.

## Current build consumers

These are not all disposable completed experiments:

- `scripts/build_bt_wireless_support.sh` runs the connection-manager inspection
  against saved btstack/libosal before compiling the launcher and MFi helper.
- `scripts/generate_btstack_fingerprint.py` uses the validated ELF reader and
  btstack hash to generate `btstack_fingerprint.h` for the running Bluetooth hook.
- `scripts/btstack_deploy.py` uses the same pinned btstack hash during deployment.

The inspectors share helpers and firmware constants through package imports.
The Identify/config comparator uses the saved-log decoder in
`scripts/analyze_wireless_identify.py`; that decoder also serves current wireless
input preparation and therefore remains under `scripts/`.

See firmware research notes for findings and validation
status, and [scripts](../../scripts/README.md) for build/deployment entry points.

`inspect_p5092_si_manager.py smartphone_integrator libcomm.so` checks saved,
hash-pinned SI removal/disconnect/publication sites and COMM queue dispatch.
It reports unresolved integration requirements and `deployment_ready: false`;
it is not a native wireless manager implementation or deployment check.

`emulate_p5092_si_manager.py smartphone_integrator libcomm.so --libutil libutil.so`
executes the pinned ARM queue/dispatch/deletion, row insertion/copy/removal,
MMI disconnect switches, enum conversion and MD5 rounds. Objects are synthetic;
OS, thread, SharedPtr and string/vector allocation boundaries are explicit mocks.
The digest results are checked against independent host MD5 vectors. It requires
local Unicorn, performs no HU access, and keeps `deployment_ready: false`.

`emulate_p5092_records_adapter.py smartphone_integrator records-abi-oracle.so`
runs the compiled QNX record adapter together with pinned stock ARM add/copy/remove
functions and the native vector layout. Build the uninstalled oracle with
`sh scripts/check_si_wireless_qnx.sh`. Tests cover explicit existing-row update,
creation, recycling, USB preservation, wrong-thread rejection and a changed
body instruction rejected by the complete function fingerprint. External
pthread/dlsym/libc and Unicode allocation are mocked. This is not a runtime hook.

`inspect_p5092_airplay_liveness.py` checks the saved, hash-pinned P5092 AirPlay
session counter watchdog, screen inactivity deadline and control TCP keepalive
calls; optional `--dio path/to/dio_manager` verifies the stock owner stop route.
`emulate_p5092_airplay_liveness.py` executes the real ARM deadline, teardown
selection and HTTPClient failure decisions in Unicorn with synthetic clocks/objects and external stubs.
Both accept a local `libairplay.so` path and never access a HU. Findings and
limits: P5092 AirPlay liveness.

`emulate_p5092_canonical_adapter.py SI canonical-abi-oracle.so` executes the
compiled QNX scoped canonical resolver with the original ARM coding and
persisted-ID path. The two proposed call boundaries are redirected only inside
Unicorn. Eight USB/wireless saved-name/flag cases retain ID, counter and consent
flags. External string allocation/pthread/MD5 ABI are explicit mocks; no hook
is installed and this is not HU validation. The shared ELF reader accepts
PLT-only binaries without a regular REL table, rejecting incomplete nonempty
REL metadata.


`emulate_p5092_intercepts.py SI intercepts-abi-oracle.so` executes the compiled
QNX constructor-time entry transaction with synthetic memory/protect/cache
callbacks. It checks full-body rejection and all 22 original/trampoline
register/flag/stack comparisons. `scripts/check_si_wireless_qnx.sh` builds the
uninstalled oracle. This does not validate QNX cache/protection syscalls on HU.

`emulate_p5092_support.py SI UTIL support-abi-oracle.so` executes the QNX native
API binder against both pinned saved images, with explicit dlsym/libc mocks.
Checks include preparation before controller instantiation, assigned ABI pointer
layout and unchanged-output rejection for body/export-layout mismatches. This
oracle calls no native object APIs and validates neither loader nor HU behavior.

`emulate_p5092_owner.py SI owner-abi-oracle.so` executes the compiled owner
context preparation and binding used by the SI child backend: singleton and
publisher checks, idle-owner readiness and outstanding process/dump rejection.
The former external-owner activation was removed on 2026-11-09. dlsym/libc
boundaries are mocked; this is not a live hook.


`emulate_p5092_wireless_payload.py UTIL payload-abi-oracle.so` executes owned
native Unicode payload construction/copy/destruction, including exact non-NUL
serial bytes, long names and UTF-8; verifies encoding 3 and allocation cleanup.

`emulate_p5092_runtime.py SI UTIL COMM runtime[-optimized]-abi-oracle.so` runs
the full compiled constructor, all 22 installed gateways, native Creator tail,
FSM/publications and context fields. Tests foreign-thread callbacks, generation
rejection, MMI reverse disconnect, USB row retention, factory retirement and
all-library RX mismatch refusal before patching. OS/IPC/string/digest/persistence
boundaries are mocks; stock USB/DIO traps must see no calls. Production-O2 and
O0 reports are required by the complete local bundle packager. This does not
certify QNX preload, executable cache synchronization or HU phone behavior.

`inspect_p5092_usb_endpoint.py DRIVER` checks hash-pinned P5092 USB resource
manager registration, notify masks and close callback boundaries. It reads
saved ARM instructions without executing them or connecting to the HU; pending
I/O completion and exclusive-open behavior remain hardware checks.

`emulate_carplay_manager_events.py ORACLE` executes the QNX-compiled native event
and watchdog test wrappers from `tests/carplay_manager_native_events_fixture.c`.
The oracle includes the actual provider implementation. Mutex and initialization/
copy operations are mocked; no firmware libraries or COMM AO scheduling run.
Use `scripts/test_carplay_manager_native_events.sh` for the local compiler/runner.

`emulate_p5092_sap_decrypt.py LIB` checks saved SAP Decrypt guards and pointer/
length forwarding with mocked AES. `emulate_p5092_screen_keys.py LIB --host EXE
--qnx-probe PROBE` compares saved ARM screen-salt/hash ordering with synthetic
host vectors and executes the new ARM SHA512 implementation. No HU or stock
SAP authentication is performed. See the wired SAP preparation note.
# Private child reply registration

`emulate_p5092_child_registration.py SI COMM` executes the saved SI registration
constructor/release and COMM service unregister with synthetic objects. It
checks service instance2 versus reply instance0, the separate private listener,
the retained SI AOFactory, and final-release versus outstanding-reference paths.
Proxy creation/broker, UUID, allocation, atomics and SharedPtr are explicit mocks.
Unregister changes registration state without releasing the borrowed receiver;
the result does **not** establish an AO barrier or permission to free it.

An optional third argument, `child-lifetime-abi-oracle.so`, runs the compiled
private final-release adapter around saved SI SvcTracked D0 (`0x148afc`, selected
by its weak native table) and COMM ProxyTracked D0 (`0x9e618`). Both complete
before the adapter reports native closure, with recursive service release and
outstanding-reference cases. OS lifecycle cleanup/heap/SharedPtr/atomics are
mocked; the actual broker's RPC/AO reference lifetimes are still unproven.

`emulate_p5092_comm_fifo.py COMM` executes ordinary `ActiveObject::enque(...,false)`
and the native thread-loop dequeue link operations. The saved ARM appends A/B/
fence in order and removes A/B/fence in order; no deque determines the links.
AO/list initialization, OS locks/condition, heap, SharedPtr and node deletion
are explicit mocks. This establishes ordinary queue ordering decisions, not
worker concurrency, producer quiescence or callback/RPC reference lifetime.

`emulate_p5092_kdk_geometry.py PATHFINDER KDX OUTPUT` executes the saved native
arrow mesh constructor, offsetting, triangulation and normals on seven synthetic
axis/parameter cases. Exports unchanged final XYZ/normals/u16 indices to OBJ and
JSON. C runtime/math, strings/trace and ABI divide are explicit mocks; a Z-up
plane normal is supplied as synthetic global state. No PSF, GL or stock process
runs. `inspect_p5092_kdk_material.py APP_IMG OUTPUT` extracts the original
ColorSpecular binary from the hash-pinned CFF v3 archive and decodes its
observed section layout/rolling XOR into original uniform names and opaque program bytes.
See procedural geometry evidence.

`emulate_p5092_kdk_material.py PATHFINDER RENDER_SYSTEM MATERIAL OUTPUT_JSON`
checks the native rolling decoder against Python byte-for-byte and executes
ArrowRenderable matrix/light/ambient/color bindings with synthetic receivers.
Graphics buffers and stream/heap/material callbacks are mocks; no GPU runs.
Pins the RenderSystem glProgramBinary dispatch separately as static evidence.
See material evidence.
