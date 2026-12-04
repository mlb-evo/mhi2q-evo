"""Confirmed MasterControl identity, subscription and lock/block wire subset.

No lock changes, app launches or factory-reset execution. Callers retain unknown
enum values/bits and must handle is_valid before applying state to their UI.
"""

from enum import IntEnum, IntFlag

from .broker import BYTE, INT32, Reader
from .comm import call_method_message
from .hmisync import WIRE_BOOL_FALSE


MASTER_CONTROL_UUID = "bacc7eeb-475f-4a14-ad22-d3b237ca4c1b"
MASTER_CONTROL_INTERFACE_KEY = "5e04952b-b55c-5075-a09b-d930bfab035a"
MASTER_CONTROL_REPLY_UUID = "02954bb2-63fb-44a0-b50d-cb235060c4b6"
MASTER_CONTROL_REPLY_INTERFACE_KEY = "e4f36342-c71e-54be-b822-4a56b5d0a9a1"
DEFAULT_MASTER_CONTROL_HANDLE = 0


class MasterControlMethod(IntEnum):
    SET_NOTIFICATION_ALL = 5


class MasterControlReplyMethod(IntEnum):
    FACTORY_RESET = 4
    ASI_VERSION = 8
    REQUEST_IDS = 14
    REPLY_IDS = 13
    HU_VERSION = 10
    VIN = 12

    UPDATE_LOCK_STATE = 11
    UPDATE_BLOCK_STATE = 9


class LockState(IntEnum):
    UNLOCKED = 0
    LOCKED = 1
    LOCKED_ALLOW_CLIMATE = 2


class BlockState(IntFlag):
    UNBLOCKED = 0
    BLOCKED = 1
    BLOCK_A2LS = 2
    BLOCK_ENTERTAINMENT_SOURCES = 4
    BLOCK_NAVIGATION = 8
    BLOCK_CLIMATE = 16
    BLOCK_SPORT_CHRONO = 32


def master_control_notification_message(connected_stub_id):
    return call_method_message(connected_stub_id,
                               MasterControlMethod.SET_NOTIFICATION_ALL, b"")


def decode_master_control_callback(method_id, arguments):
    if method_id not in (MasterControlReplyMethod.UPDATE_LOCK_STATE,
                         MasterControlReplyMethod.UPDATE_BLOCK_STATE):
        raise ValueError("MasterControl callback outside supported lock/block subset")
    reader = Reader(arguments)
    value = reader.number(INT32)
    valid = reader.number(BYTE) != WIRE_BOOL_FALSE
    reader.finish()
    field = "lock_state" if method_id == MasterControlReplyMethod.UPDATE_LOCK_STATE else "block_state"
    return {field: value, "is_valid": valid}
