# ireader HLS parser

Upstream is https://github.com/ireader/media-server at commit
404cab74825388fa7e6c473102fb74d3bc7cbf76, under the retained MIT LICENSE.
The selected files come from libhls/include and libhls/source.
Only the parser and string helpers are included.

Local changes bound parsing to 1 MiB and arrays to 8192 entries, stop on the
first error, scan tag names within line boundaries and require a URI after
EXTINF or STREAM-INF. Malformed input returns an error instead of invoking
an assertion. Attribute scanning respects quoted commas and checks missing
separators or quotes. Numeric attributes and duration parsing reject invalid and nonfinite numbers.\nHeader ordering and signedness conversions are adapted for the QNX compiler.
A one-based key index survives segment array growth. Initialization maps
persist across segments. Map byte-range offset parsing uses the remaining
attribute length. Pending I-frame allocation is released on exit. The string
scanner checks bounds before dereferencing.

The parser exposes a master/media model. The relay uses it before rewriting
URIs and logs counts without resource URLs. The existing rewriter retains
unknown tags. LL-HLS-only snapshots without EXTINF are passed through that
rewriter and are outside the model's coverage. Keys are parsed as metadata,
while encrypted playback retains the relay's existing refusal.

Validation is in tests/hls_parser_test.c and scripts/test_playback_ipc.sh.
The QNX toolchain compiles these same sources during the full bundle build.

Byte ranges require positive lengths and bounded decimal offsets. Implicit
segment offsets follow the preceding range of the same URI, per RFC 8216
section 4.3.2.2. A new MAP clears any inherited range before reading its
attributes. Live-window and discontinuity metadata are tested as snapshots.
