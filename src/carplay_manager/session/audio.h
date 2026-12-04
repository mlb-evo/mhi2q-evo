#ifndef CARPLAY_SESSION_AUDIO_H
#define CARPLAY_SESSION_AUDIO_H
#include "../audio_helper.h"
#include "../airplay/setup.h"
#include "../profile/audio_focus.h"
/* State transitions are shared; configuration/identity/crypto remain adapter-owned. */
struct cp_audio_lane_state {
    struct wai_statistics stats;
    uint64_t generation, retiring_generation, deadline;
    unsigned active, configured, ready, start_sent, started, closing, close_sent;
    unsigned failed, capture_paused, driver_preparing;
};
/* One audio lane for USB and WLAN: helper state and the stream it carries.
 * The transport fills the stream fields for cp_audio_open; focus_id and the
 * generation are local, never wire IDs. */
struct cp_audio_lane {
    struct cp_audio_lane_state state;
    uint64_t type, id, format, focus_id, report_at;
    unsigned reports;
    /* Native focus role, whether focus is taken, capture gating by focus. */
    unsigned role, focus_required, capture;
    enum ap_setup_role audio_type;
    /* input: duplex (microphone); output_role: helper output route. */
    unsigned input, output_role, connection_id_present;
    unsigned data_port, control_port, peer_data_port, peer_control_port, latency_ms;
    unsigned buffered_packet_format;
    unsigned char buffered_key[WAI_KEY_BYTES];
    /* The stream a cross-type media handover replaced on this lane (WLAN
     * 102/103 share one): its identity answers that stream's late TEARDOWN
     * and its ports stay reserved while its configuration retires. */
    uint64_t retired_type, retired_id;
    enum ap_setup_role retired_audio_type;
    unsigned retired_id_present, retired_data_port, retired_control_port;
};
/* Internal event-loop control, never WAI or AirPlay wire values. */
enum cp_audio_flow { CP_AUDIO_ADVANCE, CP_AUDIO_SKIP_LANE, CP_AUDIO_HALT };
enum cp_audio_fault {
    CP_AUDIO_HELPER_REAP,
    CP_AUDIO_PROTOCOL,
    CP_AUDIO_LIVENESS,
    CP_AUDIO_HEARTBEAT_SEND,
    CP_AUDIO_CLOSE_SEND,
    CP_AUDIO_CONFIGURE_SEND,
    CP_AUDIO_START_SEND,
    CP_AUDIO_CAPTURE_SEND,
    CP_AUDIO_UNEXPECTED_STARTED
};
/* Lane failures; the engine fails and closes the lane. */
enum cp_audio_lane_fault {
    CP_AUDIO_START_EXPIRED,
    CP_AUDIO_PREPARED_FAILED,
    CP_AUDIO_READY_EXPIRED,
    CP_AUDIO_RETIRED_EXPIRED,
    CP_AUDIO_FOCUS_FAILED_FAULT,
    CP_AUDIO_READINESS_EXPIRED,
    /* Both transports close the lane; the phone tears the stream down and
     * sends a new SETUP (user-approved item 12, 2026-11-08). */
    CP_AUDIO_FOCUS_LOST_FAULT
};
struct cp_audio_packet {
    enum wai_op op;
    unsigned size;
    unsigned char payload[BAP_CONTROL_BYTES];
};
struct cp_audio_engine;
/* One lane contract for both transports (user-approved alignment to WLAN,
 * 2026-11-08). A lane's generation is allocated at SETUP; a replacement keeps
 * the previous configuration as retiring_generation and waits for its CLOSE
 * acknowledgement. Each tick runs: focus poll, CONFIGURE (the policy may start
 * the helper), capture gate after STARTED, repeated prepared publication once
 * READY, START after a granted focus, then the optional report. Callbacks
 * supply configuration, keys and diagnostics only. The
 * engine owns the READY, readiness, driver-start and retired-lane deadlines and
 * focus loss/failure; a faulted lane fails and closes. It also
 * validates every lane report (one rule for both transports since 2026-11-08):
 * queue occupancy within the helper slots and monotonic counters.
 * Callback views borrow one event-loop owner's state; no live helper is copied. */
