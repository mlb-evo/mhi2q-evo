# P5092 FilePlayer adapter and native entry source

`P5092FilePlayer` owns one stock FilePlayer session. `NativeEntrySource` connects
its seek capability to the physical DSI controller through the pinned seams in
`tools/java_patch/PatchFilePlayerEntry.java`. Both are compiled into the Java
patch. `PlaybackModule` instantiates them through the stock Media dispatcher.
The manager uses scoped CPHB requests with deferred acknowledgments for URL,
play/pause, seek and stop. Park loss, lease expiry and connection replacement
close the owned session. Acknowledgment means command admission, not decoding.
The full profile packages the native Media preload. Live display/audio validation
and asynchronous player notifications remain outstanding.
Playback V2 request responses now use the event socket: playbackInfo, seek and
property. Native position and duration are read on the Media dispatcher for the
current entry; seek targets never substitute for native position. Buffer ranges,
keep-up estimates, frame counts and audio properties are omitted because this
bridge has no confirmed source for them. Typed message IDs and item UUIDs are
copied before the incoming request body is released.
Permission now requires a valid native Park report and an acknowledged current
CPHB player scope. Both /info and the negotiated event channel publish it;
unknown gear, provider loss or HMI disconnect revoke it. Native Park value 1
with validity 0x81 is present in the saved P5092 capture. Gear-change timing,
actual decoding and audio/display routing still require validation in the car.

`P5092VideoDisplay` connects the stock updateVideoContext callback to terminal 0.
JobAttachSession selects context 25/26 (layers 43/44) before onActive. The adapter
requests HMI displayable 16 extents, submits setVideoScaling before the URL, then
waits for the native entry tuple and PLAYING before requesting the context.
Only CarPlay context 78 ({16,59}) may be replaced. Pause retains the video;
stop/EOF, source loss, Park/lease loss or module shutdown release it. A newer
camera or stock context wins: the bridge closes its player without reclaiming
that screen. IDisplayListener.activeContext must confirm the request before the startup
deadline. Restore waits for its own token-scoped native ACK, with the bounded
cleanup policy described below if the stock listener is replaced. Failed
restoration remains owned and is retried after native close; a new URL cannot
cross that cleanup boundary. Extents and context binding share the actor's
bounded startup deadline while playback is requested.

DisplayManager reports its requested context while DSI confirmation is pending.
These checks establish DSI context confirmation and cleanup ordering, not physical scanout or
aspect-ratio handling. No stock context table, framework configuration, boot file
or terminal-1 cluster routing is changed by this output implementation.

All adapter calls and lifecycle callbacks belong to the stock Media dispatcher.
The stock service owns attach, audio acquisition, URL jobs, detach and restoration
of the previous source. The build-time patch adds getters to the stock content,
session handle and controller, and observes raw DSI ingress. It preserves stock
player listeners and job methods. Without an active bridge, callbacks keep their
original forwarding; private fence replies are consumed before stock logging.
The patch refuses classes with an unreviewed SHA-256 and verifies the packaged
bytes against the pinned transformation.

Before submitting a URL, the source requests a native entry-counter fence from
the [Media hook](../../../../../src/hook_media/README.md). This is a private
extension, not a stock DSI feature or AirPlay message. The request namespace and
fixed-width hex reply mirror `src/hook_media/entry_protocol.h`. Nonces never repeat
within a JVM. Native IDs at or above the private namespace are unsupported and
fail closed. The hook snapshots the actual native counter even before a track
wrapper exists; Java never predicts the next ID.

Only an entry newer than that fence can start confirmation. Native IDs are
not lifetime-unique: the pinned `CFPInitial` method at 0x3050cc calls reset
0x3049c8, which writes zero to the counter at player +0x588. Therefore each
confirmation uses two private requests with the session's unique nonce. ID
returns the current/selected/captured native ID and reserves a native ticket;
URL redeems that ticket only while the same native entry and captured URL still
match. Every reply echoes its private request token. Old replies cannot select
a new same-URL owner even after the native ID resets. Normal stock FQN requests
and replies retain their original semantics.

