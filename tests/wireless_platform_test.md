# Wireless platform integration test

Checks whether the target platform can run the cryptography and local transport
needed by the wireless receiver. It uses synthetic identities to test the random
device, pair verification, key derivation and authenticated type-130 traffic over
loopback. It does not connect to an iPhone or establish a CarPlay session.

`tests/wireless_platform_test.c` links shared crypto, pairing verification and tunnel code from
`src/common/`. It runs on the host through `scripts/test_crypto_primitives.sh`, including during
receiver builds. The same source can be cross-compiled as a standalone HU test;
it is not linked into the receiver.
Generated crypto vectors stay in the build directory.

## Build and verify

Run `bash scripts/build_wireless_platform_probe.sh` from the repository root.
The script first runs `scripts/test_crypto_primitives.sh` on the host and then
cross-compiles `build/wireless-platform/wireless_platform_probe` with Docker/QNX,
writing its manifest and the Monocypher license. It does not require the Bluetooth
firmware captures or connect to the HU. Host loopback checks need permission to
open local sockets. Successful host tests do not establish QNX runtime behavior.
