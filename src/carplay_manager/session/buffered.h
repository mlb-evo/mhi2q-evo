#ifndef CP_SESSION_BUFFERED_H
#define CP_SESSION_BUFFERED_H
#include "audio.h"
#include "streams.h"
#include "../airplay/clock.h"
#include "../airplay/http.h"
#include "../airplay/plist.h"
#include "../../common/net/address.h"
#include "../../common/wireless_audio/buffered_audio.h"
#include <stdbool.h>
/* Type-103 buffered media control shared by USB and WLAN. One control request
 * is applied at a time: the adapter keeps it parked while the audio service
 * applies the command and answers it when cp_buffered_poll reports a result.
 * The adapter keeps its channel, lane storage, listener address and identity. */
struct cp_buffered {
    unsigned pending, sent, done, status;
    uint64_t request_id, deadline, generation;
    struct bap_command command, anchor;
    unsigned char reply[AP_HTTP_HEADER_MAX_BYTES];
    size_t reply_bytes;
};
/* Internal event-loop results, never wire values. */
enum cp_buffered_result {
    CP_BUFFERED_NONE,    /* not a buffered request / nothing pending */
    CP_BUFFERED_REPLY,   /* answer now: status, reply and reply_bytes */
    CP_BUFFERED_PENDING, /* keep the request parked */
    CP_BUFFERED_FAIL     /* local failure: end the session */
};
/* A buffered control method (cookie, anchor, rate, rate-anchor or flush). */
int cp_buffered_method(const struct ap_http_request *);
/* Parses one buffered control request for the media lane. admitted is the
 * transport's state gate (negotiated mainBuffered, and encryption on WLAN).
 * Uses w and clock (the session's NTP clock) for anchor replies. */
enum cp_buffered_result cp_buffered_request(struct cp_buffered *, const struct cp_audio_lane *,
                                            bool admitted, const struct airplay_clock *,
                                            struct bp_writer *, const struct ap_http_request *,
                                            const unsigned char *body, uint64_t now);
/* The cp_audio_policy control_reply for the media lane; records the result. */
int cp_buffered_ack(struct cp_buffered *, const struct wai_message *);
/* Sends the parked command, expires it, or reports its result. A timed-out or
 * lost lane is closed (key wiped) and answered 503. */
enum cp_buffered_result cp_buffered_poll(struct cp_buffered *, const struct cp_audio_engine *,
                                         unsigned lane, uint64_t now);
/* Clears every command, anchor and reply (new lane or session end). */
void cp_buffered_reset(struct cp_buffered *);
/* The phone may omit streamConnectionID on type 103; it is not a key input.
 * Allocates the first unused identity from seed for selective teardown and
 * reserves it for the epoch. Returns an RTSP status. */
unsigned cp_buffered_stream_id(struct cp_stream_ids *, const struct ap_setup_descriptor *,
                               uint64_t seed, uint64_t *id);
/* Lane stream fields for cp_audio_open from an admitted SETUP entry. */
void cp_buffered_lane(struct cp_audio_lane *, const struct ap_setup_descriptor *, uint64_t id,
                      unsigned data_port);
/* The WAI_CONFIGURE_BUFFERED payload for a lane and its listener tuple. */
void cp_buffered_configure(const struct cp_audio_lane *, const struct cp_ip_address *bind,
                           const struct cp_ip_address *peer, struct cp_audio_packet *);
#endif
