#include "../src/carplay_manager/session/feedback.h"
#include <assert.h>
#include "fixtures/airplay-feedback.inc"
static int entry(void *context, unsigned i, struct carplay_audio_feedback *stream) {
    unsigned mask = *(unsigned *)context;
    if (!(mask & (1u << i))) {
        return 0;
    }
    *stream = (struct carplay_audio_feedback){i ? 101 : 100, i ? 16000 : 48000, 0, 7 + i, 0, 0, 1};
    return 1;
}
static unsigned streams(const struct bp_view *view, unsigned *array) {
    unsigned count;
    assert(bp_dict(view, view->root, "streams", array) && bp_array_count(view, *array, &count));
    return count;
}
static uint64_t field(const struct bp_view *view, unsigned array, unsigned index,
                      const char *name) {
    unsigned item, object;
    uint64_t value;
    assert(bp_array_at(view, array, index, &item) && bp_dict(view, item, name, &object) &&
           bp_uint(view, object, &value));
    return value;
}
int main(void) {
    struct bp_writer writer;
    struct bp_view actual, expected;
    unsigned count, mask = 3, aa, ea;
    size_t size;
    int root = cp_feedback_build(&writer, NULL, 0, 2, entry, &mask, &count);
    assert(root >= 0 && count == 2 && bp_finish(&writer, (unsigned)root, &size));
    assert(bp_open(&actual, writer.bytes, size) &&
           bp_open(&expected, expected_feedback, sizeof(expected_feedback)));
    assert(streams(&actual, &aa) == 2 && streams(&expected, &ea) == 2);
    for (unsigned i = 0; i < 2; ++i) {
        unsigned item, object;
        assert(field(&actual, aa, i, "type") == field(&expected, ea, i, "type"));
        assert(field(&actual, aa, i, "sampleRate") == field(&expected, ea, i, "sampleRate"));
        assert(bp_array_at(&actual, aa, i, &item));
        assert(!bp_dict(&actual, item, "streamConnectionID", &object));
        assert(!bp_dict(&actual, item, "timestamp", &object));
    }
    mask = 2;
    root = cp_feedback_build(&writer, NULL, 0, 2, entry, &mask, &count);
    assert(root >= 0 && count == 1 && bp_finish(&writer, (unsigned)root, &size) &&
           bp_open(&actual, writer.bytes, size));
    assert(streams(&actual, &aa) == 1 && field(&actual, aa, 0, "type") == 101);
    mask = 0;
    assert(cp_feedback_build(&writer, NULL, 0, 2, entry, &mask, &count) < 0 && !count);
    return 0;
}
