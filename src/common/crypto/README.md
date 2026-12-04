# Cryptographic primitives

`crypto_primitives.*` provides shared wrappers around vendored Monocypher:

- `crypto_chacha20poly1305_seal/open`: IETF AEAD, with the tag appended to ciphertext.
- `crypto_hmac_sha512`: HMAC-SHA512 callback for key derivation.
- `crypto_hkdf_sha512_32`: a 32-byte HKDF-SHA512 result from a 32-byte shared secret and textual salt/info.
- `crypto_x25519_shared_secret`: X25519 with rejection of an all-zero shared secret.

These operations are used by pairing, control, audio and video. Session owners
manage nonce uniqueness, trusted identities and key lifetimes.

`crypto_selftest.*` checks synthetic OpenSSL oracle vectors, pairing verification
and type-130 framing. It is linked as a startup self-test; a standalone test main
is enabled only by `CRYPTO_SELFTEST_MAIN`. Run `scripts/test_crypto_primitives.sh`.
These startup self-tests do not load a separate runtime library.

`crypto_sha512_digest` supplies raw SHA512 for the prepared wired screen-key
profile. It is distinct from HMAC/HKDF pairing/DataStream APIs; invalid input
wipes a caller-supplied digest. Wired prefix/stream-ID protocol logic stays with
`src/carplay_manager/usb/airplay/screen_keys.*`.

`wpa_psk.*` derives the standard WPA2 PSK for verification of a live AP snapshot.
It reuses the BSD SHA1 implementation already vendored in `third_party/fdk-aac`.
Only the BT Wi-Fi reader links it; it never configures the AP. Host vectors use
independent Python hashlib and the literal IEEE/password WPA2 vector.
