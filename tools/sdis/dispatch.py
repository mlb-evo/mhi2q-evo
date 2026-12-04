"""Notification dispatch for the prototype, without applying device actions."""

from .audio import AudioReplyMethod, decode_audio_callback
from .broker import BYTE, INT32, Reader, DEFAULT_MAX_EVENTS, UINT16
from .hmisync import (WIRE_BOOL_FALSE, InstanceReplyMethod, MediaReplyMethod, decode_instance_response,
                      decode_media_callback, read_optional_string)
from .master_control import MasterControlReplyMethod, decode_master_control_callback


# Per-interface method namespaces, verified in original reply-service switches.
METADATA_ENUMS = {"instance": InstanceReplyMethod, "media": MediaReplyMethod,
                  "master_control": MasterControlReplyMethod, "audio": AudioReplyMethod}
METADATA_IDS = {role: {getattr(enum, name.upper()): name
                       for name in ("asi_version", "request_ids", "reply_ids")}
                for role, enum in METADATA_ENUMS.items()}
METADATA_IDS["master_control"].update({MasterControlReplyMethod.HU_VERSION: "hu_version",
                                      MasterControlReplyMethod.VIN: "vin"})
METHOD_ID_BYTES = UINT16.size
SUPPORTED_CALLBACKS = {
    "media": {MediaReplyMethod.UPDATE_PLAYBACK_STATE, MediaReplyMethod.INDICATION_CMD_BLOCKED,
              MediaReplyMethod.UPDATE_PLAYBACK_POSSIBLE},
    "master_control": {MasterControlReplyMethod.UPDATE_BLOCK_STATE,
                       MasterControlReplyMethod.UPDATE_LOCK_STATE},
    "audio": {AudioReplyMethod.UPDATE_AUDIO_CONTEXT, AudioReplyMethod.UPDATE_FRONT_AUDIO_CONTEXT,
              AudioReplyMethod.UPDATE_AUDIBLE_STATE},
}


def decode_metadata(name, arguments):
    reader = Reader(arguments)
    if name in ("request_ids", "reply_ids"):
        value = None
        if not reader.absent():
            count = reader.number(INT32)
            if not 0 <= count <= DEFAULT_MAX_EVENTS:
                raise ValueError("Method list exceeds decoder policy")
            value = [int.from_bytes(reader.take(METHOD_ID_BYTES), "big") for _ in range(count)]
    else:
        value = read_optional_string(reader)
    valid = reader.number(BYTE) != WIRE_BOOL_FALSE
    reader.finish()
    # VIN is personal data; do not write it to runtime stdout/event logs.
    if name == "vin":
        value = "received" if value is not None else None
    return {name: value, "is_valid": valid}


def decode_notification(role, method_id, arguments):
    metadata = METADATA_IDS[role].get(method_id)
    if metadata:
        return decode_metadata(metadata, arguments)
    if role == "instance" and method_id == InstanceReplyMethod.RESPONSE_INSTANCE_ID:
        return decode_instance_response(arguments)
    if role == "master_control" and method_id == MasterControlReplyMethod.FACTORY_RESET:
        if arguments:
            raise ValueError("Factory-reset notification must have no arguments")
        return {"factory_reset_notification": True}
    decoders = {"media": decode_media_callback,
                "master_control": decode_master_control_callback,
                "audio": decode_audio_callback}
    if method_id in SUPPORTED_CALLBACKS.get(role, set()):
        return decoders[role](method_id, arguments)
    return {"unsupported_callback": True, "argument_bytes": len(arguments)}
