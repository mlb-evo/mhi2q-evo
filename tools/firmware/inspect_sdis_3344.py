#!/usr/bin/env python3
"""Inspect the saved SDIS 3344 OTA ZIP without installing or executing it.

Verify pinned members and presence of credential-loader strings. Certificate
metadata is public; private key contents and arbitrary DEX strings are never
printed. This does not prove live TLS or Component Protection interoperability.
"""

import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import zipfile


ARCHIVE_SHA256 = "8b757239194075f3600ceb12ffeece93e159c36e2f65bdc5252bd7256f787e30"
CA_MEMBER = "system/etc/eso/certs/mib.pem"
GATEWAY_MEMBER = "system/priv-app/EsoMIB2Gw/EsoMIB2Gw-release.apk"
GATEWAY_DEX_SHA256 = "652c9be3d2e1f5af0a3746852817f762475b2b82600678a0ae01e48d11d4b1b7"
CLIENT_CERT_PATH = "/mnt/factory/device-cert_client.pem"
MEMBER_HASHES = {
    CA_MEMBER: "ace8989522ccb8c33b26edd900d9d4d135ba357852aefb75a0ba12891f7fdb7f",
    GATEWAY_MEMBER: "64dc5e17682322c12e4ae967362e62fd540c891747ef1d6b6df78bf9c966139a",
    "system/lib/libcrypto.so": "8b1dd674dd18618646d01d48dce65ea4d9d54bb70f7101bb1bc7edfb60b55fd0",
    "system/lib/libprot.so": "e33ab1e62cc6688f180a4752d8add127ea015cfc392621dddaac69b67a09355f",
    "system/lib/libuarttrustzonebackend.so": "824611301f4d974a25ee2db94b6bfb54730ddd9107b7bfefc20e7bfe5bd84398",
}
DEX_ANCHORS = [
    "Lde/esolutions/sdis/framework/services/SDISCredentialProvider;",
    CLIENT_CERT_PATH,
    "/etc/eso/certs/mib.pem",
    "Lcom/android/org/conscrypt/OpenSSLEngine;",
    "getPrivateKeyById",
]
NATIVE_ANCHORS = {
    "system/lib/libcrypto.so": ["ENGINE_load_tz", "TrustZone engine support"],
    "system/lib/libprot.so": [
        "_ZN3eso19ComponentProtection16encryptChallengeEPKc",
        "_Z25trustzone_backend_encryptPKcPKhS2_jPPh",
        "/mnt/factory/ika_key",
        "/mnt/factory/gfa_key",
    ],
    "system/lib/libuarttrustzonebackend.so": ["libtf_crypto_sst.so", "C_Encrypt"],
}


def check_hash(data, expected, label):
    actual = hashlib.sha256(data).hexdigest()
    if actual != expected:
        raise ValueError("Unsupported SHA-256: " + label)
    return actual


def inspect(path):
    # Stream the large archive instead of retaining it in memory.
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    if digest.hexdigest() != ARCHIVE_SHA256:
        raise ValueError("Unsupported SHA-256: SDIS archive")
    verified = {}
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        for member, expected in MEMBER_HASHES.items():
            data = archive.read(member)
            verified[member] = check_hash(data, expected, member)
            for anchor in NATIVE_ANCHORS.get(member, []):
                if anchor.encode("ascii") + b"\0" not in data:
                    raise ValueError("Missing native anchor: " + anchor)
        with zipfile.ZipFile(io.BytesIO(archive.read(GATEWAY_MEMBER))) as apk:
            dex = apk.read("classes.dex")
        check_hash(dex, GATEWAY_DEX_SHA256, "gateway classes.dex")
        for anchor in DEX_ANCHORS:
            if anchor.encode("ascii") + b"\0" not in dex:
                raise ValueError("Missing DEX anchor: " + anchor)
        certificate = archive.read(CA_MEMBER)
        result = subprocess.run(
            ["openssl", "x509", "-noout", "-subject", "-issuer", "-dates",
             "-fingerprint", "-sha256"],
            input=certificate, capture_output=True, check=True,
        )
        return {
            "archive_sha256": digest.hexdigest(),
            "archive_entry_count": len(names),
            "verified_members": verified,
            "gateway_dex_sha256": GATEWAY_DEX_SHA256,
            "checked_dex_string_presence": DEX_ANCHORS,
            "ca_metadata": result.stdout.decode("utf-8"),
            "client_certificate_path": CLIENT_CERT_PATH,
            "client_certificate_in_archive": any(
                name.endswith("/device-cert_client.pem") for name in names),
            "factory_entries": [name for name in names
                                if "/factory/" in name or name.startswith("factory/")],
            "code_executed": False,
            "network_access": False,
            "live_interoperability_verified": False,
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.archive), indent=2))


if __name__ == "__main__":
    main()
