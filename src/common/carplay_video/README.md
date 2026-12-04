# Shared CarPlay video contracts

This directory contains only contracts and helpers used across components:

| Files | Consumers and responsibility |
| --- | --- |
| `intent.*` | Decoder and automatic service: session route-token storage and validation |
| `receiver_ipc.*` | Manager USB/WLAN adapters, BT splash owner and video service: versioned local owner protocol, setup parameters/key material, ready dataPort and events |
| `screen_protocol.h` | Screen framing, codec and private APV1 definitions used by the video service and wireless codec |

AirPlay stream identifiers live in [`../airplay/stream.h`](../airplay/stream.h).

Closing an owner IPC connection tears down its stream epoch. Media bytes never
pass through this control socket. The build scripts link these shared sources
directly; there is no separate executable or `.so`.

The receive implementation (`screen_parser.*`, `video_pipeline.*`, `apv_stream.*`,
view metadata and media logging) belongs to
[carplay_video_service](../../carplay_video_service/README.md). USB and wireless
are adapters to that service, not separate consumers of its internal pipeline.

CVR2 also reserves mode `CV_PROBE` for bounded service readiness checks.
It returns `CV_OK` without creating a stream; `CV_BUSY` confirms an existing
owner is being served. The service `--wait-ready` command uses this check.


`cv_client_open_progress` adds an optional calling-thread callback between bounded
poll slices while preserving the overall handshake deadline. Cancellation fails
open with ECANCELED. The callback must not reenter CV IPC. Plain open/readiness/
splash APIs keep their existing interface. Owner drain lifetime is receiver
policy: wireless uses its own nonblocking retired-owner queue; the synchronous
shared `cv_client_close` remains available to other consumers.
