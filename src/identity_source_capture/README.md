# identity_source_capture

Collects candidate sources for replacing the saved USB accessory identity:
DIO configuration files and raw `/dev/nvsku/serial_num` bytes. It reads a fixed
allowlist, preserves serial bytes without trimming or hashing, and emits a bounded
binary stream. It does not inspect Bluetooth process memory or change the
receiver's identity. Effective configuration, name/language overrides and stock
serial digest formatting still need validation.

Build on the host from the repository root:

```sh
sh scripts/build_identity_source_capture.sh
```

Docker/QNX produces `build/identity-source-capture/identity_source_capture` and
its SHA-256 sidecar. No Bluetooth firmware capture is needed to build this helper.

For an explicitly requested HU collection:

```sh
python3 scripts/collect_identity_sources.py --target mmi
```

The collector validates the helper checksum, uploads the complete executable to
an exclusive `/tmp` path, sets executable permissions, runs it once and removes
it. A 20-second native alarm and 45-second SSH timeout bound collection. No phone
interaction, remount or service restart is needed. `--show-command` is offline.
Raw output and extracted source files stay under a private `local_logs/identity-source.*`
directory; raw serial values are not printed. COMPLETE means source capture,
not a verified replacement identity. Existing captures remain usable.

Host regression: `python3 tests/identity_source_capture_test.py`, also included
in `scripts/test_wireless_bridge.sh`. The current btstack hook independently uses
`scripts/generate_btstack_fingerprint.py`; it does not run this helper.


Validate an existing private capture offline with
`tools/firmware/inspect_p5092_identity_sources.py --capture CAPTURE --stock-log LOG`
and a positional saved P5092 `dio_manager`. Add `--util LIBUTIL` to check the
stock lowercase digest alphabet. The report compares exact serial-byte MD5,
config identity fields, model/hardware and the full stock language list without
printing captured serials, digests or identity strings. Matching historical
Identify values does not establish today's Provider selection or runtime brand
state. See the 2026-09-30 validation in
the identity audit.
