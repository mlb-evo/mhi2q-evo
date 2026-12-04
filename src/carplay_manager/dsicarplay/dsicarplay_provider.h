#ifndef DSICARPLAY_H
#define DSICARPLAY_H
#include "../profile/modes.h"
#include "../profile/audio_focus.h"
#include "../profile/platform.h"
#include "../iap2/iap2_phone.h"
#include "../iap2/iap2_now_playing.h"
#define DSICARPLAY_STOCK_FRAMEWORK "/mnt/system/etc/eso/production/framework.json"
struct dsicarplay_provider;
struct cm_vehicle_measurements;
struct cm_vehicle_identity;
int dsicarplay_vehicle_snapshot(struct dsicarplay_provider *, struct cm_vehicle_measurements *,
                                struct cm_vehicle_identity *);
/* Short-lived boot-local lease consumed by the Java fuel-popup guard. */
void dsicarplay_vehicle_warning_lease(struct dsicarplay_provider *, uint64_t epoch,
                                      unsigned requested_fields, uint64_t now);
void dsicarplay_phone_end(struct dsicarplay_provider *);
/* Image workers publish only to their authenticated application epoch.
 * NULL path withdraws artwork; an empty/oversized non-NULL path is rejected. */
int dsicarplay_coverart_update(struct dsicarplay_provider *, uint64_t epoch, const char *path,
                               uint32_t id);
int dsicarplay_now_playing_update(struct dsicarplay_provider *, uint64_t,
                                  const struct iap2_now_playing_state *);
uint64_t dsicarplay_phone_begin(struct dsicarplay_provider *);
int dsicarplay_phone_update(struct dsicarplay_provider *, uint64_t epoch,
                            const struct iap2_phone_state *, enum iap2_phone_family);

/* Separate local budgets: publication dispatch is project policy; the ACK
 * wait matches the saved stock main-audio wait duration. */
#define WD_AUDIO_PUBLICATION_TIMEOUT_MS 5000u
#define WD_AUDIO_ACK_TIMEOUT_MS 5000u
/* The caller supplies the initial audio-service preparation deadline. */
/* Register SETUP; publication waits for audio-service preparation. */
int dsicarplay_main_output_begin(struct dsicarplay_provider *, unsigned role, uint64_t stream,
                                 uint64_t deadline);
int dsicarplay_microphone_begin(struct dsicarplay_provider *, uint64_t stream, uint64_t deadline);
int dsicarplay_microphone_prepared(struct dsicarplay_provider *, uint64_t stream);
int dsicarplay_microphone_poll(struct dsicarplay_provider *, uint64_t stream, uint64_t now);
int dsicarplay_microphone_capture_enabled(struct dsicarplay_provider *);
void dsicarplay_audio_release(struct dsicarplay_provider *, uint64_t stream);
void dsicarplay_microphone_cancel(struct dsicarplay_provider *);
int dsicarplay_media_begin(struct dsicarplay_provider *, uint64_t stream, uint64_t deadline);
/* Mark successful stream preparation and schedule updateMainAudioType. */
int dsicarplay_media_prepared(struct dsicarplay_provider *, uint64_t stream);
enum wd_media_status {
    WD_MEDIA_FOCUS_LOST = CP_AUDIO_FOCUS_LOST,
    WD_MEDIA_FAILED = CP_AUDIO_FOCUS_FAILED,
    WD_MEDIA_PENDING = CP_AUDIO_FOCUS_PENDING,
    WD_MEDIA_GRANTED = CP_AUDIO_FOCUS_GRANTED
};
/* Focus loss stops the stream while retaining its completed HMI grant. */
int dsicarplay_media_poll(struct dsicarplay_provider *, uint64_t stream, uint64_t now);
/* End a known stream after backend teardown. Confirmed grants may renegotiate;
 * a published unanswered transaction still retires its uncorrelated proxy. */
void dsicarplay_media_release(struct dsicarplay_provider *, uint64_t stream);
void dsicarplay_note_input_wait(struct dsicarplay_provider *, unsigned reasons, unsigned mode_cseq,
                                unsigned iap_cseq, unsigned video_cseq);
enum wd_error dsicarplay_configuration_for(struct dsicarplay_provider *, unsigned client,
                                           uint64_t attempt, const struct dm_configuration *);
void dsicarplay_attempt_begin(struct dsicarplay_provider *, uint64_t generation);
uint64_t dsicarplay_attempt_generation(struct dsicarplay_provider *);
void dsicarplay_attempt_end(struct dsicarplay_provider *);
void dsicarplay_start_failed(struct dsicarplay_provider *, unsigned client, uint64_t attempt,
                             enum wd_error);
void dsicarplay_abort_start(struct dsicarplay_provider *, uint64_t attempt, enum wd_error);
int dsicarplay_start_failure(struct dsicarplay_provider *, uint64_t attempt, enum wd_error *);
int dsicarplay_configuration_get(struct dsicarplay_provider *, struct dm_configuration *,
                                 uint64_t *);
void dsicarplay_complete_request(struct dsicarplay_provider *, unsigned client, unsigned kind,
                                 enum wd_error, unsigned cseq, int detail);
const char *dsicarplay_error_name(enum wd_error);
enum wd_error dsicarplay_admit(struct dsicarplay_provider *, const struct dm_request *);
/* Process-local services sharing this provider's actual started Agent. All
 * callbacks run on its coordinator, without the provider mutex held. Partial
 * attach still receives withdraw/detached. A failed detached callback retains
 * the entire provider/Agent/lock until process exit, preventing early disposal.
 * The context must outlive provider shutdown. No host/native readiness shortcut. */
struct dsicarplay_extension {
    int (*attach)(void *context, void *started_agent);
    void (*withdraw)(void *context);
    int (*detached)(void *context);
    void *context;
    /* Optional early failure notification, including failure before attach. */
    void (*start_failed)(void *context);
};
/* NULL framework disables native loading for host model tests. */
struct dsicarplay_provider *dsicarplay_start_extended(const char *framework, int active,
                                                      const struct dsicarplay_extension *);
int dsicarplay_input_failed(struct dsicarplay_provider *);
int dsicarplay_input_owner(struct dsicarplay_provider *, unsigned client);
int dsicarplay_media_input_owner(struct dsicarplay_provider *, unsigned client);
int dsicarplay_active(const struct dsicarplay_provider *);
int dsicarplay_failed(struct dsicarplay_provider *);
/* Stop/free with a completion result. False retains the complete provider
 * after a native dependency failure; no pointer disposal or new owner then. */
int dsicarplay_close(struct dsicarplay_provider *);
int dsicarplay_wakeup(const struct dsicarplay_provider *);
void dsicarplay_drain(struct dsicarplay_provider *);
void dsicarplay_session(struct dsicarplay_provider *, int ready);
/* Validated phone update for the ready AirPlay session; lifecycle resets validity. */
int dsicarplay_text_input(struct dsicarplay_provider *, int state);
void dsicarplay_state(struct dsicarplay_provider *, const struct dm_state *);
int dsicarplay_take(struct dsicarplay_provider *, struct dm_request *);
void dsicarplay_complete(struct dsicarplay_provider *, unsigned client, enum wd_error,
                         unsigned cseq, int detail);
#endif