The native ticket table has eight entries, scoped to native bus/client/wrapper.
A newer ID request replaces that client's prior ticket. URL redemption consumes
it; wrapper retirement and cache clear revoke it. An exhausted table refuses
new clients rather than evict another pending request. Java owns at most two
active sources. Raw ingress captures the originating request before scheduling
delivery, and consumes canceled private replies before stock logging. Position
callbacks are coalesced to one queued task per request. A queued invalidity or
post-fence ID change cannot be overwritten by a later valid update. Updates
at or below the published fence are discarded before coalescing. The five-second
binding timeout runs while playback is requested; source/proxy or permission
loss still closes the session. Pause retains the request, defers URL submission
if the fence is pending, and suspends the binding/presentation deadlines. Resume
submits a deferred URL once and starts fresh deadlines. Ingress queue refusal
is contained before stock handling; the next owner operation or timeout revokes
the source and closes its stock session.
The source checks the exact active stock session, physical proxy and controller
on callbacks and immediately before seek. Stock close/attach must serialize
native source ownership; live dispatcher ordering and cross-JVM restart behavior
still need HU validation.
The source logs no URLs, IDs or message bodies.

`sh scripts/test_p5092_fileplayer.sh` executes the bridge, the patched stock
controller/listener/session-handle getters, and the stock lifecycle jobs with
host services. Tests cover same-URL reopen, queued and late callbacks, raw
millisecond positions, native ID reset/reuse, proxy/session loss, malformed
fences, timeout and normal stock callback forwarding. These checks do not establish live DSI delivery,
Cinemo decoding, seekability or correct audio/display routing.

`sh scripts/test_playback_ipc.sh` compiles the current C/Java sources and exercises
real CPHB sockets in an isolated offline container. Independent Python plistlib
checks the Playback V2 event envelopes, typed correlation and UUIDs, CMTime,
unknown property omission and new-scope metadata reset. USB socket tests also
exercise deferred control/event requests through the actual transport.

Stock Boardbook sessions retain AC201. CarPlay sessions identify IOS_MEDIA
(AC162) without asking the Media audio manager to acquire it. The P5092
AudioFocusClient callback additionally treats Media focus as logical CarPlay
focus only for the exact leased client marked by the stock JobSessionOpen.
When PLAY arrives with a prepared URL and Radio on terminal 0, the receiver
posts one stock AudioManager.requestAudioFocus() on the TM dispatcher. PLAY
waits up to 5.5 seconds for a physical grant from that provider. A call reported
by GatedPhoneService blocks playback. A new source or revoked permission cancels
the pending request. SEEK during startup waits for a seekable bound entry within
the command deadline. A SEEK before PLAY replaces the prepared start offset,
including zero. Its reply acknowledges the queued offset. A nonzero offset is
submitted once after binding and reaching a seekable state. Position reports
still require native observations.
The lease requires a physical CarPlay focus grant, current Park and
CPHB permission, and the same focus-provider instance.
Other native FilePlayer clients, Radio and other non-Media focus events keep
their stock behavior and revoke the lease. Suspend, stop, close and permission
loss retire it. Pause retains it with the paused native session.

JobAttachSession uses the normal finishJob path for the marked CarPlay client.
The session wrapper retains the client identity through detach and close, even
after the lease ends. Media skips route acquisition, volume locks, audio
resume and both release calls for that client. The normal player stop, queue
completion, next session and previous source restoration remain in place.
AudibleStateSyncer now runs unmodified.

The phone can close its Type 102 audio stream during the URL handoff or
send subsequent items without opening another stream. The local decoder uses
the active session, PLAY intent, Park, call status and the activated focus
lease for URL submission and resume. AC162 state changes do not pause or
resume this player. The attach_borrowed and url_start events precede the
native entry fence. This change does not redirect Cinemo PCM. Physical sound
still needs vehicle validation.

