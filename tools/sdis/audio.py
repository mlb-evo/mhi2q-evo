"""Audio observation subset; no audio routing, volume or A2LS requests."""

from enum import IntEnum

from .broker import BYTE, INT32, Reader
from .comm import call_method_message
from .hmisync import WIRE_BOOL_FALSE


AUDIO_UUID = "0f18f39e-8ba2-4652-9298-39ffbea5b9fe"
AUDIO_INTERFACE_KEY = "f10bdb8c-3351-5035-a073-26fb210dd987"
AUDIO_REPLY_UUID = "cd52f5cc-371d-43de-8bc4-c3df1c55f44a"
AUDIO_REPLY_INTERFACE_KEY = "0c5e00e4-2cbf-5dfc-acd3-5499fe013c7f"
DEFAULT_AUDIO_HANDLE = 0


class AudioMethod(IntEnum):
    SET_NOTIFICATION_ALL = 9


class AudioReplyMethod(IntEnum):
    ASI_VERSION = 13
    REQUEST_IDS = 20
    REPLY_IDS = 19

    UPDATE_AUDIO_CONTEXT = 14
    UPDATE_FRONT_AUDIO_CONTEXT = 15
    UPDATE_AUDIBLE_STATE = 24


class AudioContext(IntEnum):
    NONE = 0
    A2LS = 1
    RADIO = 2
    MEDIA = 3
    TV = 4


class AudioState(IntEnum):
    IN_CHANGE = 0
    READY = 1
    A2LS_PENDING = 2


class AudibleState(IntEnum):
    AUDIBLE = 0
    NAV_ANNOUNCEMENT = 1
    CALL = 2
    SDS = 4
    TA = 8
    APS = 16
    STANDBY = 32
    OTHER = 1048576


def audio_notification_message(connected_stub_id):
    return call_method_message(connected_stub_id, AudioMethod.SET_NOTIFICATION_ALL, b"")


def decode_audio_callback(method_id, arguments):
    reader = Reader(arguments)
    if method_id in (AudioReplyMethod.UPDATE_AUDIO_CONTEXT,
                     AudioReplyMethod.UPDATE_FRONT_AUDIO_CONTEXT):
        state = None if reader.absent() else {
            "audio_context": reader.number(INT32),
            "audio_state": reader.number(INT32),
        }
        result = {"context_state": state}
    elif method_id == AudioReplyMethod.UPDATE_AUDIBLE_STATE:
        result = {"audible_state": reader.number(INT32)}
    else:
        raise ValueError("Audio callback outside supported observation subset")
    result["is_valid"] = reader.number(BYTE) != WIRE_BOOL_FALSE
    reader.finish()
    return result
