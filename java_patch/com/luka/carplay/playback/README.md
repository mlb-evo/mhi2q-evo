# P5092 FilePlayer adapter and native entry source

`P5092FilePlayer` owns one stock FilePlayer session. `NativeEntrySource` connects
its seek capability to the physical DSI controller through the pinned seams in
`tools/java_patch/PatchFilePlayerEntry.java`. Both are compiled into the Java
patch. They are not yet instantiated by Playback V2: the manager/HMI command
bridge, Media preload packaging, display/audio validation and Park permission
publication remain outstanding. Playback still reports disallowed.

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

Only an entry newer than that fence can trigger a normal FQN lookup. Binding
requires the exact requested URL and the native hook's current/selected/captured
ID agreement. The source also requires the exact stock active session, physical
proxy and controller on callbacks and immediately before seek. The stock close
and attach lifecycle must serialize source ownership; live native dispatcher
ordering and cross-JVM restart behavior still need HU validation.

Raw ingress captures the originating request before scheduling Java delivery.
Canceled pending lookups retain their owner until their reply, so a late reply
does not select the newest session, including for the same URL. There are two
active owners and sixteen pending lookups at most. Missing replies can exhaust
that fixed table; new lookups then fail closed rather than evict an unresolved
owner. Position callbacks are coalesced to one queued task per request. A queued
invalidity or ID change cannot be overwritten by a later valid update. The
five-second binding timeout, source/proxy loss and permission/pause during the
fence revoke the request. Source failures close the adapter's stock session.
Ingress queue refusal is contained before returning to stock DSI handling; the
next owner operation or timeout revokes the source and closes its session.
The source logs no URLs, IDs or message bodies.

`sh scripts/test_p5092_fileplayer.sh` executes the bridge, the patched stock
controller/listener/session-handle getters, and the stock lifecycle jobs with
host services. Tests cover same-URL reopen, queued and late callbacks, raw
millisecond positions, proxy/session loss, malformed fences, timeout and normal
stock callback forwarding. These checks do not establish live DSI delivery,
Cinemo decoding, seekability or correct audio/display routing.
