#ifndef WLAN_RECEIVER_INTERNAL_H
#define WLAN_RECEIVER_INTERNAL_H
/* Private session state shared by orchestration and receiver-local media.
 * Media uses these services; ownership of control/event framing and stream IDs
 * remains with wireless_receiver.c. Not a cross-component protocol API. */
#include "../session/audio.h"
#include "../session/session.h"
#include "../session/lifetime.h"
#include "../session/streams.h"
#include "../session/event.h"
#include "../session/video.h"
#include "../session/hmi.h"
#include "../session/request.h"
#include "../session/command.h"
#include "../session/io.h"
#include "../session/profile.h"
#include "../session/buffered.h"
#include "../native_session.h"
#include "../dsicarplay/dsicarplay_provider.h"
#include "../airplay/pairing/pair_store.h"
#include "../airplay/pairing/pair_setup.h"
#include "../airplay/pairing/pair_verify.h"
#include "iap2_tunnel_rx.h"
#include "../airplay/video_settings.h"
#include "../../common/mfi/mfi_auth_job.h"
#include "mfi_sap_child.h"
#include "bluetooth_handoff_child.h"
#include "iap2_tunnel_session.h"
#include "../airplay/http.h"
#include "../airplay/control_records.h"
#include "../airplay/plist.h"
#include "feedback.h"
#include "../airplay/clock.h"
#include "mdns.h"
#include "../session/channel.h"
#include "instance.h"
#include "receiver_latency.h"
#include <netinet/in.h>
#include "../input/knob_protocol.h"
#define RX_SETUP_STREAM_LIMIT 8u
/* Bound work per tick and leave room for replies to a completed 64 KiB record. */
#define RX_SETTINGS_READ_BYTES 4096u
/* Internal storage slots, independent of wire stream type values. */
enum audio_slot {
    RX_AUDIO_MAIN = WAI_MAIN,
    RX_AUDIO_ALT = WAI_ALT,
    RX_AUDIO_MEDIA = WAI_MEDIA,
    RX_AUDIO_COUNT = WAI_LANES
};
enum screen_slot { RX_SCREEN_MAIN, RX_SCREEN_CLUSTER, RX_SCREEN_COUNT };
#define RX_DISPLAY_UUID_BYTES 37u
/* Local capacity policy: active lanes and their retired owner sockets differ. */
struct receiver {
    const struct wlan_receiver_host *host;
    struct carplay_coverart *coverart;
    struct carplay_cluster *cluster;
    /* Native (DSI) provider and the shared native session over it; a NULL
     * provider is the provider-absent research path. */
    struct dsicarplay_provider *provider;
    struct cm_native_session native;
    struct cp_audio_focus focus;
    struct rx_latency latency;
    uint64_t input_received_ns, input_queued_ns, input_send_ns;
    unsigned input_send_calls, input_send_eagain;
    /* Transport-independent session state (session engine step 1). */
    struct cp_session core;
    unsigned playback_pending;
    struct cp_channel *playback_channel;
    struct ap_http_request playback_request;
    uint64_t playback_key;
    struct cp_playback_player player;
    struct dm_configuration info_configuration;
    unsigned info_cluster;
    char info_bluetooth_id[DM_CONFIG_BT_BYTES];
    unsigned owner_session_started;
    pid_t authorization_owner;
    struct cp_audio_lane audio[RX_AUDIO_COUNT];
    /* The engine over audio[] for the session port (refreshed with it). */
    struct cp_audio_engine audio_engine;
    unsigned main_buffered;
    /* Shared type-103 control; the parked request is answered on this channel. */
    struct cp_buffered buffered;
    struct ap_http_request buffered_request;
    struct wai_helper audio_service;
    uint64_t audio_generation;
    const char *audio_helper;
    struct ap_http_request audio_setup_request;
    struct pair_store_identity identity;
    struct pair_store_peer peer;
    struct pair_setup_session setup;
    struct pair_verify_session verify;
    struct cp_channel control, event;
    struct iap2_tunnel_rx tunnel;
    struct ap_video_settings settings;
    /* Local bounded reply queue; independent of control, event and iAP. */
    unsigned char settings_tx[2 * AP_RECORD_MAX_BYTES];
    size_t settings_tx_used, settings_tx_sent;
    int settings_listener, settings_fd;
    unsigned settings_port;
    struct bp_writer writer;
    struct airplay_clock feedback_clock;
    uint64_t timing_request_at;
    unsigned timing_peer_port;
    unsigned char data_key[32], info[BP_MAX_BYTES], scratch[AP_HTTP_MAX];
    size_t info_n;
    const char *peer_path, *token, *gate;
    struct in_addr bind_address, peer_address;
    int listener, event_listener, data_listener, data_fd, timing_fd;
    char device_id[65], lock_path[512];
    struct wr_instance instance;
    unsigned tcp_attempts;
    struct wm_client *mdns;
    unsigned port, event_port, data_port, timing_port, clients, data_opened, received_iap,
        media_requested, event_response;
    uint64_t deadline, control_progress_ms, transport_idle_report_ms, event_rx_bytes;
    unsigned terminate, sap_attempted, sap_pending;
    uint64_t control_epoch, sap_control_epoch, sap_si_generation;
    int sap_control_fd;
    struct ap_http_request sap_request;
    struct mfi_sap_job sap_job;
    uint64_t net_sent;
    unsigned handoff_requested;
    const char *sap_helper, *iap_identity_path, *iap_helper;
    unsigned char iap_identity[1024];
    size_t iap_identity_n;
    struct wlan_iap2_tunnel_session app;
    struct iap2_control_endpoint iap_endpoint;
    unsigned char iap_wifi_config[IAP2_CONTROL_MAX_FRAME];
    char iap_public_key[65], iap_address[INET_ADDRSTRLEN];
    struct mfi_auth_job mfi_job;
    unsigned mfi_active, app_status;
    const char *handoff_helper, *handoff_config;
    struct bt_handoff_child handoff_child;
    /* Screen lane state lives in core.screen; this is transport policy. */
    struct video_lane {
        unsigned video_enabled;
    } screens[RX_SCREEN_COUNT];
    char cluster_uuid[RX_DISPLAY_UUID_BYTES], main_uuid[RX_DISPLAY_UUID_BYTES];
};
/* Negotiated metadata for one input stream and its response entry. */

int receiver_listen_on(struct receiver *r, unsigned *port, int udp, unsigned requested);
int receiver_reserve_setup_id(struct receiver *r, const struct setup_stream *stream);
/* Cooperative video IPC wait: SI liveness/commands and retired closes,
 * no nested phone/native manager dispatch. */
int receiver_video_ipc_progress(void *context);
int receiver_playback_allowed(struct receiver *);
#endif
