"""Offline wireless iAP2 control prototype; no Bluetooth/HU/network access.

CSM formats: xcertplay 8885cbaac72eba1c0882b8ecc5b9a5f6c7126950.
This layer consumes complete CSM messages, not RFCOMM or iAP2 link packets.
Identification, MFi, subscriptions and a real receiver belong to adapters.
"""
from dataclasses import dataclass, field
import ipaddress
import struct


# Mirrors src/common/iap2/iap2_control_codec.h; wire conformance is tested across C/Python.
IAP2_CONTROL_WIFI_REQUEST = 0x5702
IAP2_CONTROL_WIFI_RESPONSE = 0x5703
IAP2_CONTROL_CARPLAY_AVAILABILITY = 0x4300
IAP2_CONTROL_CARPLAY_START = 0x4301
IAP2_CONTROL_WIRELESS_AVAILABILITY = 0x4e0d
IAP2_CONTROL_TRANSPORT_NOTIFICATION = 0x4e0e
IAP2_CONTROL_TRANSPORT_BLUETOOTH = 0
IAP2_CONTROL_TRANSPORT_USB = 1
IAP2_CONTROL_AVAILABILITY_WIRELESS_GROUP = 1
IAP2_CONTROL_WIRELESS_AVAILABLE = 0
IAP2_CONTROL_CARPLAY_AVAILABLE = 0
IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER = 1
IAP2_CONTROL_FALSE = 0
IAP2_CONTROL_TRUE = 1
IAP2_CONTROL_PARSE_FIELDS = 16
IAP2_CONTROL_STRING_MAX_BYTES = 256
IAP2_CONTROL_WIFI_SSID = 1
IAP2_CONTROL_WIFI_PASSPHRASE = 2
IAP2_CONTROL_WIFI_SECURITY = 3
IAP2_CONTROL_WIFI_CHANNEL = 4
IAP2_CONTROL_START_WIRELESS = 1
IAP2_CONTROL_START_PORT = 2
IAP2_CONTROL_START_DEVICE_ID = 3
IAP2_CONTROL_START_PUBLIC_KEY = 4
IAP2_CONTROL_START_SOURCE_VERSION = 5
IAP2_CONTROL_WIRELESS_SSID = 0
IAP2_CONTROL_WIRELESS_PASSPHRASE = 1
IAP2_CONTROL_WIRELESS_CHANNEL = 2
IAP2_CONTROL_WIRELESS_ADDRESS = 3
IAP2_CONTROL_WIRELESS_SECURITY = 4
IAP2_CONTROL_SECURITY_WPA_WPA2 = 2
IAP2_CONTROL_CSM_HEADER_BYTES = 6
IAP2_CONTROL_TLV_HEADER_BYTES = 4
IAP2_CONTROL_SSID_MAX_BYTES = 32
IAP2_CONTROL_PASSPHRASE_MIN_BYTES = 8
IAP2_CONTROL_PASSPHRASE_MAX_BYTES = 63


class ProtocolError(ValueError):
    pass


def tlv(tag, value):
    if not 0 <= tag <= 65535 or len(value) > 65535 - IAP2_CONTROL_TLV_HEADER_BYTES:
        raise ProtocolError('TLV out of range')
    return struct.pack('>HH', len(value) + IAP2_CONTROL_TLV_HEADER_BYTES, tag) + value


def parameters(data):
    result = {}
    offset = 0
    while offset < len(data):
        if len(data) - offset < IAP2_CONTROL_TLV_HEADER_BYTES:
            raise ProtocolError('Truncated TLV header')
        size, tag = struct.unpack_from('>HH', data, offset)
        if size < IAP2_CONTROL_TLV_HEADER_BYTES or size > len(data) - offset:
            raise ProtocolError('Invalid TLV size')
        if tag in result:
            raise ProtocolError('Duplicate singleton parameter')
        result[tag] = data[offset + IAP2_CONTROL_TLV_HEADER_BYTES:offset + size]
        offset += size
    return result


def cstring(value):
    if not isinstance(value, str) or not value or '\0' in value:
        raise ProtocolError('Invalid text field')
    return value.encode('utf-8') + b'\0'


def read_string(value):
    if not value or value[-1:] != b'\0' or b'\0' in value[:-1]:
        raise ProtocolError('Invalid string termination')
    try:
        return value[:-1].decode('utf-8')
    except UnicodeDecodeError:
        raise ProtocolError('Invalid UTF-8') from None


def boolean(value):
    if value not in (b'\0', b'\1'):
        raise ProtocolError('Availability must be one byte, zero or one')
    return value == b'\1'


def frame(message_id, body=b''):
    if not 0 <= message_id <= 65535 or len(body) > 65535 - IAP2_CONTROL_CSM_HEADER_BYTES:
        raise ProtocolError('CSM out of range')
    return b'@@' + struct.pack('>HH', len(body) + IAP2_CONTROL_CSM_HEADER_BYTES, message_id) + body


