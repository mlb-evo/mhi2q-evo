"""Confirmed HMISync media identity and one command; no slot assumptions."""

from enum import IntEnum
import struct

from .broker import BYTE, INT32, OPTIONAL_NULL, OPTIONAL_PRESENT, Reader
from .comm import call_method_message


MEDIA_UUID = "848d4459-b390-4cdf-b374-6d4783690a1b"
MEDIA_INTERFACE_KEY = "ec49cac0-e751-57fe-b753-0d3e4dc75d6e"
MEDIA_REPLY_UUID = "d4078ff5-09f8-41d6-bc52-9680f105aea0"
MEDIA_REPLY_INTERFACE_KEY = "bfc935bd-08a4-581a-85b9-c997454d068b"
INSTANCE_UUID = "ec3859ab-0660-4557-8339-69dc874fe86b"
INSTANCE_INTERFACE_KEY = "b0085475-d550-520a-8dc6-1d1e3293432f"
INSTANCE_REPLY_UUID = "33835c21-9cd6-4b66-a078-9209b43a1b61"
INSTANCE_REPLY_INTERFACE_KEY = "15181a2f-42ba-55da-a0d1-172a25018685"
STRING_ENCODING_UTF8 = 0
WIRE_BOOL_FALSE = 0x00
STRING_HEADER = struct.Struct(">Bh")
MAX_STRING_UNITS = 0x7FFF
# P5092 InstanceDataContainer.prepare defaults; not DHCP/left-right slot IDs.
DEFAULT_INSTANCE_SERVICE_HANDLE = 0
DEFAULT_MEDIA_SERVICE_HANDLE = 0


class MediaMethod(IntEnum):
    PAUSE = 6
    SET_NOTIFICATION_ALL = 14


class MediaReplyMethod(IntEnum):
    ASI_VERSION = 21
    REQUEST_IDS = 32
    REPLY_IDS = 31

    UPDATE_PLAYBACK_STATE = 27
    INDICATION_CMD_BLOCKED = 35
    UPDATE_PLAYBACK_POSSIBLE = 37


class PlaybackState(IntEnum):
    PLAYING = 0
    PAUSED = 1
    SEEK_FORWARD = 2
    SEEK_BACKWARD = 3
    STOPPED = 4
    NOT_READY = 5
    PLAYING_MENU = 6


class PlaybackPossible(IntEnum):
    OK = 0
    GENERIC_REASON = -1


CMD_BLOCKED_NONE = 0


class InstanceMethod(IntEnum):
    REQUEST_INSTANCE_ID = 3


class InstanceReplyMethod(IntEnum):
    ASI_VERSION = 8
    REQUEST_IDS = 10
    REPLY_IDS = 9

    RESPONSE_INSTANCE_ID = 4


class InstanceResult(IntEnum):
    SUCCESS = 0
    ASI_NOT_FOUND = 1
    INSTANCE_UNAVAILABLE = 2  # Both uncoded ASI and dedicated pool exhaustion.


def optional_string(value):
    if value is None:
        return BYTE.pack(OPTIONAL_NULL)
    encoded = value.encode("utf-8")
    if len(encoded) > MAX_STRING_UNITS:
        raise ValueError("String exceeds firmware UTF-8 length limit")
    return (BYTE.pack(OPTIONAL_PRESENT) +
            STRING_HEADER.pack(STRING_ENCODING_UTF8, len(encoded)) + encoded)


def read_optional_string(reader):
    if reader.absent():
        return None
    encoding, length = STRING_HEADER.unpack(reader.take(STRING_HEADER.size))
    if encoding != STRING_ENCODING_UTF8:
        raise ValueError("String encoding outside supported UTF-8 subset")
    if length < 0:
        raise ValueError("Negative string length")
    return reader.take(length).decode("utf-8")


def request_instance_message(connected_instance_stub_id, asi_id, device_id):
    """Stock application passes its service UUID and Android Build.SERIAL."""
    return call_method_message(connected_instance_stub_id,
                               InstanceMethod.REQUEST_INSTANCE_ID,
                               optional_string(asi_id) + optional_string(device_id))


def decode_instance_response(arguments):
    """Arguments of responseInstanceId on the connected reply-service stub."""
    reader = Reader(arguments)
    result = {
        "asi_id": read_optional_string(reader),
        "device_id": read_optional_string(reader),
        "instance_id": reader.number(INT32),
        "result_code": reader.number(INT32),
    }
    reader.finish()
    return result


def decode_media_callback(method_id, arguments):
    """Decode selected scalar callbacks; preserve unknown values and validity.

    PlaybackPossible.OK does not establish that a control command is permitted.
    No callback here is a success acknowledgement of a preceding request.
    """
    reader = Reader(arguments)
    if method_id == MediaReplyMethod.INDICATION_CMD_BLOCKED:
        result = {"reason": reader.number(INT32)}
    elif method_id in (MediaReplyMethod.UPDATE_PLAYBACK_STATE,
                       MediaReplyMethod.UPDATE_PLAYBACK_POSSIBLE):
        value = reader.number(INT32)
        # Firmware getBool accepts every nonzero byte as true.
        valid = reader.number(BYTE) != WIRE_BOOL_FALSE
        field = "state" if method_id == MediaReplyMethod.UPDATE_PLAYBACK_STATE else "possible"
        result = {field: value, "is_valid": valid}
    else:
        raise ValueError("Media callback outside supported scalar subset")
    reader.finish()
    return result


def pause_message(connected_media_stub_id):
    return call_method_message(connected_media_stub_id, MediaMethod.PAUSE, b"")


def media_notification_message(connected_media_stub_id):
    return call_method_message(connected_media_stub_id, MediaMethod.SET_NOTIFICATION_ALL, b"")
