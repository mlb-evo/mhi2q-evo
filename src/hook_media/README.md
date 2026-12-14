# P5092 native FilePlayer entry lookup

This component contains the QNX preload for the native `media` process.
The full profile packages it through the reviewed complete MediaLauncher replacement.
The first HU Playback run reached viewport configuration but failed before a
confirmed native entry/display take; native decode remains unvalidated.
The saved image is pinned by SHA-256 during preparation and SHA-512 at candidate
startup. The installed `framework.json`, boot scripts and Media ELF are unchanged.

`media_preload.c` checks process symbols, the canonical Media file, selected
in-memory method bodies and every original vtable slot before any pointer store.
It replaces the Cinemo track play slot, its secondary NotifyPlayError listener
slot and the ten FilePlayer fully-qualified-name slots in writable data. No text patch, executable trampoline
or rewritten Media image is required. Preparation rejects non-writable or RELRO
slots. Installation is intended only during preload construction before Media
initializes its source objects; dynamic loading/unloading is unsupported.

The P5092 NotifyPlayError dispatcher at 0x1da6a0 passes the raw code from
event +0x20 through the secondary listener slot at 0x6cc0ac. The hook forwards
the original listener, service and code once to 0x265a14. This preserves the
stock object adjustment, service filter and error handling at 0x265a1c.
After forwarding, the private boot log records up to 64 events with a separate
sequence, the original unsigned code and service_match. A mismatch means
the stock handler ignored that service. The sequence is independent of play
submissions. No service identifier, pointer or URL is logged. Missing log
output or a busy diagnostic lock never prevents stock delivery.

The stock error mapping at 0x1d9114 uses 0 for none, 1 for missing file,
2 for open failure, 3 for DRM, 4 for unsupported content, 5 for timeout,
6 for network disconnected, 7 for DNS, 8 for connection failure, 9 for
connection refused, 10 for redirect, 11 for buffer underflow and 12 for
undefined. The stock history maps higher values to 12.

The play hook captures the submitted descriptor's native ID and URL before
forwarding the same arguments to the original function at 0x268b28. The lookup
key is the Cinemo implementation object, reached from the outer wrapper at +4.
`p5092_entry_adapter.c` reads the request, selected/current IDs and wrapper through
the pinned FilePlayer state ABI. `p5092_entry_lookup.c` refuses mismatched IDs,
keeps at most eight retained native strings and retires a tuple on failed capture.

The fully-qualified-name hook takes a local shared-string reference under the
cache mutex, then releases the mutex before calling stock reply helper 0x3329d8.
After dropping the local reference it calls the stock completion helper
0x33145c for event 5, including on silent lookup misses. Before and after the
lookup the active event pointer, kind, client and full request ID must match.
Leaving the event active blocks the next queue dispatch, including mode setup.
The bounded cache lasts for the
process lifetime; there is no attempt to call firmware destructors during loader
teardown. Rejected installations and stderr fallbacks drain the async logger
before the constructor returns. With a private file, an installed hook keeps
the logger until process shutdown. It reports at most 32 captured Cinemo play
calls with sequence, start flag and non-null submission result. The result at
0x268bc8 indicates command submission only. It cannot confirm decoding. The first constructor writes `/tmp/carplay_media_hook.log`
with exclusive creation (stderr fallback); host and M.I.B. collection include
this report. It records process/file/code/vtable gate failures without URLs. IDs and URLs are not logged.

`entry_protocol.h` defines a private HMI/preload counter-fence request in the
FQN request namespace. Before submitting a URL, the Java entry source obtains
the actual native entry counter as sixteen hex digits, with the original
request ID and client echoed through the stock reply multiplexer. The fence
works before any track wrapper exists. The extension refuses a native counter
that has reached its reserved namespace; ordinary FQN lookups retain their
existing ID/URL checks. The reply string uses the pinned stock ASCII-string
constructor and is released after sending, outside the cache mutex. This is
our extension, not a stock FilePlayer or AirPlay capability.

