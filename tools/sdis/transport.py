"""Explicitly configured TLS transport; callers choose all endpoints."""

import asyncio
import hashlib
import hmac
import re
from dataclasses import dataclass
import ssl

from .comm import DEFAULT_MAX_PAYLOAD_BYTES, MESSAGE_TYPE_BYTES, PACKET_LENGTH, frame


CONNECT_TIMEOUT_SECONDS = 10.0
CLOSE_TIMEOUT_SECONDS = 2.0
MIN_TCP_PORT = 1
MAX_TCP_PORT = 65535
SDIS_CIPHER = "ECDHE-RSA-AES256-SHA"


@dataclass(frozen=True)
class Endpoint:
    host: str
    port: int
    server_name: str

    def __post_init__(self):
        if (not isinstance(self.host, str) or not self.host or
                not isinstance(self.server_name, str) or not self.server_name or
                not isinstance(self.port, int) or not MIN_TCP_PORT <= self.port <= MAX_TCP_PORT):
            raise ValueError("Endpoint requires host, valid port and TLS server name")


def validate_server_pin(server_cert_sha256, legacy_x509=False):
    if server_cert_sha256 is not None:
        if not isinstance(server_cert_sha256, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", server_cert_sha256):
            raise ValueError("server_cert_sha256 requires exactly 64 SHA256 hex digits")
        server_cert_sha256 = server_cert_sha256.lower()
    if legacy_x509 and server_cert_sha256 is None:
        raise ValueError("Legacy X.509 compatibility requires an explicit server certificate pin")
    return server_cert_sha256


def tls_context(ca_file, cert_file, key_file, legacy_tls=False,
                legacy_x509=False, server_cert_sha256=None):
    server_cert_sha256 = validate_server_pin(server_cert_sha256, legacy_x509)
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=ca_file)
    context.load_cert_chain(certfile=cert_file, keyfile=key_file)
    context.sdis_server_cert_sha256 = server_cert_sha256
    if legacy_x509:
        context.verify_flags &= ~ssl.VERIFY_X509_STRICT
    context.check_hostname = True
    context.verify_mode = ssl.CERT_REQUIRED
    context.set_ciphers(SDIS_CIPHER + (":@SECLEVEL=1" if legacy_tls else ""))
    if legacy_tls:
        # Explicit compatibility choice; firmware TLS version remains unproven.
        context.minimum_version = ssl.TLSVersion.TLSv1
    return context


class PacketIO:
    def __init__(self, reader, writer, max_payload=DEFAULT_MAX_PAYLOAD_BYTES):
        self.reader = reader
        self.writer = writer
        self.max_payload = max_payload
        self.send_lock = asyncio.Lock()

    async def send(self, payload):
        async with self.send_lock:
            self.writer.write(frame(payload))
            await self.writer.drain()

    async def recv(self):
        try:
            header = await self.reader.readexactly(PACKET_LENGTH.size)
            length = PACKET_LENGTH.unpack(header)[0]
            if not MESSAGE_TYPE_BYTES <= length <= self.max_payload:
                raise ValueError("COMM payload length exceeds transport policy")
            return await self.reader.readexactly(length)
        except asyncio.IncompleteReadError as error:
            raise ConnectionError("COMM EOF or truncated frame") from error

    async def close(self):
        self.writer.close()
        try:
            await asyncio.wait_for(self.writer.wait_closed(), CLOSE_TIMEOUT_SECONDS)
        except (OSError, asyncio.TimeoutError):
            pass


async def open_tls(endpoint, context):
    reader, writer = await asyncio.wait_for(asyncio.open_connection(
        endpoint.host, endpoint.port, ssl=context, server_hostname=endpoint.server_name),
        CONNECT_TIMEOUT_SECONDS)
    io = PacketIO(reader, writer)
    pin = getattr(context, "sdis_server_cert_sha256", None)
    if pin is not None:
        try:
            peer_cert = writer.get_extra_info("ssl_object").getpeercert(binary_form=True)
            actual = hashlib.sha256(peer_cert).hexdigest()
            if not hmac.compare_digest(actual, pin):
                raise ssl.SSLCertVerificationError("HU certificate SHA256 pin mismatch")
        except BaseException:
            await io.close()
            raise
    return io
