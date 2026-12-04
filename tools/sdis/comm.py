"""Offline P5092 COMM v5 framing and selected message codecs.

No sockets or device access. This is not a broker/service registration client.
Source evidence and bounds: unpublished research note p5092-sdis-comm-bootstrap.md.
"""

from enum import IntEnum
import struct
from uuid import UUID


PROTOCOL_V5 = 5
DYNAMIC_AGENT_ID_BIT = 0x8000
AGENT_ID_VALUE_MASK = 0x7FFF
INVALID_OBJECT_ID = 0xFFFF  # Java short -1: no proxy/stub in firmware pools.
REPLY_HANDLE_DYNAMIC_BIT = 0x80000000
REPLY_HANDLE_AGENT_SHIFT = 16
REPLY_HANDLE_LOCAL_MASK = 0xFFFF
PACKET_LENGTH = struct.Struct(">I")
MESSAGE_TYPE_BYTES = struct.calcsize("B")
AGENT_ID_BYTES = struct.calcsize(">H")
AGENT_EPOCH_BYTES = AGENT_ID_BYTES
FEATURE_BYTES = MESSAGE_TYPE_BYTES
UUID_BYTES = 16
HANDLE_BYTES = struct.calcsize(">I")
UUID_AND_HANDLE_BYTES = UUID_BYTES + HANDLE_BYTES
UUID_AND_HANDLE_AND_KEY_BYTES = UUID_AND_HANDLE_BYTES + UUID_BYTES
BROKER_ACK_BYTES = (MESSAGE_TYPE_BYTES + AGENT_ID_BYTES +
                    UUID_AND_HANDLE_AND_KEY_BYTES + AGENT_ID_BYTES + AGENT_EPOCH_BYTES)
# Decoder memory policy, not an inferred firmware maximum packet length.
DEFAULT_MAX_PAYLOAD_BYTES = 1024 * 1024
INIT_FIELDS = struct.Struct(">BBHH")
ANNOUNCE_FIELDS = struct.Struct(">BHBH")
SET_FEATURE_FIELDS = struct.Struct(">BB")
RPC_FIELDS = struct.Struct(">BHH")
SINGLE_ID_FIELDS = struct.Struct(">BH")
RR_CREATE_FIELDS = struct.Struct(f">BHH{UUID_BYTES}sI{UUID_BYTES}sIH")
RR_CREATED_FIELDS = struct.Struct(">BHHH")
STUB_FAILED_FIELDS = struct.Struct(">BHB")


class MessageType(IntEnum):
    INIT = 0
    ANNOUNCE_FEATURE = 1
    SET_FEATURE = 2
    CREATE_STUB = 3
    STUB_CREATED = 4
    DESTROY_STUB = 5
    CALL_METHOD = 6
    PROXY_ALIVE = 7
    EXIT = 8
    BROKER_ACK = 9
    DROP = 10
    STUB_FAILED = 11
    CREATE_RRSTUB = 12
    RRSTUB_CREATED = 13
    PING = 14
    HELLO = 16
    REJECT = 17


def frame(payload):
    if not payload:
        raise ValueError("COMM message must have a type byte")
    return PACKET_LENGTH.pack(len(payload)) + payload


class FrameDecoder:
    """Incremental decoder for plaintext bytes obtained after TLS decryption."""
    def __init__(self, max_payload_bytes=DEFAULT_MAX_PAYLOAD_BYTES):
        if max_payload_bytes < MESSAGE_TYPE_BYTES:
            raise ValueError("Invalid decoder memory policy")
        self.max_payload_bytes = max_payload_bytes
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer.extend(data)
        output = []
        while len(self.buffer) >= PACKET_LENGTH.size:
            length = PACKET_LENGTH.unpack_from(self.buffer)[0]
            if not MESSAGE_TYPE_BYTES <= length <= self.max_payload_bytes:
                self.buffer.clear()
                raise ValueError("Invalid or policy-exceeding COMM payload length")
            end = PACKET_LENGTH.size + length
            if len(self.buffer) < end:
                break
            output.append(bytes(self.buffer[PACKET_LENGTH.size:end]))
            del self.buffer[:end]
        return output

    def finish(self):
        if self.buffer:
            raise ValueError("Truncated COMM frame")


def init_message(proposal_id, epoch):
    if not 0 <= proposal_id <= AGENT_ID_VALUE_MASK:
        raise ValueError("Proposal already has dynamic flag or is out of range")
    return INIT_FIELDS.pack(MessageType.INIT, PROTOCOL_V5,
                            proposal_id | DYNAMIC_AGENT_ID_BIT, epoch)


def static_init_message(agent_id, epoch):
    if not 0 <= agent_id <= AGENT_ID_VALUE_MASK:
        raise ValueError("Static agent ID has dynamic bit or is out of range")
    return INIT_FIELDS.pack(MessageType.INIT, PROTOCOL_V5, agent_id, epoch)


def reply_service_handle(agent_id, local_handle):
    if not 0 <= agent_id <= AGENT_ID_VALUE_MASK or not 0 < local_handle <= REPLY_HANDLE_LOCAL_MASK:
        raise ValueError("Invalid agent/local reply handle")
    return REPLY_HANDLE_DYNAMIC_BIT | (agent_id << REPLY_HANDLE_AGENT_SHIFT) | local_handle


def destroy_stub_message(remote_stub_id):
    return SINGLE_ID_FIELDS.pack(MessageType.DESTROY_STUB, remote_stub_id)


