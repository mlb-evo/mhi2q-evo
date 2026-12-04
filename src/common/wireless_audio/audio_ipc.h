#ifndef AUDIO_IPC_H
#define AUDIO_IPC_H
#include "wireless_audio_codec.h"
#include "buffered_audio.h"
#include "../airplay/stream.h"
#include "../net/address.h"
/* Private same-machine datagrams; explicit fixed-width layout, no pointers.
 * The connected socketpair carries control and a stream-derived key only.
 * Audio datagrams never cross IPC; the pairing secret remains in the parent. */
#define WAI_MAGIC 0x57414931u
#define WAI_VERSION 15u
#define WAI_TICK_MS 5u
#define WAI_PREPARE_MS 5000u
#define WAI_DRIVER_PREPARE_MS 5000u
#define WAI_LIVENESS_MS 3000u
#define WAI_CLOSE_MS 1000u
#define WAI_STATUS_MS 250u
#define WAI_KERNEL_SLOTS 8u
#define WAI_PCM_SLOTS 16u
#define WAI_START_FRAMES 5u
#define WAI_WRITE_ATTEMPTS_PER_TICK 8u
#define WAI_DRIVER_STALL_MS 2000u
#define WAI_TIMESTAMP_HALF WAC_TIMESTAMP_HALF
#define WAI_TIMESTAMP_MODULUS WAC_TIMESTAMP_MODULUS
#define WAI_CONTROL_FD 3
#define WAI_CHILD_FDS (WAI_CONTROL_FD + 1)
#define WAI_KEY_BYTES 32u
#define WAI_STREAM_QUEUE_SLOTS 16u
/* Local buffering policies, not protocol limits. */
#define WAI_MEDIA_BUFFER_MAX_MS 1500u
#define WAI_MEDIA_GAP_MAX_SAMPLES WAC_MEDIA_RATE
#define WAI_MEDIA_QUEUE_SLOTS                                                                      \
    ((WAI_MEDIA_BUFFER_MAX_MS * WAC_MEDIA_RATE + WAC_AAC_FRAME_SAMPLES * 1000u - 1u) /             \
         (WAC_AAC_FRAME_SAMPLES * 1000u) +                                                         \
     WAI_STREAM_QUEUE_SLOTS)
#define WAI_STREAM_OK 0u
/* Bounded instance storage, not a type-to-slot mapping. First slots retain
 * deployment ports; additional role instances use the reviewed extra tuples. */
enum wai_lane { WAI_MAIN, WAI_ALT, WAI_MEDIA, WAI_EXTRA, WAI_LANES = 8 };
#define WAI_MAIN_DATA_PORT 42106u
#define WAI_ALT_DATA_PORT 42108u
#define WAI_MEDIA_DATA_PORT 42110u
#define WAI_EXTRA_DATA_PORT 42114u
#define WAI_EXTRA_CONTROL_PORT 42115u
#define WAI_PORT_STRIDE 2u
static inline unsigned wai_data_port(unsigned lane) {
    return lane == WAI_MAIN    ? WAI_MAIN_DATA_PORT
           : lane == WAI_ALT   ? WAI_ALT_DATA_PORT
           : lane == WAI_MEDIA ? WAI_MEDIA_DATA_PORT
                               : WAI_EXTRA_DATA_PORT + (lane - WAI_EXTRA) * WAI_PORT_STRIDE;
}
static inline unsigned wai_control_port(unsigned lane) {
    return wai_data_port(lane) + 1u;
}
#define WAI_SERVICE_LANE UINT32_MAX
enum wai_op {
    WAI_READY = 1,
    WAI_CONFIGURE = 2,
    WAI_STATUS = 3,
    WAI_FAILED = 4,
    WAI_CLOSE = 5,
    WAI_START = 6,
    WAI_CLOSED = 7,
    WAI_STOP = 8,
    WAI_STARTED = 9,
    WAI_CAPTURE_PAUSE = 10,
    WAI_CAPTURE_RESUME = 11,
    WAI_CONFIGURE_PCM = 12,
    WAI_CONFIGURE_BUFFERED = 13,
    WAI_BUFFERED_COMMAND = 14,
    WAI_BUFFERED_ACK = 15
};
/* Explicit output routing; TELEPHONY also selects bidirectional call capture.
 * Wire audioType strings are mapped by receiver. DISCARD + input selects Siri. */
