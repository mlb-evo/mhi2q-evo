# AirPlay pairing

AirPlay pair-setup and pair-verify support for the network receiver. This is
separate from Bluetooth pairing and the stock MFi authentication helpers.

| Files | Responsibility / API |
| --- | --- |
| `pair_setup.*` | Pair-setup request handling and peer enrollment; `pair_setup_*` |
| `pair_verify.*` | Verify an enrolled peer and derive session keys; `pair_verify_start`, `pair_verify_finish`, `pair_verify_clear` |
| `pair_tlv8.*` | Pairing TLV8 parsing and encoding; `pair_tlv8_*` |
| `pair_srp.*`, `pair_srp_group.h` | SRP-6a server exchange with the 3072-bit group; `pair_srp_*` |
| `pair_mbedtls_config.h` | Minimal Mbed TLS bignum configuration for SRP |
| `pair_store.*` | Accessory identity and trusted-peer files, bounded file reads and random bytes; `pair_store_*` |

The caller supplies fresh randomness and the persistent accessory identity.
A peer becomes eligible for persistence only after pair-setup completes.
Pair-verify accepts a previously enrolled key, never a key supplied as trusted
by the incoming request. Shared primitives live in `../../crypto/`; MFi lives in
`../../mfi/`. Wire layouts and persisted file formats are independent of C names.

Verify with `scripts/test_wireless_srp.sh`, `scripts/test_crypto_primitives.sh`
and the full `scripts/test_wireless_receiver.sh` suite.
