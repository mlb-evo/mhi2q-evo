#ifndef CARPLAY_HMI_PLAYBACK_PROTOCOL_H
#define CARPLAY_HMI_PLAYBACK_PROTOCOL_H
/* Private CPHB protocol, big endian; not AirPlay wire values. Mirror PlaybackWire.java.
 * Every command/reply belongs to one TCP connection and nonzero scope.
 * Serial zero is reserved for permission/END and health notifications.
 * INFO replies carry state flags and native milliseconds; other reply tails
 * are zero. Frames are never replayed after reconnect. */
enum {
    CPP_SCOPE_OFFSET = 0,
    CPP_SERIAL_OFFSET = 8,
    CPP_OPCODE_OFFSET = 16,
    CPP_VALUE_OFFSET = 20,
    CPP_TEXT_OFFSET = 24,
    CPP_REQUEST_BYTES = 24,
    CPP_REPLY_BYTES = 32,
    CPP_STATE_OFFSET = 20,
    CPP_POSITION_OFFSET = 24,
    CPP_DURATION_OFFSET = 28,
    CPP_STATE_READY = 1,
    CPP_STATE_PLAYING = 2,
    CPP_STATE_POSITION = 4,
    CPP_STATE_DURATION = 8,
    CPP_STATE_MASK = CPP_STATE_READY | CPP_STATE_PLAYING | CPP_STATE_POSITION | CPP_STATE_DURATION,
    CPP_STATUS_OFFSET = 16,
    CPP_URL_LIMIT = 4096,
    CPP_MILLIS_PER_SECOND = 1000,
    CPP_OPEN = 1,
    CPP_PERMISSION = 2,
    CPP_PREPARE = 3,
    CPP_PLAY = 4,
    CPP_PAUSE = 5,
    CPP_SEEK = 6,
    CPP_STOP = 7,
    CPP_END = 8,
    CPP_INFO = 9,
    CPP_REQUEST_UI = 10,
    /* EVENT: scope, PREPARE serial (item epoch), kind, value, zero tail. */
    CPP_EVENT_PLAYING = 1,
    CPP_EVENT_PAUSED = 2,
    CPP_EVENT_ERROR = 3,
    CPP_OK = 0,
    CPP_UNAVAILABLE = 1,
    CPP_INVALID = 2,
    CPP_FORBIDDEN = 3
};
/* Local scheduling policy, milliseconds. */
enum { CPP_HEARTBEAT_MS = 250, CPP_LEASE_MS = 1000, CPP_ACK_TIMEOUT_MS = 6500 };
#endif
