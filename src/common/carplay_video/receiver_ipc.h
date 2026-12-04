#ifndef CV_RECEIVER_IPC_H
#define CV_RECEIVER_IPC_H
#include <stdint.h>
#include "../net/address.h"
#include "screen_protocol.h"
#ifndef CV_CONTROL_PATH
#define CV_CONTROL_PATH "/tmp/carplay-video-control.sock"
#endif
#ifndef CV_MAIN_CONTROL_PATH
#define CV_MAIN_CONTROL_PATH CV_CONTROL_PATH ".main"
#endif
#define CV_SPLASH_CONTROL_PATH CV_CONTROL_PATH ".splash"
#define CV_WIRELESS_MAIN_PORT 42104u
/* Local versioned wire format. No pointers, padding, native enums or secrets
 * in argv/files. An open connection owns exactly one stream epoch. The main control
 * pathname selects optional wireless type110; the original pathname selects111. */
#define CV_BUILD_MARKER "carplay-video-receiver-ipc=2"
#define CV_MAGIC "CVR2"
#define CV_MAGIC_BYTES 4u
#define CV_REQUEST_BYTES (CV_IV_OFFSET + CV_AES_BYTES)
#define CV_REPLY_BYTES (CV_REPLY_PORT_OFFSET + sizeof(uint16_t))
#define CV_MODE_OFFSET 4u
#define CV_RESERVED_OFFSET 5u
#define CV_PORT_OFFSET 6u
#define CV_BIND_OFFSET 8u
#define CV_PEER_OFFSET (CV_BIND_OFFSET + CP_IP_WIRE_BYTES)
#define CV_CONNECTION_OFFSET (CV_PEER_OFFSET + CP_IP_WIRE_BYTES)
#define CV_KEY_OFFSET (CV_CONNECTION_OFFSET + sizeof(uint64_t))
#define CV_IV_OFFSET (CV_KEY_OFFSET + CV_KEY_BYTES)
#define CV_KEY_BYTES 32u
#define CV_AES_BYTES 16u
#define CV_STATUS_OFFSET 4u
#define CV_REPLY_PORT_OFFSET 6u
#define CV_USB_PORT 6100u
#define CV_WIRELESS_PORT 42105u
#define CV_IPC_TIMEOUT_MS 2000
/* Cooperative wait policy; does not change the CVR2 wire protocol/deadline. */
#define CV_PROGRESS_INTERVAL_MS 50
#define CV_CONNECT_TIMEOUT_MS 30000
enum cv_crypto_mode { CV_AES_CTR = 1, CV_CHACHA = 2 };
/* Readiness request; never starts a stream or changes an existing owner. */
#define CV_PROBE 3u
/* Separate owner connection: BT bootstrap splash only, no media or key material. */
#define CV_SPLASH 4u
enum cv_status { CV_OK = 0, CV_BUSY = 1, CV_INVALID = 2, CV_UNAVAILABLE = 3 };
enum cv_event {
    CV_EVENT_IDR = 'I',
    CV_EVENT_ZOOM_IN = '+',
    CV_EVENT_ZOOM_OUT = '-',
    CV_EVENT_FULL = 'F',
    CV_EVENT_SMALL = 'S',
    CV_EVENT_CLASSIC = 'C',
    CV_EVENT_ENDED = 'E',
    CV_EVENT_FAILED = 'X'
};
struct cv_request {
    unsigned mode;
    uint16_t port;
    struct cp_ip_address bind, peer; /* explicit address family and IPv6 scope */
    uint64_t connection_id;
    uint8_t key[CV_KEY_BYTES], iv[CV_AES_BYTES];
};
/* Java -> service state transport; acknowledgement is not display readiness. */
#define CV_MAP_PREFIX "CPMAP3"
/* Opt-in main status; legacy clients retain their original one-byte replies. */
#define CV_MAP_MAIN_PREFIX "CPMAP4"
/* CPMAP5 adds transient epoch-scoped zoom; reply is status + BE64 video epoch. */
#define CV_MAP_ZOOM_PREFIX "CPMAP5"
#define CV_MAP_EPOCH_BYTES 8u
#define CV_MAP_EPOCH_TEXT_BYTES 21u
#define CV_MAP_EPOCH_SCAN "%20[0-9]"
#define CV_MAP_ZOOM_REPLY_BYTES (1u + CV_MAP_EPOCH_BYTES)
#define CV_MAP_ZOOM_MAX_STEPS 32
/* CPMAP6 = CPMAP5 plus the VC cluster-map selection before the epoch field;
 * the reply is unchanged. Older prefixes and a service without any CPMAP6
 * report keep the CarPlay cluster map selected. */
#define CV_MAP_SELECTION_PREFIX "CPMAP6"
#define CV_MAP_CLUSTER_STOCK 0
#define CV_MAP_CLUSTER_CARPLAY 1
#define CV_MAP_MAIN_VIDEO 'M'
#define CV_MAP_MAIN_PRESENTATION 'N'
#define CV_MAP_MAIN_ONLY 'O'
#define CV_MAP_PORT 19802u
#define CV_MAP_ACK 'A'
/* Common presentation permission plus valid AVC input, for either transport. */
#define CV_MAP_VIDEO_ACTIVE 'V'
/* Unified presentation request: wired intent or wireless splash owner. */
#define CV_MAP_PRESENTATION 'P'
void cv_wipe(void *, unsigned long);
void cv_encode_request(uint8_t[CV_REQUEST_BYTES], const struct cv_request *);
int cv_decode_request(struct cv_request *, const uint8_t[CV_REQUEST_BYTES]);
/* Bounded handshake; result is nonblocking/CLOEXEC. Close ends the epoch.
 * No fallback listener when the service is absent or busy. */
int cv_client_ready(int main_lane);
int cv_client_splash(void);
int cv_client_splash_ready(void);
void cv_client_close(int);
typedef int (*cv_progress_fn)(void *);
/* Callback runs on the calling thread, may cancel, and must not reenter CV IPC.
 * A NULL callback performs the same bounded open without progress notifications. */
int cv_client_open_progress(const struct cv_request *, uint16_t *, int main_lane, cv_progress_fn,
                            void *);
#endif
