# Main MMI video inside carplay_video_service

These modules are private to the video service. Session adapters, including
the manager USB and WLAN adapters, delegate setup over owner IPC and do not link this pipeline.
The service build links the source files directly; there is no separate library.

| Files | Responsibility and build |
| --- | --- |
| `geometry.*` (`wsg_`) | H.264 configuration and geometry validation for main type110 |
| `screen_parser.*` (`wsr_`) | Bounded screen message assembly and validation for type110 |
| `apv_delivery.*` (`wsl_`) | Bounded APV1 queue and delivery to the main decoder |
| `session.*` (`wss_`) | Network/media session state, deadlines and decoder delivery |
| `decoder_child.*` (`wdc_`) | Main decoder child creation, stopping and reaping |
| `supervisor.*` (`wvs_`) | Main-session startup, IDR schedule, static-video policy and decoder shutdown |

The main video modules are linked through `../main_sources.list` only with
`CARPLAY_VIDEO_MAIN=1`. They preserve the separate type110 lifecycle and its
session lifetime without a fixed duration. Type111 uses the service's top-level `screen_parser`,
`video_pipeline` and `apv_stream` modules with the transport-independent [screen AEAD module](../screen_aead.h).
`screen_aead.*` is linked through `../sources.list` for both receive paths and
owns HKDF/ChaCha20-Poly1305 frame verification and decryption.
`CARPLAY_VIDEO_MAIN=1` always selects a graphical main MMI child via
`decoder_child`. The main decode-only profile is retired. Session queues, limits,
crypto and teardown are shared. See the MMI runbook.

Shared dependencies stay in `src/common`: crypto primitives, iAP2 key derivation
and `carplay_video/screen_protocol.h`. Host tests use independent literal and
cryptographic vectors; they do not establish real-phone/HU compatibility.

From the repository root:

```sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_screen.sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_receiver.sh
CARPLAY_VIDEO_MAIN=1 bash scripts/build_airplay_video.sh
```

See [the service README](../README.md) for owner IPC, runtime paths and deployment.


Main presentation opts into static-video tolerance only after authenticated IDR
and decoder readiness; partial, pre-IDR, crypto, queue and decoder failures remain
strict. The supervisor schedules bounded IDR refresh requests at startup and
once per complete-message idle episode. It owns the network socket, APV1 queue
and decoder child until close has reaped the child. It records counters and NAL
masks. The receiver owns CVR2 admission and sends the supervisor's commands to
the current stream owner. The USB/WLAN manager adapter selects the corresponding
AirPlay main display UUID.

The main service also uses this pipeline for wired AES-CTR. `*_init_crypto`
accepts the private media contract, while the original init entry points retain
the wireless derived-key API. Both use the same framing, geometry, IDR, APV1 and
child lifecycle. AES state is never reset by config or keepalive. See
shared wired media evidence.
