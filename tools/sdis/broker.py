"""Offline broker v4 IDL subset used by P5092 COMM protocol v5."""

from dataclasses import dataclass
from enum import IntEnum
import struct
from uuid import UUID

from .comm import UUID_BYTES


BROKER_SERVICE_HANDLE = 0
BROKER_UUID = "8d4f7cec-be0c-49b7-b1b6-1e3e4c26b847"
BROKER_INTERFACE_KEY = "8935d19b-313a-5d23-bf1f-64bc869ad5a7"
AGENT_UUID = "78a07e56-255a-4309-8bde-b1e1c73bc71c"
AGENT_INTERFACE_KEY = "299585a3-5e89-5854-a716-dafd54af2e50"
OPTIONAL_PRESENT = 0x00
OPTIONAL_NULL = 0xFF
BYTE = struct.Struct(">B")
UINT16 = struct.Struct(">H")
UINT32 = struct.Struct(">I")
INT32 = struct.Struct(">i")
# Host decoder policy, not an IDL array limit.
DEFAULT_MAX_EVENTS = 8192


class BrokerMethod(IntEnum):
    ANNOUNCE = 0
    LOOKUP_SERVICE = 1
    REGISTER_SERVICE = 2
    UNREGISTER_SERVICE = 3


class AgentMethod(IntEnum):
    AGENT_UPDATE = 0
    SERVICE_UPDATE = 2


class ServiceAction(IntEnum):
    REGISTERED = 0
    UNREGISTERED = 1
    NOT_REGISTERED = 2


class ServiceReason(IntEnum):
    NORMAL_OPERATION = 0
    DUPLICATE_INSTANCE_ID = 1
    INVALID_INSTANCE_ID = 2
    CONNECTION_LOST = 3
    INTERFACE_KEY_MISMATCH = 4
    OUT_OF_MEMORY = 5
    SERVICE_NOT_AVAILABLE = 6
    FACTORY_NOT_FOUND = 7
    ID_POOL_EXHAUSTED = 8
    OBJECT_IS_DEAD = 9
    PROXY_IS_INVALID = 10
    INVALID_AGENT_ID = 11
    AGENT_IN_SHUTDOWN = 12
    INTERNAL_ERROR = 13


@dataclass(frozen=True)
class InstanceID:
    uuid: str | None
    handle: int
    key: str | None


class Reader:
    def __init__(self, data):
        self.data = data
        self.offset = 0

    def take(self, length):
        end = self.offset + length
        if length < 0 or end > len(self.data):
            raise ValueError("Truncated broker IDL payload")
        result = self.data[self.offset:end]
        self.offset = end
        return result

    def number(self, layout):
        return layout.unpack(self.take(layout.size))[0]

    def absent(self):
        # Firmware getBool accepts a nonzero true; canonical output is 0xff.
        return self.number(BYTE) != OPTIONAL_PRESENT

    def finish(self):
        if self.offset != len(self.data):
            raise ValueError("Trailing broker IDL payload")


def optional_uuid(value):
    if value is None:
        return BYTE.pack(OPTIONAL_NULL)
    return (BYTE.pack(OPTIONAL_PRESENT) + BYTE.pack(OPTIONAL_PRESENT) +
            INT32.pack(UUID_BYTES) + UUID(value).bytes)


def read_uuid(reader):
    if reader.absent():
        return None
    if reader.absent():
        raise ValueError("UUID blob with null bytes is outside supported subset")
    length = reader.number(INT32)
    if length != UUID_BYTES:
        raise ValueError("Expected 16 UUID bytes")
    return str(UUID(bytes=reader.take(length)))


def optional_instance(instance):
    if instance is None:
        return BYTE.pack(OPTIONAL_NULL)
    return (BYTE.pack(OPTIONAL_PRESENT) + optional_uuid(instance.uuid) +
            UINT32.pack(instance.handle) + optional_uuid(instance.key))


def read_instance(reader):
    if reader.absent():
        return None
    return InstanceID(read_uuid(reader), reader.number(UINT32), read_uuid(reader))


def announce_payload(agent_id):
    return optional_instance(InstanceID(AGENT_UUID, agent_id, AGENT_INTERFACE_KEY))


def service_request_payload(instance, agent_id):
    # lookup caller_id and register/unregister home_agent_id have same layout.
    return optional_instance(instance) + UINT16.pack(agent_id)


def read_event_array(data, decode_event, max_events):
    reader = Reader(data)
    if reader.absent():
        result = None
    else:
        count = reader.number(INT32)
        if not 0 <= count <= max_events:
            raise ValueError("Invalid or policy-exceeding event count")
        result = [None if reader.absent() else decode_event(reader) for _ in range(count)]
    reader.finish()
    return result


def decode_service_updates(data, max_events=DEFAULT_MAX_EVENTS):
    def event(reader):
        return {"action": reader.number(INT32), "reason": reader.number(INT32),
                "instance": read_instance(reader), "home_agent_id": reader.number(UINT16)}
    return read_event_array(data, event, max_events)


def decode_agent_updates(data, max_events=DEFAULT_MAX_EVENTS):
    def event(reader):
        return {"agent_id": reader.number(UINT16), "agent_epoch": reader.number(UINT16)}
    return read_event_array(data, event, max_events)
