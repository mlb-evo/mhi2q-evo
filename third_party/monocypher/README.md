# Monocypher 4.0.3

Unmodified upstream sources (core + optional SHA-512/Ed25519).
Chosen license: BSD-2-Clause; retain LICENCE.md when distributing binaries.

Source: https://monocypher.org/download/monocypher-4.0.3.tar.gz
SHA-512, checked against upstream `.sha512`:
`40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`

Retrieved 2026-09-27 over HTTPS. This checksum detects corruption; it is not
an independently verified release signature. No dependency on HU OpenSSL.

Use optional `crypto_ed25519_*`, not core Blake2b-based EdDSA. AirPlay's
12-byte IETF AEAD nonce requires `crypto_aead_init_ietf` freshly initialized
for each independent record. Reusing the incremental context would ratchet
its key and break AirPlay interoperability.