def decode_stub_failed(payload):
    if len(payload) != STUB_FAILED_FIELDS.size:
        raise ValueError("Expected STUB_FAILED length")
    kind, proxy, error = STUB_FAILED_FIELDS.unpack(payload)
    if kind != MessageType.STUB_FAILED:
        raise ValueError("Expected STUB_FAILED")
    return {"proxy_id": proxy, "error": error}


def set_feature_message(feature):
    # Echo the peer field; its bit semantics have not been reconstructed.
    return SET_FEATURE_FIELDS.pack(MessageType.SET_FEATURE, feature)


def decode_announce(payload):
    kind, agent_id, feature, epoch = ANNOUNCE_FIELDS.unpack(payload)
    if kind != MessageType.ANNOUNCE_FEATURE:
        raise ValueError("Expected ANNOUNCE_FEATURE")
    return {"agent_id": agent_id, "feature": feature, "epoch": epoch}


def decode_broker_ack(payload):
    if len(payload) != BROKER_ACK_BYTES or payload[0] != MessageType.BROKER_ACK:
        raise ValueError("Expected v4-layout BROKER_ACK")
    offset = MESSAGE_TYPE_BYTES
    broker_id = struct.unpack_from(">H", payload, offset)[0]
    offset += AGENT_ID_BYTES
    uuid = UUID(bytes=payload[offset:offset + UUID_BYTES])
    offset += UUID_BYTES
    handle = struct.unpack_from(">I", payload, offset)[0]
    offset += HANDLE_BYTES
    interface_key = UUID(bytes=payload[offset:offset + UUID_BYTES])
    offset += UUID_BYTES
    assigned_id, assigned_epoch = struct.unpack_from(">HH", payload, offset)
    if assigned_id & DYNAMIC_AGENT_ID_BIT:
        raise ValueError("Broker did not assign a concrete agent ID")
    return {"broker_id": broker_id, "service_uuid": str(uuid), "handle": handle,
            "interface_key": str(interface_key), "assigned_id": assigned_id,
            "assigned_epoch": assigned_epoch}


def create_stub_message(agent_id, proxy_id, service_uuid, handle):
    return (RPC_FIELDS.pack(MessageType.CREATE_STUB, agent_id, proxy_id) +
            UUID(service_uuid).bytes + struct.pack(">I", handle))


def call_method_message(stub_id, method_id, argument_bytes):
    return RPC_FIELDS.pack(MessageType.CALL_METHOD, stub_id, method_id) + argument_bytes


def stub_created_message(proxy_id, stub_id):
    return RPC_FIELDS.pack(MessageType.STUB_CREATED, proxy_id, stub_id)


def proxy_alive_message(stub_id):
    return SINGLE_ID_FIELDS.pack(MessageType.PROXY_ALIVE, stub_id)


def create_rrstub_message(agent_id, proxy_id, reply_stub_id,
                          service_uuid, handle, reply_uuid, reply_handle):
    # Both identities use compact UUID/handle, without interface keys.
    return RR_CREATE_FIELDS.pack(MessageType.CREATE_RRSTUB, agent_id, proxy_id,
                                 UUID(service_uuid).bytes, handle,
                                 UUID(reply_uuid).bytes, reply_handle, reply_stub_id)


def decode_create_rrstub(payload):
    if len(payload) != RR_CREATE_FIELDS.size:
        raise ValueError("Expected CREATE_RRSTUB length")
    kind, agent, proxy, uuid, handle, reply_uuid, reply_handle, stub = RR_CREATE_FIELDS.unpack(payload)
    if kind != MessageType.CREATE_RRSTUB:
        raise ValueError("Expected CREATE_RRSTUB")
    return {"agent_id": agent, "proxy_id": proxy,
            "service_uuid": str(UUID(bytes=uuid)), "handle": handle,
            "reply_uuid": str(UUID(bytes=reply_uuid)), "reply_handle": reply_handle,
            "reply_stub_id": stub}


def rrstub_created_message(proxy_id, request_stub_id, reply_proxy_id):
    return RR_CREATED_FIELDS.pack(MessageType.RRSTUB_CREATED, proxy_id,
                                  request_stub_id, reply_proxy_id)


def decode_rrstub_created(payload):
    if len(payload) != RR_CREATED_FIELDS.size:
        raise ValueError("Expected RRSTUB_CREATED length")
    kind, proxy, stub, reply_proxy = RR_CREATED_FIELDS.unpack(payload)
    if kind != MessageType.RRSTUB_CREATED:
        raise ValueError("Expected RRSTUB_CREATED")
    return {"proxy_id": proxy, "request_stub_id": stub, "reply_proxy_id": reply_proxy}


def decode_create_stub(payload):
    if len(payload) != RPC_FIELDS.size + UUID_AND_HANDLE_BYTES:
        raise ValueError("Expected CREATE_STUB length")
    kind, agent_id, proxy_id = RPC_FIELDS.unpack_from(payload)
    if kind != MessageType.CREATE_STUB:
        raise ValueError("Expected CREATE_STUB")
    offset = RPC_FIELDS.size
    return {"agent_id": agent_id, "proxy_id": proxy_id,
            "service_uuid": str(UUID(bytes=payload[offset:offset + UUID_BYTES])),
            "handle": struct.unpack_from(">I", payload, offset + UUID_BYTES)[0]}


def decode_call_method(payload):
    if len(payload) < RPC_FIELDS.size:
        raise ValueError("Truncated CALL_METHOD")
    kind, stub_id, method_id = RPC_FIELDS.unpack_from(payload)
    if kind != MessageType.CALL_METHOD:
        raise ValueError("Expected CALL_METHOD")
    return stub_id, method_id, payload[RPC_FIELDS.size:]
