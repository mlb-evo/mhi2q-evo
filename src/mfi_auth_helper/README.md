# mfi_auth_helper

Retrieves the accessory certificate and signs an iPhone authentication challenge
using the stock MFi implementation. Both Bluetooth iAP2 authentication and the
receiver's network iAP2 authentication use this helper. It is a runtime
dependency of wireless CarPlay, not a completed diagnostic probe.

Each child invocation loads the validated P5092 `/eso/lib/libairplay.so` and
performs one operation: `APSMFiPlatform_CopyCertificate` for the `certificate`
argument, or `APSMFiPlatform_CreateSignature` for a hexadecimal challenge.
The binary `MFI1` response contains the certificate or signature. The private
key is not exported. A child deadline bounds execution of the stock code.

The shared [MFi auth job](../common/mfi/mfi_auth_job.h) manages spawning,
nonblocking output, timeout, cancellation and reaping for the Bluetooth hook
and receiver. AirPlay `/auth-setup` uses
[mfi_sap_helper](../mfi_sap_helper/README.md) instead.

## Build and use

Run `bash scripts/build_bt_wireless_support.sh` from the repository root.
It builds `build/wireless-receiver/mfi_auth_helper` and the Bluetooth launcher
using Docker/QNX, and generates the firmware fingerprint and embedded helper
image. This support build requires the local firmware captures named in the
script. `scripts/build_wireless_bundle.sh` includes it automatically; the runtime
extracts the helper to `/tmp` before use.

The stock-library check lives in [mfi_backend.c](../common/mfi/mfi_backend.c).
Host checks in `scripts/test_wireless_bridge.sh` and
`scripts/test_iap2_network_session.sh` cover the child adapters with fixtures.
They do not validate the real stock MFi operations on the HU.
