# identity_provider

Independent P5092 accessory identity helper. It owns its `libutil::config::Provider`
and MD5Engine objects; it never contacts, locates or reads memory/environment of
`dio_manager`. The `dio_manager` **configuration namespace** identifies the
existing config file, not a process dependency.

Sources:

- `iap2.accessoryIdentification.displayName`, `manufacturer`, `firmwareVersion`
  from its own effective Provider, including JSON/BCF and firmware format strategy.
- One read of up to 255 bytes from `/dev/nvsku/serial_num`; hash the actual read
  bytes without trimming, render lowercase MD5 hex with a wire NUL.
- Verified P5092 metadata constants: model `MIB2`, hardware `1.0.0`, current
  language `en`, supported languages `en`, `de`.

Name policy is explicitly **config displayName**, chosen for this integration.
It does not reproduce the stock coding/brand override. The helper inherits
configuration environment from its launcher; it defaults the namespace directory
`IPL_CONFIG_DIR_DIO_MANAGER` to `/etc/eso/production` when unset. Explicit FILE,
DIR and STRATEGY overrides retain libutil semantics. This is the independent
helper's effective configuration, not a claim about another process's environment.

`p5092_identity.c` owns the firmware ABI boundary: 28-byte Provider, root at +8,
Value virtual slots +0x14/+0x34/+0x4c, IPL string capacity/length/data, 104-byte
MD5Engine and digest vector length/data/capacity. Host build requires the saved,
SHA256-pinned libutil. At runtime its full size/CRC must match before `dlopen`;
CRC is a compatibility check, not cryptographic authentication. Other firmware
is rejected. Assertions or C++ exceptions stay in this separate process.

```sh
sh scripts/build_identity_provider.sh
```

This produces `build/identity-provider/identity_provider`. `build_wireless_bundle.sh`
embeds the complete executable in `libbt_wireless.so`. No separate firmware
installation is required. The deferred BT worker writes an exclusive executable
under `/tmp`, starts it with config environment preserved and preload variables
removed, then reads its exclusive mode-0600 result. Preparation happens before
SDK locking. Native alarm: 20 seconds; parent wait: 25 seconds. Helper/source files
are removed after success; a private `/tmp/wcp-id-log-PID` diagnostic log remains.
Only stage/source labels are logged, never serials, digests or identity strings.
Failures stop wireless preparation; there is no historical-identity fallback.
No runtime writes to `/mnt/app` or `/mnt/system` are needed.

The helper accepts `--name-from-config /tmp/EXCLUSIVE_OUTPUT` (a direct `/tmp` child only) and emits a binary
CSM containing identity fields only. The shared `iap2_identity` encoder/merger
adds them to the diagnostic transport capabilities, rejecting profiles that
contain saved source fields. Bluetooth address and wireless component remain
owned by the BT adapter. This change does not replace saved Wi-Fi credentials
or saved AirPlay `/info` data.

Validation: sanitizer-enabled `tests/iap2_identity_test.c` (independent literal
wire vector, language repeats, malformed/truncated input and capacity failures),
`tests/identity_profile_test.py`, `tests/identity_provider_test.py` (synthetic
source CLI/privacy/exclusive-file checks), and `scripts/test_wireless_bridge.sh`.
Full QNX helper/bundle builds pass. These tests do not execute the firmware
Provider or establish on-unit ABI/loading/config selection; read-only native
helper validation and a resulting live Identify exchange remain required.