enum wai_output_role { WAI_OUTPUT_DISCARD, WAI_OUTPUT_ALERT, WAI_OUTPUT_TELEPHONY };
struct wai_configuration {
    uint64_t format;
    uint32_t peer_address, bind_address;
    uint32_t data_port, control_port;
    uint32_t latency_ms, output_role;
    uint32_t input, peer_data_port;
    uint32_t stream_type, reserved;
    unsigned char key[WAI_KEY_BYTES];
    unsigned char read_key[WAI_KEY_BYTES];
};
#define WAI_CONFIG_BYTES sizeof(struct wai_configuration)
/* Type-103 TCP listener for both transports (WAI v15): explicit address family
 * as for PCM; packet_format is enum bap_packet_format; the SETUP key verbatim. */
struct wai_buffered_configuration {
    uint64_t format;
    unsigned char bind[CP_IP_WIRE_BYTES], peer[CP_IP_WIRE_BYTES];
    uint32_t data_port, packet_format;
    uint32_t stream_type, reserved;
    unsigned char key[WAI_KEY_BYTES];
};
#define WAI_BUFFERED_CONFIG_BYTES sizeof(struct wai_buffered_configuration)
typedef char wai_buffered_payload_fits[WAI_BUFFERED_CONFIG_BYTES <= BAP_CONTROL_BYTES ? 1 : -1];
typedef char wai_buffered_command_fits[sizeof(struct bap_command) <= BAP_CONTROL_BYTES ? 1 : -1];
/* Explicit PCM role selects native focus/output route, never phone packet bytes.
 * A nonzero peer_data_port enables MAIN voice capture on the same data socket. */
enum wai_pcm_role { WAI_PCM_MEDIA, WAI_PCM_ANNOUNCEMENT, WAI_PCM_TELEPHONY, WAI_PCM_SPEECH };
struct wai_pcm_configuration {
    uint64_t format;
    unsigned char bind[CP_IP_WIRE_BYTES], peer[CP_IP_WIRE_BYTES];
    uint32_t data_port, control_port;
    uint32_t role, peer_data_port;
    uint32_t stream_type, reserved;
};
static inline int wai_pcm_geometry_valid(unsigned type, uint64_t format, unsigned role,
                                         unsigned peer_port) {
    if (peer_port > UINT16_MAX) {
        return 0;
    }
    if (type == RX_STREAM_ALT_AUDIO) {
        return role == WAI_PCM_ANNOUNCEMENT && format == WAC_FORMAT_PCM_S16_16000_MONO &&
               !peer_port;
    }
    if (type != RX_STREAM_MAIN_AUDIO) {
        return 0;
    }
    if (role == WAI_PCM_MEDIA) {
        return format == WAC_FORMAT_PCM_S16_48000_STEREO && !peer_port;
    }
    if (role == WAI_PCM_ANNOUNCEMENT) {
        return format == WAC_FORMAT_PCM_S16_16000_MONO && !peer_port;
    }
    return (role == WAI_PCM_TELEPHONY || role == WAI_PCM_SPEECH) &&
           format == WAC_FORMAT_PCM_S16_16000_MONO;
}
#define WAI_PCM_CONFIG_BYTES sizeof(struct wai_pcm_configuration)
typedef char wai_pcm_payload_fits[WAI_PCM_CONFIG_BYTES <= WAI_CONFIG_BYTES ? 1 : -1];
/* Snapshots only: no socket, keys, codec or queue storage in the receiver. */
struct wai_statistics {
    uint64_t authenticated, authenticated_bytes, auth_failures, replays, queue_drops;
    uint64_t delivered, discarded_bytes, dropped, gap_samples, control_packets;
    uint64_t decoded_samples, driver_bytes, play_at;
    uint64_t captured_samples, sent_packets, sent_bytes, send_drops;
    uint32_t sample_rate, origin, anchored, queued, error, reserved;
};
struct wai_message {
    uint32_t magic, version, op, size;
    uint64_t generation, stream_generation;
    uint32_t lane, reserved;
    struct wai_statistics stats;
    unsigned char payload[BAP_CONTROL_BYTES];
};
#define WAI_HEADER_BYTES offsetof(struct wai_message, payload)
int wai_nonblock(int);
int wai_configure(int, const char **operation);
int wai_send(int, const struct wai_message *);
/* 1 message, 0 EAGAIN/EINTR, -1 malformed/error. */
int wai_receive(int, struct wai_message *, uint64_t);
void wai_init(struct wai_message *, enum wai_op, uint64_t);
int64_t wai_difference(uint32_t, uint32_t);
#endif
