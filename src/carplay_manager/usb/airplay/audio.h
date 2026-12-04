#ifndef USB_AIRPLAY_AUDIO_H
#define USB_AIRPLAY_AUDIO_H
#include "../../session/audio.h"
#include "../../session/buffered.h"
#include "../../profile/audio_focus.h"
#define WIRED_AUDIO_HELPER "/mnt/app/root/hooks/carplay_audio_service"
enum {
    WIRED_AUDIO_MAIN = WAI_MAIN,
    WIRED_AUDIO_ALT = WAI_ALT,
    /* Type-103 buffered AAC media, the service's sole buffered lane. */
    WIRED_AUDIO_MEDIA = WAI_MEDIA,
    WIRED_AUDIO_COUNT = WAI_LANES
};
/* Wired PCM lanes on the shared engine; the object must not move after init
 * (the engine points into it). */
struct usb_airplay_audio {
    struct wai_helper helper;
    struct cp_audio_focus focus;
    const char *helper_path;
    uint64_t next_generation;
    struct cp_audio_lane lane[WIRED_AUDIO_COUNT];
    /* Type-103 control, acknowledged by the service on the media lane. */
    struct cp_buffered buffered;
    /* Addresses of each lane's PCM or buffered listener tuple. */
    unsigned char bind[WIRED_AUDIO_COUNT][CP_IP_WIRE_BYTES],
        peer[WIRED_AUDIO_COUNT][CP_IP_WIRE_BYTES];
    struct cp_audio_engine engine;
};
void usb_airplay_audio_init(struct usb_airplay_audio *);
int usb_airplay_audio_instance(struct usb_airplay_audio *, unsigned lane, uint64_t type,
                               enum ap_setup_role audio_type, uint64_t id,
                               unsigned connection_id_present, uint64_t format, unsigned role,
                               unsigned peer_port, const struct cp_ip_address *,
                               const struct cp_ip_address *, uint64_t now);
int usb_airplay_audio_prepare(struct usb_airplay_audio *, unsigned, uint64_t id,
                              unsigned connection_id_present, uint64_t format, unsigned role,
                              unsigned peer_port, const struct cp_ip_address *,
                              const struct cp_ip_address *, uint64_t now);
/* Opens the type-103 media lane for an admitted SETUP entry on the session's
 * USB IPv6 tuple; the service listens on CP_WIRED_AUDIO_BUFFERED_DATA_PORT. */
int usb_airplay_audio_buffered(struct usb_airplay_audio *, const struct ap_setup_descriptor *,
                               uint64_t id, const struct cp_ip_address *local,
                               const struct cp_ip_address *peer, uint64_t now);
int usb_airplay_audio_tick(struct usb_airplay_audio *, uint64_t now);
void usb_airplay_audio_stop(struct usb_airplay_audio *, uint64_t now);
int usb_airplay_audio_reap(struct usb_airplay_audio *, uint64_t now);
#endif
