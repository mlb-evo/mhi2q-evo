# carplay_video_decoder

Standalone CarPlay video decoder and display executable. OMX runs in this
process, separately from the automatic video service and preload hooks.

| Files | Responsibility |
| --- | --- |
| `main.c` | Entry point, input/session lifecycle and OMX orchestration |
| `qcom_decoder.h` | P5092 display-picture-buffer extension ABI and decode-order constant |
| `media.*` | APV1 parsing and media buffers; also used by wireless adapter tests |
| `display.c`, `display.h` | QNX Screen / EGL / GLES frame presentation |
| `main_surface.*` | Opt-in main MMI managed RGB window, adoption and retirement on displayable 59 |
| `display_headless.c` | Alternative display implementation for wireless diagnostic builds |
| `geometry.*`, `layout.h`, `frame_area.h` | Geometry, safe areas, view updates and display layout |
| `metrics.*`, `overlay.*`, `cadence.h` | Video metrics, diagnostic overlay and frame pacing |
| `log.*` | Asynchronous logging |

The [video service](../carplay_video_service/README.md) launches this program for
automatic operation; `scripts/run_airplay_video.sh` can also launch it manually.
Shared session intent code lives in [common/carplay_video](../common/carplay_video/README.md).
Geometry/configuration and Screen support live in [common](../common/README.md).
OpenMAX headers are in [third_party](../../third_party/openmax-il-1.1.2/).

Before configuring ports, both graphical decoders enable the same decode-order
output as stock P5092, addressing possible retention of sparse UI updates in
the default display-order queue. Extension discovery and parameter get/set
failures stop startup rather than silently accepting the default. The stock call and ABI were
checked with saved ARM code; the effect on rotary focus still needs a manual
head-unit check. See the evidence.

## Build and verify

Run from the repository root:

```sh
bash scripts/build_airplay_video.sh
bash scripts/test_airplay_alt.sh
bash scripts/test_airplay_supersampling.sh
PAIR_TEST_PYTHON=/path/to/python-with-cryptography bash scripts/test_wireless_screen.sh
```

The build creates `build/carplay_video_decoder` along with the service, capture
helper and manual runner. `VIDEO_BUILD_DIR` selects another output directory.
`CARPLAY_DECODER_PROFILE=cluster-diagnostic` selects a headless cluster diagnostic
build; this mode requires `CARPLAY_SUPERSAMPLING=1`. Host tests and QNX compilation do not replace on-unit checks.

See the manual video runbook.

Automatic service launches now include `--stream-fd=4` alongside `--ipc-fd=3`
and the session token. This inherited AF_UNIX socket carries APV1 and supports
readiness/view commands; no `/tmp/carplay_alt_video.endpoint` is consulted in
automatic mode. Diagnostic inherited input remains usable without display.

The default `CARPLAY_DECODER_PROFILE=cluster` includes graphical output. Diagnostic
profiles must not be packaged as the automatic cluster decoder.

## Optional main MMI backend

`CARPLAY_VIDEO_MAIN=1` builds a separate graphical
`wireless_video_decoder` and a service launching it with `--display --no-overlay`.
The ordinary cluster decoder remains unchanged in role. Use `VIDEO_BUILD_DIR`
to isolate the trial artifacts. `CARPLAY_DECODER_PROFILE=main-display` instead
selects the graphical main profile for the primary decoder output; it cannot
be packaged as the automatic cluster decoder.

Main displays 1024×480 on displayable 59 through the shared EGLImage renderer,
requires confirmed DM adoption, shows after the first swap and hides on retire.
The manager string is checked only for initial adoption and included in diagnostic
snapshots. It is not polled by runtime health checks and a later mismatch does
not stop the decoder. Runtime property/renderer errors and explicit retirement
still apply; visibility 0 by itself does not end the route.
Do not run concurrently with a stock USB/AirPlay source on ID 59. It retains
session lifetime without a fixed duration and does not implement SI/HMI focus/input arbitration.
See the main MMI runbook for firmware evidence,
build/package selection, lifecycle and manual acceptance criteria.
