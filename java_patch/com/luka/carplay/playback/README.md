# P5092 FilePlayer adapter and native entry source

`P5092FilePlayer` owns one stock FilePlayer session. `NativeEntrySource` connects
its seek capability to the physical DSI controller through the pinned seams in
`tools/java_patch/PatchFilePlayerEntry.java`. Both are compiled into the Java
patch. `PlaybackModule` instantiates them through the stock Media dispatcher.
The manager uses scoped CPHB requests with deferred acknowledgments for URL,
play/pause, seek and stop. Park loss, lease expiry and connection replacement
close the owned session. Acknowledgment means command admission, not decoding.
The full profile packages the native Media preload. Display/audio validation,
Playback V2 responses and Park permission publication remain outstanding.
Playback still reports disallowed.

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
ID change cannot be overwritten by a later valid update. The five-second binding
timeout, source/proxy loss and permission/pause during the fence revoke the
request. Ingress queue refusal is contained before stock handling; the next
owner operation or timeout revokes the source and closes its stock session.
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
