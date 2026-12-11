#ifndef AIRPLAY_VIDEO_SETTINGS_H
#define AIRPLAY_VIDEO_SETTINGS_H
#include "control_records.h"
/* BB493F61 settings channel, confirmed by DiPlay VideoSettingsChannel:
 * encrypted data-stream records, 32-byte packages, sync -> empty rply with
 * the original eight sequence bytes. Bodies have no playback side effects. */
enum {
    AP_SETTINGS_HEADER_BYTES = 32,
    AP_SETTINGS_SIZE_BYTES = 4,
    AP_SETTINGS_TYPE_OFFSET = 4,
    AP_SETTINGS_TYPE_BYTES = 12,
    AP_SETTINGS_SEQUENCE_OFFSET = 20,
    AP_SETTINGS_SEQUENCE_BYTES = 8,
    AP_SETTINGS_PACKAGE_MAX_BYTES = 8 * 1024 * 1024,
    AP_SETTINGS_REPLY_BYTES = AP_SETTINGS_HEADER_BYTES + AP_RECORD_OVERHEAD_BYTES
};
#define AP_SETTINGS_SYNC "sync"
#define AP_SETTINGS_REPLY "rply"
typedef int (*ap_settings_output_fn)(void *, const unsigned char *, size_t);
struct ap_video_settings {
    struct ap_record_cipher cipher;
    unsigned char frame[AP_RECORD_MAX_BYTES + AP_RECORD_OVERHEAD_BYTES];
    unsigned char plain[AP_RECORD_MAX_BYTES], header[AP_SETTINGS_HEADER_BYTES];
    size_t frame_used, frame_need, header_used, body_left;
    unsigned failed;
    uint64_t packages, replies;
};
void ap_video_settings_init(struct ap_video_settings *, const unsigned char *,
                            const unsigned char *);
void ap_video_settings_clear(struct ap_video_settings *);
/* Authentication, bounded incremental parsing and queued replies; output must
 * copy its bytes before returning. A rejected output is a terminal error. */
int ap_video_settings_feed(struct ap_video_settings *, const unsigned char *, size_t,
                           ap_settings_output_fn, void *);
/* True only at a record AND package boundary. */
int ap_video_settings_complete(const struct ap_video_settings *);
#endif
