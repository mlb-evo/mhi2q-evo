#include "../src/carplay_manager/airplay/plist.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
int main(void) {
    struct bp_writer *w = calloc(1, sizeof(*w));
    struct bp_view view;
    size_t size;
    unsigned i;
    assert(w);
    bp_init(w);
    assert(bp_bool(w, 0) == 0);
    assert(bp_bool(w, 1) == 1);
    assert(bp_signed_int(w, -1) == 2);
    assert(w->bytes[w->offsets[0]] == 0x08);
    assert(w->bytes[w->offsets[1]] == 0x09);
    assert(!memcmp(w->bytes + w->offsets[2], "\x13\xff\xff\xff\xff\xff\xff\xff\xff", 9));
    for (i = w->count; i < BP_WRITER_MAX_OBJECTS; ++i)
        assert(bp_int(w, i) == (int)i);
    assert(bp_int(w, 999) == -1);
    assert(bp_finish(w, BP_WRITER_MAX_OBJECTS - 1, &size));
    assert(bp_open(&view, w->bytes, size));
    assert(view.count == 256 && view.ref_size == 1);
    bp_init(w);
    /* Extended-length header must also fit; subtraction cannot wrap. */
    assert(bp_data(w, w->bytes,
                   BP_MAX_BYTES -
                       (BP_WRITER_OFFSET_BYTES * BP_WRITER_MAX_OBJECTS + BP_TRAILER_BYTES)) == -1);
    assert(w->count == 0 && w->used == 8);
    free(w);
    return 0;
}