def decode(data):
    if len(data) < IAP2_CONTROL_CSM_HEADER_BYTES or data[:2] != b'@@':
        raise ProtocolError('Invalid CSM header')
    size, message_id = struct.unpack_from('>HH', data, 2)
    if size != len(data):
        raise ProtocolError('Invalid CSM size')
    return message_id, data[IAP2_CONTROL_CSM_HEADER_BYTES:]


class Decoder:
    """Bounded stream assembly after the link layer has removed its framing.

    Corruption is terminal until reset; no speculative sync scanning inside
    credential-bearing messages. Feed chunks at most 65535 bytes long.
    """
    def __init__(self):
        self.buffer = bytearray()
        self.failed = False

    def feed(self, chunk):
        if self.failed:
            raise ProtocolError('Decoder requires reset')
        if len(chunk) > 65535:
            self.failed = True
            self.buffer.clear()
            raise ProtocolError('Input chunk too large')
        self.buffer.extend(chunk)
        out = []
        try:
            while len(self.buffer) >= IAP2_CONTROL_CSM_HEADER_BYTES:
                if self.buffer[:2] != b'@@':
                    raise ProtocolError('Invalid CSM sync')
                size = struct.unpack_from('>H', self.buffer, 2)[0]
                if size < IAP2_CONTROL_CSM_HEADER_BYTES:
                    raise ProtocolError('Invalid CSM size')
                if len(self.buffer) < size:
                    break
                out.append(bytes(self.buffer[:size]))
                del self.buffer[:size]
        except ProtocolError:
            self.failed = True
            self.buffer.clear()
            raise
        return out


@dataclass(frozen=True, repr=False)
class Endpoint:
    # Deliberately no dataclass repr: this object contains AP credentials.
    ssid: str
    passphrase: str
    channel: int
    addresses: tuple
    port: int
    device_id: str
    public_key: str
    source_version: str

    def __post_init__(self):
        for value in (self.ssid, self.passphrase, self.device_id,
                      self.public_key, self.source_version):
            cstring(value)
        if len(self.ssid.encode('utf-8')) > IAP2_CONTROL_SSID_MAX_BYTES:
            raise ProtocolError('SSID too long')
        if (not self.passphrase.isascii() or
                not IAP2_CONTROL_PASSPHRASE_MIN_BYTES <= len(self.passphrase) <= IAP2_CONTROL_PASSPHRASE_MAX_BYTES):
            raise ProtocolError('Prototype requires WPA/WPA2 ASCII passphrase')
        if not 1 <= self.channel <= 255 or not 1 <= self.port <= 65535:
            raise ProtocolError('Invalid channel or port')
        object.__setattr__(self, 'addresses', tuple(self.addresses))
        if not self.addresses:
            raise ProtocolError('Receiver address required')
        for address in self.addresses:
            try:
                parsed = ipaddress.ip_address(address)
            except ValueError:
                raise ProtocolError('Invalid receiver address') from None
            if parsed.is_unspecified or parsed.is_multicast or parsed.is_loopback:
                raise ProtocolError('Receiver address is not a unicast AP endpoint')
        # Reject overflow before processing any session events.
        self.wifi_frame()
        self.start_frame()

    def wifi_frame(self):
        return frame(IAP2_CONTROL_WIFI_RESPONSE, tlv(IAP2_CONTROL_WIFI_SSID, cstring(self.ssid)) +
                     tlv(IAP2_CONTROL_WIFI_PASSPHRASE, cstring(self.passphrase)) +
                     tlv(IAP2_CONTROL_WIFI_SECURITY, bytes([IAP2_CONTROL_SECURITY_WPA_WPA2])) +
                     tlv(IAP2_CONTROL_WIFI_CHANNEL, bytes([self.channel])))

    def start_frame(self):
        wireless = (tlv(IAP2_CONTROL_WIRELESS_SSID, cstring(self.ssid)) +
                    tlv(IAP2_CONTROL_WIRELESS_PASSPHRASE, cstring(self.passphrase)) +
                    tlv(IAP2_CONTROL_WIRELESS_CHANNEL, bytes([self.channel])) +
                    b''.join(tlv(IAP2_CONTROL_WIRELESS_ADDRESS, cstring(a)) for a in self.addresses) +
                    tlv(IAP2_CONTROL_WIRELESS_SECURITY, bytes([IAP2_CONTROL_SECURITY_WPA_WPA2])))
        return frame(IAP2_CONTROL_CARPLAY_START, tlv(IAP2_CONTROL_START_WIRELESS, wireless) +
                     tlv(IAP2_CONTROL_START_PORT, struct.pack('>I', self.port)) +
                     tlv(IAP2_CONTROL_START_DEVICE_ID, cstring(self.device_id)) +
                     tlv(IAP2_CONTROL_START_PUBLIC_KEY, cstring(self.public_key)) +
                     tlv(IAP2_CONTROL_START_SOURCE_VERSION, cstring(self.source_version)))


