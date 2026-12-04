# SDIS TLS trust-store proposal

These are complete **local review files**, not an installed change. The original
comes from the saved P5092 firmware, not a live readback of the current HU.

| Local file | Proposed HU path | Purpose |
| --- | --- | --- |
| `deploy/sdis/tls/sdis.pem` | `/etc/eso/certs/sdis.pem` | Complete replacement: both stock certificates plus the custom SDIS root CA |
| `deploy/sdis/tls/sdis.pem.original` | `/etc/eso/certs/sdis.pem` for recovery | Exact saved-firmware original, without the custom CA |
| `deploy/sdis/tls/review.json` | None | Hashes and public certificate metadata for review |

The original SHA256 is
`bc5948ad24534bcbe68d10d4da5e1cf3721e3c2b403850fb6339f9a68b16b5b3`.
The replacement preserves every original byte and adds one root certificate.
`review.json` records the replacement hash and all three certificate fingerprints.
The stock intermediate remains present. No private keys or client credentials
are included in this directory.

Private local identity and client config reside under ignored
`local_logs/sdis-client/`, directory mode 0700 and file mode 0600. The root CA
private key is for issuing clients; it is not a HU payload. No firmware JSON,
server certificate/key, PF, startup script or boot chain has been changed.

Before any installation instructions are prepared, the saved original and HU
server-certificate reference must be matched against user-provided unit evidence;
actual `/etc/eso/certs` backing storage and the processes that must reload the
trust store must be confirmed. MAC/DHCP/PF admission remains separate.
No install/restore script or upload command is provided at this stage.

Preparation tool and local checks:
Identity workflow.