struct cp_audio_policy {
    /* The CONFIGURE payload of a lane; the helper is already running. */
    enum cp_audio_flow (*configure)(void *, unsigned, struct cp_audio_packet *, uint64_t);
    /* Validated service/lane generation; adapter consumes transport-control ACKs. */
    int (*control_reply)(void *, const struct wai_message *);
};
/* One lane log format for both transports (2026-11-10): "audio_started" and
 * "audio_state" at close, at a configuration's final report and, while active,
 * every CP_AUDIO_REPORT_MS for the first CP_AUDIO_REPORT_INITIAL reports of a
 * lane, then every CP_AUDIO_REPORT_LATER_MS (local diagnostic cadence). */
#define CP_AUDIO_REPORT_MS 1000u
#define CP_AUDIO_REPORT_INITIAL 5u
#define CP_AUDIO_REPORT_LATER_MS 30000u
/* The lanes and helper of one transport; the engine closes failed lanes
 * itself (one failure rule for both transports, 2026-11-10). */
struct cp_audio_engine {
    struct wai_helper *helper;
    /* The transport's helper path (it may change before the helper starts). */
    const char *const *helper_path;
    uint64_t *next_generation;
    struct cp_audio_lane *lane;
    unsigned lane_count;
    const struct cp_audio_focus *focus;
    const struct cp_audio_policy *policy;
    void *context;
};
/* Select storage by (type, normalized audioType), preserving closing tuples.
 * No mutation until the caller has validated the entire candidate. */
int cp_audio_slot(const struct cp_audio_engine *, uint64_t type, enum ap_setup_role);
/* Exact selector: -1 absent, -2 ambiguous. Absent role means no role filter. */
int cp_audio_select(const struct cp_audio_engine *, uint64_t type, unsigned has_id, uint64_t id,
                    unsigned has_role, enum ap_setup_role);
uint64_t cp_audio_next_generation(uint64_t *);
/* A media output stream (realtime 100/102 or buffered 103 media): any one
 * replaces any other on the sole media route. */
int cp_audio_media_lane(const struct cp_audio_lane *);
/* Ports a new type configuration takes over on lane l: those of its live,
 * closing or retiring configuration of the same type. 0: bind fresh ports. */
int cp_audio_inherited_ports(const struct cp_audio_lane *, uint64_t type, unsigned *data,
                             unsigned *control);
/* Why a lane closes, for its native focus release. */
enum cp_audio_close_reason {
    CP_AUDIO_CLOSE_OTHER,
    CP_AUDIO_CLOSE_TEARDOWN,
    CP_AUDIO_CLOSE_FOCUS_LOST
};
/* One focus-release rule for USB and WLAN (user-approved, 2026-11-08, the
 * former WLAN one): a media grant survives focus loss and the phone's
 * TEARDOWN of a started media stream, so the HMI keeps CarPlay as the media
 * source; other roles and every failure release their focus. */
int cp_audio_close_releases(int media, int started, enum cp_audio_close_reason);
/* One lane close for USB and WLAN: releases native focus by the rule above
 * (focus may be NULL for a lane that never takes focus), clears the started
 * state and leaves a configured lane closing while its helper runs, so the
 * engine sends CLOSE. Returns 0 for a lane that was not active. */
int cp_audio_lane_close(struct cp_audio_lane_state *, const struct cp_audio_focus *, unsigned role,
                        uint64_t focus_id, enum cp_audio_close_reason, int helper_alive);
/* Opens lane i with request's stream fields, keeping a retiring
 * configuration; allocates its generations, starts the READY deadline and
 * takes focus. 0 leaves the lane inactive and failed. */
int cp_audio_open(const struct cp_audio_engine *, unsigned, const struct cp_audio_lane *request,
                  uint64_t now);
/* cp_audio_lane_close for lane i, after the closed diagnostic. */
int cp_audio_close(const struct cp_audio_engine *, unsigned, enum cp_audio_close_reason,
                   const char *reason);
/* The helper is gone: every lane fails and closes, the helper stops. */
void cp_audio_fail(const struct cp_audio_engine *, const char *reason, uint64_t now);
/* Started, not closing, not failed. */
int cp_audio_lane_ready(const struct cp_audio_lane *);
int cp_audio_publish_prepared(const struct cp_audio_engine *, unsigned);
void cp_audio_tick(const struct cp_audio_engine *, uint64_t now);
#endif
