#ifndef AIRPLAY_PLIST_H
#define AIRPLAY_PLIST_H
#include <stddef.h>
#include <stdint.h>
/* Binary plist object type nibble for ASCII strings. */
#define BP_INTEGER 1u
#define BP_REAL 2u
#define BP_REAL32_BYTES 4u
#define BP_REAL64_BYTES 8u
#define BP_REAL64_LOG2_BYTES 3u
#define BP_INTEGER_64_LOG2_BYTES 3u
#define BP_INTEGER_128_LOG2_BYTES 4u
#define BP_INTEGER_64_BYTES (1u << BP_INTEGER_64_LOG2_BYTES)
#define BP_INTEGER_128_BYTES (2u * BP_INTEGER_64_BYTES)
#define BP_ASCII_STRING 5u
#define BP_UNICODE_STRING 6u
#define BP_DATA 4u
#define BP_ARRAY 10u
#define BP_DICTIONARY 13u
#define BP_HEADER_BYTES 8u
#define BP_MAGIC "bplist00"
#define BP_TRAILER_BYTES 32u
#define BP_WRITER_OFFSET_BYTES 4u
#define BP_WRITER_REF_BYTES 1u
#define BP_TYPE_SHIFT 4u
#define BP_INLINE_LENGTH_LIMIT 15u
#define BP_EXTENDED_LENGTH_MARKER 0x11u
#define BP_EXTENDED_LENGTH_BYTES 2u
#define BP_MAX_OBJECT_LENGTH 65535u
#define BP_ASCII_MAX_BYTE 127u
#define BP_TRAILER_OFFSET_SIZE_AT 6u
#define BP_TRAILER_REF_SIZE_AT 7u
#define BP_TRAILER_COUNT_AT 8u
#define BP_TRAILER_ROOT_AT 16u
#define BP_TRAILER_TABLE_AT 24u
#define BP_MAX_BYTES 65536u
#define BP_MAX_OBJECTS 512u
struct bp_view {
    const unsigned char *p;
    size_t n, table;
    unsigned count, root, ref_size, off_size;
};
int bp_open_resource(struct bp_view *, const unsigned char *, size_t);
int bp_open(struct bp_view *, const unsigned char *, size_t);
int bp_dict_valid(const struct bp_view *, unsigned);
/* Validated object metadata; count means payload bytes or container entries. */
int bp_object_info(const struct bp_view *, unsigned, unsigned *kind, size_t *count);
int bp_dict_at(const struct bp_view *, unsigned, unsigned index, unsigned *key, unsigned *value);
int bp_dict_count(const struct bp_view *, unsigned, unsigned *);
int bp_dict(const struct bp_view *, unsigned, const char *, unsigned *);
int bp_array_count(const struct bp_view *, unsigned, unsigned *);
int bp_array_at(const struct bp_view *, unsigned, unsigned, unsigned *);
int bp_uint(const struct bp_view *, unsigned, uint64_t *);
int bp_sint(const struct bp_view *, unsigned, int64_t *);
int bp_number(const struct bp_view *, unsigned, double *);
int bp_bytes(const struct bp_view *, unsigned, unsigned, const unsigned char **, size_t *);
#define BP_WRITER_MAX_OBJECTS 256u
#define BP_SIMPLE 0u
#define BP_FALSE_MARKER 8u
#define BP_TRUE_MARKER 9u
/* Small bounded writer, 1-byte refs; caller creates leaves before parents. */
struct bp_writer {
    unsigned char bytes[BP_MAX_BYTES];
    uint32_t offsets[BP_WRITER_MAX_OBJECTS];
    size_t used;
    unsigned count;
};
void bp_init(struct bp_writer *);
int bp_bool(struct bp_writer *, int);
int bp_signed_int(struct bp_writer *, int64_t);
int bp_int(struct bp_writer *, uint64_t);
int bp_real(struct bp_writer *, double);
int bp_text(struct bp_writer *, const char *);
/* Copy a bounded scalar without changing its type or integer sign/width.
 * Binary item UUIDs retain their data type. Containers and dates are unsupported. */
int bp_copy_scalar(struct bp_writer *, const struct bp_view *, unsigned object);
int bp_data(struct bp_writer *, const void *, size_t);
int bp_array(struct bp_writer *, const unsigned *, unsigned);
int bp_object(struct bp_writer *, const unsigned *keys, const unsigned *values, unsigned);
int bp_finish(struct bp_writer *, unsigned root, size_t *);
#endif
