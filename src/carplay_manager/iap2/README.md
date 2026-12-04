# Manager iAP2 application

`iap2_scheduler.c` owns the USB/WLAN application scheduling policy. The adapters
supply producers and the link-ready gate; they do not choose application
priorities or count subscriptions themselves. Bluetooth bootstrap remains a
separate handshake, without these application subscriptions.

One message may be in flight. Link/authentication replies and transport ACKs
precede application selection. The common application order is:

1. FileTransfer artwork replies, including during subscription bootstrap.
2. The six entries in `iap2_subscriptions.c`: NowPlaying, power, communications,
   calls, route guidance and phone lists.
3. Transport bootstrap replies (WLAN Wi-Fi and CarPlay Start).
4. Cluster phone commands.
5. Vehicle status and location updates.

Sources copy a complete message into caller-owned bounded storage. USB retains
it in its CUA queue; WLAN retains it in the iAP2 reply/frame buffers. Once a source
has transferred ownership, a failed transport send aborts the session. Vehicle
sources continue observing current measurements while another message is pending.
Only an unsubmitted vehicle reply may be superseded by a newer vehicle request.

Completion requires all fragments written and any negotiated link ACK received.
A peer which negotiated no ACK requirement completes on full write. USB reports
this boundary through the worker's token-matched `CUA_SENT`; WLAN combines event
write completion with `core.waiting`. Neither HTTP response nor an application
Start response is required. A subscription increments exactly once at this
boundary. Old ACKs, partial writes and send failure do not advance it.

Finish stops admitting new application work, drains an existing message, then
sends the common Stop batch for the completed subscription prefix. A Start that
was in flight at finish is included after it completes. RouteGuidance Stop names
the advertised component. Finish with no subscriptions and no pending message
requires no wire output. Both owners bound graceful teardown by
`CP_SESSION_TEARDOWN_DRAIN_MS`; disconnected/broken links may prevent delivery.
Publication is revoked before draining so incoming data cannot republish state.

The adapters retain USB IPC, sockets, frame fragmentation, sequence/ACK handling,
physical USB retransmission, authentication, link timeouts, endpoint discovery
and transport bootstrap encoders. `iap2_core` is the shared protocol parser/link
state; `iap2_application_router` is the shared incoming application dispatcher.

Host verification:

- `scripts/test_iap2_network_session.sh`: scheduler priorities and literal
  Start/Stop vectors, v1/v2 fragmentation, negotiated/no-ACK completion, stale
  ACK rejection, Stop during an in-flight Start and failure deadlines.
- `scripts/test_wired_iap2.sh`: actual USB worker and parent, Identify/MFi,
  subscriptions, artwork and the complete acknowledged Stop batch.
- `scripts/test_wireless_coverart.sh`: negotiated file-session wire vectors,
  shared sequence space, ACK gating and finish.

These are host checks; acceptance on P5092 remains a manual hardware check.