@dataclass(frozen=True)
class ReceiverReady:
    """Adapter assertion, NOT a check that a socket implements AirPlay.

    One token per receiver lifetime, including its Bonjour identity. Revoke
    it with set_receiver(None) when that lifetime ends. Demo uses fake data.
    """
    token: str
    endpoint: Endpoint = field(repr=False)

    def __post_init__(self):
        if not self.token:
            raise ProtocolError('Receiver lifetime token required')


@dataclass(frozen=True)
class Outbound:
    epoch: int
    revision: int
    receiver_token: str
    wire: bytes = field(repr=False)

    def summary(self):
        message_id, _ = decode(self.wire)
        return {'id': '%04x' % message_id, 'bytes': len(self.wire),
                'epoch': self.epoch}


class Control:
    """Single-threaded state machine; returned output is generated, not sent.

    Call open() for each new identified link lifetime. A trusted adapter must
    attest Identify/MFi/subscriptions via authorize(), not infer them from a
    lone AA05 packet. Recheck can_send() immediately before adapter writes.
    """
    def __init__(self):
        self.epoch = 0
        self.revision = 0
        self.receiver = None
        self.opened = False
        self.authorized = False
        self._clear()

    def _clear(self):
        self.pre_wifi = self.post_wifi = self.starts = 0
        self.transport_seen = False
        self.wireless_available = None
        self.identifiers = {}

    def open(self):
        self.epoch += 1
        self.opened = True
        self.authorized = False
        self._clear()
        return self.epoch

    def close(self):
        self.opened = self.authorized = False
        self._clear()
        # Receiver remains alive: Bluetooth close is not WLAN session close.

    def authorize(self, epoch, *, identified, authenticated, subscribed):
        if epoch != self.epoch or not self.opened:
            raise ProtocolError('Stale control authorization')
        self.revision += 1
        self.authorized = bool(identified and authenticated and subscribed)

    def set_receiver(self, receiver):
        if (receiver is not None and self.receiver is not None and
                receiver.token == self.receiver.token and receiver != self.receiver):
            raise ProtocolError('Changed endpoint requires a new lifetime token')
        self.revision += 1
        self.receiver = receiver

    def can_send(self, output):
        return bool(self.opened and self.authorized and self.receiver and
                    output.epoch == self.epoch and
                    output.revision == self.revision and
                    output.receiver_token == self.receiver.token)

    def receive(self, epoch, wire):
        if epoch != self.epoch or not self.opened:
            raise ProtocolError('Stale control input')
        message_id, body = decode(wire)
        if message_id == 0x1d03:
            self.close()
            return []
        if not self.authorized:
            return []
        # Parse before mutating state. Unknown message bodies belong to adapters.
        if message_id not in (IAP2_CONTROL_WIFI_REQUEST, IAP2_CONTROL_CARPLAY_AVAILABILITY,
                              IAP2_CONTROL_WIRELESS_AVAILABILITY, IAP2_CONTROL_TRANSPORT_NOTIFICATION):
            return []
        fields = parameters(body)
        if message_id == IAP2_CONTROL_WIRELESS_AVAILABILITY:
            if 0 not in fields:
                raise ProtocolError('Missing wireless availability')
            self.wireless_available = boolean(fields[0])
            if not self.wireless_available:
                self.revision += 1
            return []
        if message_id == IAP2_CONTROL_TRANSPORT_NOTIFICATION:
            identifiers = {tag: read_string(fields[tag]) for tag in (IAP2_CONTROL_TRANSPORT_BLUETOOTH, IAP2_CONTROL_TRANSPORT_USB)
                           if tag in fields}
            if not identifiers or not all(identifiers.values()):
                raise ProtocolError('Missing transport identifiers')
            if any(tag in self.identifiers and self.identifiers[tag] != value
                   for tag, value in identifiers.items()):
                raise ProtocolError('Transport identifier changed within epoch')
            self.identifiers.update(identifiers)
            self.transport_seen = True
        if message_id == IAP2_CONTROL_CARPLAY_AVAILABILITY:
            wireless = parameters(fields[1]) if 1 in fields else {}
            if IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER in wireless:
                read_string(wireless[IAP2_CONTROL_CARPLAY_BLUETOOTH_IDENTIFIER])
            available = (boolean(wireless[IAP2_CONTROL_CARPLAY_AVAILABLE])
                         if IAP2_CONTROL_CARPLAY_AVAILABLE in wireless else False)
            if not available:
                self.revision += 1
                return []
        if not self.receiver:
            return []
        if message_id == IAP2_CONTROL_CARPLAY_AVAILABILITY:
            if self.starts >= 1 or self.wireless_available is False:
                return []
            self.starts += 1
            wire = self.receiver.endpoint.start_frame()
        else:
            name, limit = ('post_wifi', 2) if self.transport_seen else ('pre_wifi', 5)
            count = getattr(self, name)
            if count >= limit:
                return []
            setattr(self, name, count + 1)
            wire = self.receiver.endpoint.wifi_frame()
        return [Outbound(self.epoch, self.revision, self.receiver.token, wire)]