Lease retirement replays the last physical focus callback on its own stock
dispatcher. A newer event or provider generation cancels that replay. Replay
executes directly in the queued task, so it cannot enqueue an old Media focus
behind a newer user selection. The injected stock classes have pinned SHA-256
identities. The build verifies the packaged transformations. Wire changeModes
processing is unchanged.
Tests execute the stock open job and focus callback to its Property sink, plus
the C/Java endpoint lifecycle. Real routing and iPhone continuation still require
a fresh manual car run.

Display restoration retries the same CarPlay context every 500 ms while it is
still requested. A newer stock/camera context wins immediately. After two
seconds without a restore ACK, the coordinator retires its bookkeeping only
if CarPlay is already the requested context; native close proceeds independently.
This handles the stock per-terminal listener being replaced or an already
confirmed context generating no callback. Cleanup never counts as a video ACK:
every later presentation still requires its own context confirmation.

When the owned URL is canceled or its handshake fails, the pinned SessionPlayer
seam checks the exact active FilePlayerSession and aborts a running JobPlayURL
through stock Queue.abort(Class[]). Other job classes and other active sessions
are preserved. This prevents a waiting URL job from holding stock detach behind
it; native stop, detach, audio release and close acknowledgment still use the
stock lifecycle. Raw focus callbacks during a playback lease report app ID,
physical focus and lease checks, without URLs or peer identifiers.

PlaybackTrace adds a shared sequence, Java wall-clock milliseconds and an object
identity hash (never job.toString) to fixed-label events. The pinned JobPlayURL
phase values are: 1 stop player, 2 wait for stop, 3 player stopped, 4 set URL,
5 wait for URL, 6 received URL, 7 wait for ready, 8 wait for playmode,
9 playmode set, 10 wait for playing, 11 finish. url_abort_completed identifies
the canceled job after stock Queue.abort returns. close_job_start and
detach_completed follow stock JobSessionClose; the adapter's closed event
follows its client acknowledgment. focus_app/focus_terminal identify the raw
AudioFocusClient callback; focus_notification records the later ExternalEventsListener
boolean before it dispatches the stock state-machine command. These are passive
observations and preserve the original methods, arguments and routing.

On P5092, FilePlayerContent.activate installs its listener and resets the
FilePlayer state. This can leave the current mode unknown (-1) even when a
valid DSI mode notification preceded activation. The physical controller
retains the last valid or initial mode with its proxy identity. Invalid
notifications, new mode requests and service changes clear that observation.

The Media dispatcher waits for the active slot and, on sources supporting
playmodes, a known normal ID before submitting the URL. This wait shares the
startup deadline. At phase 3, only an owned non-repeat JobPlayURL with the
same URL object, controller, proxy and active session may use an observed
mode matching the normal ID for an unknown current-mode read. The job then
makes its stock comparison. Known modes, mismatches and missing observations
keep the stock behavior. The bridge never writes the shared FilePlayer state
or synthesizes a callback. Diagnostics include mode_validity, mode_restored,
mode_request, mode_sent, mode_callback and numeric DSI errors. mode_sent
means the proxy call returned. Confirmation still requires a valid DSI update.

For an owned non-repeat URL job, the listener observes DSI state before stock
dispatch. If a valid READY after the URL response is followed by a valid
STOPPED_WITH_ERROR before Java acts on READY or during video scaling, the job stays in phase 7 for
the queued stock error. This avoids submitting video scaling and resume to
an already failed player. The guard does not change listener delivery.
The trace records DSI state and validity, player error, URL response match
(-1 absent, 0 different, 1 equal), HTTPS, IPv6 literal and HLS suffix flags.
The response match is diagnostic only. Entry binding still requires the
native ID and URL ticket checks.
