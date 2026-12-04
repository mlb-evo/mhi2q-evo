# Shared CarPlay audio contracts

Despite the historical directory name, these modules may be used by either
transport. They do not include a receiver, DSI provider or firmware audio driver.

- `audio_ipc.*`: bounded, generation-bound WAI control datagrams between the
  manager and `carplay_audio_service`; audio payloads stay outside this IPC.
- `audio_helper.*`: single-event-loop ownership of the service process and its
  connected control socket. It configures nonblocking/CLOEXEC descriptors, maps
  the child's WAI control fd, starts the executable, sends STOP/TERM once, closes
  parent IPC immediately, escalates to KILL after `WAI_CLOSE_MS`, and reaps before
  allowing replacement. The caller supplies a nonzero generation and monotonic
  time; the module does not allocate session/lane generations or poll native focus.
- `wireless_audio_codec.*`: wireless UDP authentication, replay and format
  definitions, plus stateless `wac_pcm_open` for stock wired RTP PCM BE16 → LE16.
  The caller explicitly chooses the adapter; packets cannot select a cipher downgrade.
- `microphone_protocol.*`: microphone framing and codec definitions.

Initialize `struct wai_helper` to zero with `fd = -1`. Call `wai_helper_poll`
while stopping until it reports reap; never discard live state or start a new
child over it. A start call while a child runs retains that child and generation;
a start while it stops fails. Reap resets the descriptor/PID/timestamps, and
reports completion once, including when another owner already reaped the child
(`ECHILD`). Session/lane invalidation, heartbeat checks, READY/STARTED admission,
focus cancellation and all media sockets remain the transport owner's work.
The process logger must already be running before calling start.

Both manager transports use this lifecycle module. WAI v11 includes
`WAI_CONFIGURE_PCM` with a 72-byte payload: format, two explicit 24-byte scoped
address records, dataPort, controlPort, native/output role and phone capture
destination port. Its 200-byte header and maximum
104-byte configuration payload stay unchanged; v10 peers are rejected. The
wireless CONFIGURE schema is unchanged. Full bundle rebuild is required.
WAI v15 adds `wai_buffered_configuration` for `WAI_CONFIGURE_BUFFERED`:
format, explicit bind/peer address records (IPv4 for WLAN, scoped IPv6 for
USB), data port, packet format (APAP or legacy RTP), stream type and key.

The audio service uses `was_init_pcm` and the existing PCM sink for wired MAIN
48-kHz stereo media and ALT 16-kHz mono announcements. `usb/airplay/audio.*` in the
wired adapter owns native-focus callbacks, generations, READY/STARTED admission,
close/reopen on focus changes and helper cleanup. Microphone input is not part
of this output contract. The native focus result enum and feedback encoder live
in `src/carplay_manager/profile/` and carry no provider or socket state.

`scripts/test_carplay_audio_helper.sh` runs real local child processes and
socketpair IPC under ASan/UBSan, including successful positive fcntl setters,
retained generation, stop idempotence, pre-deadline liveness, KILL escalation,
unexpected death, ECHILD and restart. Wireless integration coverage remains in
`scripts/test_wireless_audio_receiver.sh`; wired session coverage remains in
`scripts/test_wired_sap_session.sh`. Neither is on-unit validation.

Wired voice PCM capture/packetization and native Siri/phone roles are described
in the voice contract.
