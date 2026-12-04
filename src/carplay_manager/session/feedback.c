#include "feedback.h"
#include "../../common/wireless_audio/audio_ipc.h"
int cp_feedback_build(struct bp_writer *writer, const struct airplay_clock *clock, uint64_t ns,
                      unsigned lanes, cp_feedback_entry_fn entry, void *context, unsigned *count) {
    unsigned items[WAI_LANES];
    *count = 0;
    bp_init(writer);
    if (lanes > WAI_LANES) {
        return -1;
    }
    for (unsigned i = 0; i < lanes; ++i) {
        struct carplay_audio_feedback stream;
        if (!entry(context, i, &stream)) {
            continue;
        }
        items[(*count)++] = (unsigned)carplay_audio_feedback_entry(writer, &stream, clock, ns);
    }
    if (!*count) {
        return -1;
    }
    unsigned key = (unsigned)bp_text(writer, WFB_STREAMS);
    unsigned value = (unsigned)bp_array(writer, items, *count);
    return bp_object(writer, &key, &value, 1);
}
