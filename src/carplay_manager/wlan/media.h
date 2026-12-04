#ifndef WLAN_MEDIA_H
#define WLAN_MEDIA_H
#include "../profile/screen_commands.h"
#include "../session/engine.h"
#include <stdint.h>
#define RX_AUDIO_SETUP_PENDING 0
/* Local socket-write policy, not a stream/decoder watchdog. */
#define RX_MEDIA_WRITE_TIMEOUT_MS CP_EVENT_VIDEO_WRITE_TIMEOUT_MS
/* Local owner cleanup policy, independent of the SI lease. */
#define RX_VIDEO_OWNER_CLOSE_TICK_MS 50u
struct receiver;
struct setup_stream;
struct ap_setup_descriptor;
struct bp_view;
struct ap_http_request;
/* Receiver-local media API. Authorization and request framing stay in receiver. */
int wlan_media_index(uint64_t type);
int wireless_buffered_setup(struct receiver *, const struct ap_setup_descriptor *,
                            struct setup_stream *);
int wireless_buffered_request(struct receiver *, const struct ap_http_request *,
                              const unsigned char *);
int wireless_buffered_reply(void *, const struct wai_message *);
int wireless_buffered_tick(struct receiver *);
int wireless_buffered_info(struct receiver *);
/* Allowlisted metadata, before session/resource/stream rejection. */
void wireless_audio_setup_report(const struct bp_view *v, unsigned entry, unsigned type);
/* Reserve a UDP candidate excluding live/closing/retiring lane claims, even
 * before the service has bound its sockets. Returns an owned temporary fd. */
int wireless_audio_bind_port(struct receiver *, unsigned *port, unsigned requested);
int wireless_audio_setup(struct receiver *r, const struct ap_setup_descriptor *d,
                         struct setup_stream *stream);
/* reason is diagnostic only; why selects the native focus release. */
void wireless_audio_close(struct receiver *, unsigned lane, enum cp_audio_close_reason,
                          const char *reason);
void wireless_audio_service_stop(struct receiver *r);
void wireless_audio_tick(struct receiver *r);
struct cp_audio_engine wireless_audio_engine(struct receiver *);
int wireless_video_setup(struct receiver *r, const struct ap_setup_descriptor *d,
                         struct setup_stream *stream);
int wireless_video_has_view_areas(const struct receiver *r);
void wireless_video_lane_close(struct receiver *r, unsigned screen_index, const char *reason);
void wireless_video_close(struct receiver *r);
void wireless_video_close_tick(struct receiver *, uint64_t now_ms);
int wireless_video_has_pending_close(const struct receiver *r);
/* Caller supplies monotonic milliseconds. Zero requires session cleanup: the
 * command could not be formed/queued safely. Response timeout returns one. */
int wireless_video_tick(struct receiver *r, uint64_t now_ms);
/* Screen UUID from the /info displays; 0 when missing or invalid. */
int wireless_video_screen_uuid(struct receiver *r, unsigned screen, char *uuid);
/* Returns 1 for the pending media response, 0 to continue event dispatch. */
#endif