The native URL counter resets to zero in the pinned CFPInitial method; it is
not a session identifier. ID and URL private requests therefore use a separate
nonce. ID snapshots a confirmed current/selected/captured native ID into one of
eight bus/client/wrapper-scoped tickets and replies with that ID as hex. URL
redeems the same nonce only if the native ID and captured pair still agree,
consumes the ticket and replies with the captured URL. Both echo request tokens,
not reusable native IDs. New snapshots replace only the same client's ticket;
wrapper retirement clears its tickets. Ordinary FQN replies are unchanged.

Local checks, from the repository root:

```sh
sh scripts/test_p5092_fileplayer.sh
sh scripts/check_p5092_entry_lookup_qnx.sh
sh scripts/check_p5092_media_hook_qnx.sh /path/to/eso/bin/apps/media
PYTHONPATH=build/host-python-deps python3 -m tools.firmware.emulate_p5092_entry_adapter /path/to/eso/bin/apps/media build/p5092-fileplayer-entry-lookup/adapter-oracle.so
PYTHONPATH=build/host-python-deps python3 -m tools.firmware.emulate_p5092_media_preload /path/to/eso/bin/apps/media build/p5092-media-hook/libcarplay_media.so
```

Artifacts:

- `build/p5092-media-hook/libcarplay_media.so`: preload library installed under `/mnt/app/root/hooks/`.
- `build/p5092-media-hook/p5092_media_gates.h`: generated build input only.
- `build/p5092-fileplayer-entry-lookup/lookup.so`: research kernel build.
- `build/p5092-fileplayer-entry-lookup/adapter-oracle.so`: emulator-only library
  with synthetic callback addresses; never load it into the HU.

Host tests execute the real SHA-512 file checker against an independent known
digest and changed/truncated/missing inputs. Its setter shim performs the real
`F_SETFD` and returns positive success, as QNX permits. Lookup tests cover retained
strings, replacement, stale IDs, wrapper ownership and capacity with sanitizers.
The adapter emulator joins the compiled QNX adapter/kernel to the saved stock
FQN dispatcher and reply helper. The preload emulator executes the actual compiled
constructor and callback bodies, checks all-or-nothing refusal on wrong process,
file result, code or vtable, and checks original play forwarding and reply
retention outside the mutex. It also dispatches NotifyPlayError through the
saved event vtable and checks native history with an unknown raw code, a
foreign service, a busy logger and no private log. It doubles the file-check result, libc/locks/logger,
native string operations and final DSI listener. Real QNX file IO, loader behavior,
thread scheduling, native string lifetime and Java delivery remain unverified.

The Java entry source and pinned stock callback seams now live in
`java_patch/com/luka/carplay/playback/`; raw ingress retains the original request
owner before dispatch, and a pre-play counter fence rejects old same-URL entries.
The manager/HMI command bridge now instantiates the adapter on the stock Media
dispatcher. Display/audio validation on the HU remains outstanding; native player
notifications are implemented. Playback V2 request responses use the current entry snapshot on the
Media dispatcher. Permission requires native Park and the current acknowledged
player scope; packaging alone does not establish working playback on hardware.

Java `PlaybackEntry` diagnostics correlate requests by nonce and name the fence,
position, ID and URL phases. They report the phase on timeout or refusal; request
URLs and response strings are omitted. `PlaybackNative` records session open,
state/context callbacks and close, while the endpoint distinguishes presentation
and close deadlines. These messages locate the next hardware failure; they do
not establish that native decoding succeeded. Optional `setProperty` hints are
accepted without native changes, matching DiPlay.

The saved Media playback-mode path can be checked independently with
`python3 -m tools.firmware.inspect_p5092_fileplayer_mode build/p5092-media-hook/media.input`.
The inspector pins the Media SHA-256, 16 ARM words, five calls and all ten CFP
state vtables. Every state uses the same mode handler, including Initial.
The requested ID must be in the current native mode list. Accepted requests
broadcast updatePlaybackMode; missing lists/IDs instead send asyncException
(errorCode 0, requestType 1000, "invalid playback mode") and complete the request
without that mode callback. This is static behavior, not evidence that a specific
car attempt requested an invalid ID. It does not justify fabricating an ACK or
skipping the stock mode negotiation.
