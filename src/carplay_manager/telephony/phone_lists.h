#ifndef CM_PHONE_LISTS_H
#define CM_PHONE_LISTS_H
#include "../../common/iap2/telephony.h"
#include <stdint.h>
/* Application bounds; not protocol limits. iOS CarPlay currently caps at 12. */
#define CM_PHONE_LIST_LIMIT 20u
#define CM_PHONE_TEXT_BYTES 256u
#define CM_PHONE_LIST_TEXT_BYTES (48u * 1024u)
struct cm_phone_entry {
    unsigned present, index, service, type, occurrences;
    uint64_t timestamp;
    char remote[CM_PHONE_TEXT_BYTES], name[CM_PHONE_TEXT_BYTES];
};
struct cm_phone_list {
    unsigned count, seen, available, count_known;
    struct cm_phone_entry entries[CM_PHONE_LIST_LIMIT];
};
struct cm_phone_lists {
    struct cm_phone_list recents, favorites;
};
/* Whole update validated before mutation. Count starts a new snapshot; entries
 * without count continue it. Only complete indexed snapshots are published. */
int cm_phone_lists_receive(struct cm_phone_lists *, const unsigned char *, size_t);
size_t cm_phone_lists_text(const struct cm_phone_lists *, char *, size_t);
size_t cm_phone_lists_start(unsigned char *, size_t);
size_t cm_phone_command(unsigned action, unsigned value, unsigned char *, size_t);
#endif
