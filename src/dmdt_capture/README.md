# dmdt_capture

Standalone, bounded PTY wrapper for the stock `dmdt gd/gs` commands. It captures
textual DisplayManager diagnostics, not video frames. The PTY preserves output
from a command that can exit without flushing redirected stdout.

`dmdt_capture.c` is the only source file. The
[video service](../carplay_video_service/README.md) and manual video runner use
this helper for display preflight.

Run from the repository root:

```sh
bash scripts/build_airplay_video.sh
python3 tests/dmdt_capture_test.py
```

Output: `build/dmdt_capture`. The build script also builds the decoder and video
service. Builds and host tests do not deploy to or validate the HU.
