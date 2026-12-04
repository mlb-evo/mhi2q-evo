"""Prepare local SDIS identity and a complete public trust-store proposal.

No network calls, installation, HU private-key access or shell execution.
Outputs never overwrite existing identity/review directories.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import ssl
import subprocess


RSA_KEY_BITS = 3072
ROOT_VALIDITY_DAYS = 3650
CLIENT_VALIDITY_DAYS = 365
CERTIFICATE_PATTERN = re.compile(rb"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", re.S)
DEVICE_ID_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,63}")
HU_SERVER_NAME = "MIB2 Device Certificate"


def openssl(*arguments, data=None):
    result = subprocess.run(["openssl", *map(str, arguments)], input=data, capture_output=True)
    if result.returncode:
        # Do not disclose command output: it may contain credential material.
        raise ValueError(f"OpenSSL {arguments[0]} failed (exit {result.returncode})")
    return result.stdout


def public_certificates(data):
    blocks = CERTIFICATE_PATTERN.findall(data)
    if not blocks:
        raise ValueError("No public PEM certificates")
    residue = CERTIFICATE_PATTERN.sub(b"", data)
    if b"-----BEGIN" in residue or b"PRIVATE KEY" in data:
        raise ValueError("Unexpected PEM object; private keys cannot enter public review files")
    if any(line.strip() and not line.lstrip().startswith(b"#") for line in residue.splitlines()):
        raise ValueError("Unexpected content outside public certificates")
    for block in blocks:
        openssl("x509", "-noout", data=block)
    return blocks


def certificate_pin(block):
    return hashlib.sha256(ssl.PEM_cert_to_DER_cert(block.decode("ascii"))).hexdigest()


def certificate_metadata(block):
    info = openssl("x509", "-noout", "-subject", "-issuer", "-dates", data=block).decode("ascii")
    return {"der_sha256": certificate_pin(block), "description": info.splitlines()}


def write_new(path, data, mode):
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
    with os.fdopen(descriptor, "wb") as output:
        output.write(data)
    path.chmod(mode)


def create_identity(output_dir, device_id):
    if not isinstance(device_id, str) or not DEVICE_ID_PATTERN.fullmatch(device_id):
        raise ValueError("Device ID must be 1-64 ASCII letters/digits/dot/underscore/hyphen")
    output_dir = Path(output_dir)
    output_dir.parent.mkdir(parents=True, exist_ok=True)
    output_dir.mkdir(mode=0o700)  # Exclusive; never rotate an existing CA implicitly.
    output_dir.chmod(0o700)
    previous_umask = os.umask(0o077)
    try:
        openssl("req", "-x509", "-newkey", f"rsa:{RSA_KEY_BITS}", "-nodes", "-sha256",
                "-days", ROOT_VALIDITY_DAYS, "-subj", "/O=Local SDIS/CN=Custom SDIS Root CA",
                "-addext", "basicConstraints=critical,CA:TRUE,pathlen:0",
                "-addext", "keyUsage=critical,keyCertSign,cRLSign",
                "-keyout", output_dir / "root-ca-key.pem", "-out", output_dir / "root-ca.pem")
        openssl("req", "-newkey", f"rsa:{RSA_KEY_BITS}", "-nodes", "-sha256",
                "-subj", f"/O=Local SDIS/CN={device_id}",
                "-keyout", output_dir / "client-key.pem", "-out", output_dir / "client.csr")
        extension_file = output_dir / "client.ext"
        write_new(extension_file, b"basicConstraints=critical,CA:FALSE\n"
                  b"keyUsage=critical,digitalSignature,keyEncipherment\n"
                  b"extendedKeyUsage=clientAuth\nsubjectKeyIdentifier=hash\n"
                  b"authorityKeyIdentifier=keyid,issuer\n", 0o600)
        serial = int.from_bytes(os.urandom(16), "big") or 1
        openssl("x509", "-req", "-in", output_dir / "client.csr", "-sha256",
                "-CA", output_dir / "root-ca.pem", "-CAkey", output_dir / "root-ca-key.pem",
                "-set_serial", serial, "-days", CLIENT_VALIDITY_DAYS,
                "-extfile", extension_file, "-out", output_dir / "client-cert.pem")
        openssl("verify", "-x509_strict", "-purpose", "sslclient", "-CAfile",
                output_dir / "root-ca.pem", output_dir / "client-cert.pem")
        for path in output_dir.iterdir():
            path.chmod(0o600)
    finally:
        os.umask(previous_umask)
    return output_dir


def prepare_review(stock_trust, custom_ca, review_dir):
    original = Path(stock_trust).read_bytes()
    stock_certs = public_certificates(original)
    custom = Path(custom_ca).read_bytes()
    custom_certs = public_certificates(custom)
    if len(custom_certs) != 1:
        raise ValueError("Custom root file must contain one CA certificate")
    if certificate_pin(custom_certs[0]) in {certificate_pin(cert) for cert in stock_certs}:
        raise ValueError("Custom CA already present in original")
    openssl("verify", "-x509_strict", "-CAfile", custom_ca, custom_ca)
    if b"CA:TRUE" not in openssl("x509", "-noout", "-ext", "basicConstraints", data=custom):
        raise ValueError("Custom certificate is not a CA")
    replacement = original + (b"" if original.endswith(b"\n") else b"\n") + custom
    replacement_certs = public_certificates(replacement)
    review_dir = Path(review_dir)
    review_dir.parent.mkdir(parents=True, exist_ok=True)
    review_dir.mkdir()  # Exclusive, including originals: never replace captured evidence.
    write_new(review_dir / "sdis.pem.original", original, 0o644)
    write_new(review_dir / "sdis.pem", replacement, 0o644)
    manifest = {
        "destination": "/etc/eso/certs/sdis.pem", "installed": False,
        "original_sha256": hashlib.sha256(original).hexdigest(),
        "replacement_sha256": hashlib.sha256(replacement).hexdigest(),
        "original_certificates": [certificate_metadata(cert) for cert in stock_certs],
        "replacement_certificates": [certificate_metadata(cert) for cert in replacement_certs],
    }
    write_new(review_dir / "review.json", (json.dumps(manifest, indent=2)+"\n").encode(), 0o644)
    return manifest


def prepare(stock_trust, hu_ca, hu_cert, identity_dir, review_dir, device_id):
    identity_dir, review_dir = Path(identity_dir).resolve(), Path(review_dir).resolve()
    if identity_dir == review_dir or identity_dir in review_dir.parents or review_dir in identity_dir.parents:
        raise ValueError("Private identity and public review directories must be separate")
    if identity_dir.exists() or review_dir.exists():
        raise FileExistsError("Output directory exists; refusing to rotate identity or overwrite review")
    public_certificates(Path(stock_trust).read_bytes())
    public_certificates(Path(hu_ca).read_bytes())
    server = public_certificates(Path(hu_cert).read_bytes())
    if len(server) != 1:
        raise ValueError("HU reference must contain exactly one certificate")
    # Verify ordinary chain and exact stock common name offline. No HU key is read.
    openssl("verify", "-purpose", "sslserver", "-verify_hostname", HU_SERVER_NAME,
            "-CAfile", hu_ca, hu_cert)
    create_identity(identity_dir, device_id)
    write_new(identity_dir / "hu-ca.pem", Path(hu_ca).read_bytes(), 0o600)
    write_new(identity_dir / "hu-cert.reference.pem", server[0]+b"\n", 0o600)
    manifest = prepare_review(stock_trust, identity_dir / "root-ca.pem", review_dir)
    config = json.loads(Path(__file__).with_name("client.example.json").read_text())
    config["device_id"] = device_id
    for route in [config["broker"], *config["routes"].values()]:
        route["server_name"] = HU_SERVER_NAME
    config["tls"] = {"ca_file":"hu-ca.pem", "cert_file":"client-cert.pem", "key_file":"client-key.pem",
                     "legacy_tls":False, "legacy_x509":True, "server_cert_sha256":certificate_pin(server[0])}
    write_new(identity_dir / "config.json", (json.dumps(config, indent=2)+"\n").encode(), 0o600)
    manifest["hu_reference_der_sha256"] = certificate_pin(server[0])
    # Return metadata only. No keys, certificates, serial numbers or device ID printed.
    return {"identity_dir":str(identity_dir), "review_dir":str(review_dir),
            "original_cert_count":len(manifest["original_certificates"]),
            "replacement_cert_count":len(manifest["replacement_certificates"]),
            "hu_reference_der_sha256":manifest["hu_reference_der_sha256"], "installed":False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("stock-trust", "hu-ca", "hu-cert", "identity-dir", "review-dir", "device-id"):
        parser.add_argument("--"+option, required=True)
    args = parser.parse_args()
    try:
        result = prepare(args.stock_trust, args.hu_ca, args.hu_cert, args.identity_dir,
                         args.review_dir, args.device_id)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
