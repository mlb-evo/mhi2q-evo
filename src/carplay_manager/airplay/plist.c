#include "plist.h"
#include "http.h"
#include "../../common/utf8.h"
#include <string.h>
#include <stdlib.h>
static uint64_t read_be(const unsigned char *p, unsigned n) {
    uint64_t v = 0;
    while (n--) {
        v = (v << 8) | *p++;
    }
    return v;
}
static void write_be(unsigned char *p, uint64_t v, unsigned n) {
    while (n) {
        p[--n] = (unsigned char)v;
        v >>= 8;
    }
}
static int width(unsigned n) {
    return n == 1 || n == 2 || n == 4 || n == 8;
}
static int object(const struct bp_view *v, unsigned obj, unsigned *kind, size_t *start,
                  size_t *count) {
    uint64_t pos, len;
    unsigned marker;
    if (obj >= v->count) {
        return 0;
    }
    pos = read_be(v->p + v->table + (size_t)obj * v->off_size, v->off_size);
    if (pos < 8 || pos >= v->table) {
        return 0;
    }
    marker = v->p[pos++];
    *kind = marker >> 4;
    len = marker & 15;
    if (*kind == 1) {
        if (len > 4) {
            return 0;
        }
        len = UINT64_C(1) << len;
    } else if (*kind == 2 || *kind == 3) {
        if ((len != 2 && len != 3) || (*kind == 3 && len != 3)) {
            return 0;
        }
        len = UINT64_C(1) << len;
    } else if (*kind == 0) {
        if (marker != 0 && marker != 8 && marker != 9) {
            return 0;
        }
        len = 0;
    } else if (*kind == BP_DATA || *kind == BP_ASCII_STRING || *kind == BP_UNICODE_STRING ||
               *kind == BP_ARRAY || *kind == BP_DICTIONARY) {
        if (len == BP_INLINE_LENGTH_LIMIT) {
            unsigned m, bytes;
            if (pos >= v->table) {
                return 0;
            }
            m = v->p[pos++];
            if ((m >> 4) != 1 || (m & 15) > 3) {
                return 0;
            }
            bytes = 1u << (m & 15);
            if (bytes > v->table - pos) {
                return 0;
            }
            len = read_be(v->p + pos, bytes);
            pos += bytes;
        }
    } else {
        return 0;
    }
    if (len > (*kind == BP_DATA ? v->n : BP_MAX_BYTES)) {
        return 0;
    }
    *start = (size_t)pos;
    *count = (size_t)len;
    if (*kind == BP_UNICODE_STRING) {
        len *= WCP_UTF16_UNIT_BYTES;
    } else if (*kind == BP_ARRAY) {
        len *= v->ref_size;
    } else if (*kind == BP_DICTIONARY) {
        len *= 2 * v->ref_size;
    }
    return len <= v->table - pos;
}
int bp_open(struct bp_view *v, const unsigned char *p, size_t n) {
    if (n > BP_MAX_BYTES) {
        memset(v, 0, sizeof(*v));
        return 0;
    }
    return bp_open_resource(v, p, n);
}
int bp_open_resource(struct bp_view *v, const unsigned char *p, size_t n) {
    uint64_t count, root, table;
    unsigned i, kind;
    size_t at, len, j;
    memset(v, 0, sizeof(*v));
    if (n < 40 || n > AP_RESOURCE_MAX || memcmp(p, BP_MAGIC, BP_HEADER_BYTES)) {
        return 0;
    }
    v->off_size = p[n - 26];
    v->ref_size = p[n - 25];
    if (!width(v->off_size) || !width(v->ref_size)) {
        return 0;
    }
    count = read_be(p + n - 24, 8);
    root = read_be(p + n - 16, 8);
    table = read_be(p + n - 8, 8);
    if (!count || count > BP_MAX_OBJECTS || root >= count || table < 8 || table > n - 32 ||
        count * v->off_size != n - 32 - table) {
        return 0;
    }
    v->p = p;
    v->n = n;
    v->count = (unsigned)count;
    v->root = (unsigned)root;
    v->table = (size_t)table;
    /* Validate every object/reference without recursion; callers never recurse
     * through attacker graph. Reject unsupported types; not a generic plist. */
    for (i = 0; i < v->count; i++) {
        if (!object(v, i, &kind, &at, &len)) {
            return 0;
        }
        if (kind == 10 || kind == BP_DICTIONARY) {
            if (kind == BP_DICTIONARY) {
                len *= 2;
            }
            for (j = 0; j < len; j++) {
                if (read_be(p + at + j * v->ref_size, v->ref_size) >= count) {
                    return 0;
                }
            }
        }
    }
    return 1;
}
int bp_bytes(const struct bp_view *v, unsigned obj, unsigned want, const unsigned char **p,
             size_t *len) {
    unsigned kind;
    size_t at;
    if (!object(v, obj, &kind, &at, len) || kind != want) {
        return 0;
    }
    *p = v->p + at;
    return 1;
}
int bp_uint(const struct bp_view *v, unsigned obj, uint64_t *value) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n)) {
        return 0;
    }
    if (kind == 0) {
        unsigned marker = v->p[at - 1];
        if (marker != 8 && marker != 9) {
            return 0;
        }
        *value = marker == 9;
        return 1;
    }
    if (kind != 1) {
        return 0;
    }
    if (n == 16) {
        if (read_be(v->p + at, 8)) {
            return 0;
        }
        at += 8;
        n = 8;
    }
    *value = read_be(v->p + at, (unsigned)n);
    return 1;
}
/* Strict request dictionaries: lookup failure must not hide duplicate keys. */
int bp_dict_valid(const struct bp_view *v, unsigned obj) {
    unsigned kind;
    size_t at, n, i, j;
    if (!object(v, obj, &kind, &at, &n) || kind != BP_DICTIONARY) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        const unsigned char *key, *other;
        size_t key_n, other_n;
        unsigned ref = (unsigned)read_be(v->p + at + i * v->ref_size, v->ref_size);
        if (!bp_bytes(v, ref, BP_ASCII_STRING, &key, &key_n)) {
            return 0;
        }
        for (j = 0; j < i; j++) {
            ref = (unsigned)read_be(v->p + at + j * v->ref_size, v->ref_size);
            if (!bp_bytes(v, ref, BP_ASCII_STRING, &other, &other_n) ||
                (key_n == other_n && !memcmp(key, other, key_n))) {
                return 0;
            }
        }
    }
    return 1;
}
int bp_object_info(const struct bp_view *v, unsigned obj, unsigned *kind, size_t *count) {
    size_t at;
    return object(v, obj, kind, &at, count);
}
int bp_dict_at(const struct bp_view *v, unsigned obj, unsigned index, unsigned *key,
               unsigned *value) {
    unsigned kind;
    size_t at, count;
    if (!object(v, obj, &kind, &at, &count) || kind != BP_DICTIONARY || index >= count) {
        return 0;
    }
    *key = (unsigned)read_be(v->p + at + (size_t)index * v->ref_size, v->ref_size);
    *value = (unsigned)read_be(v->p + at + (count + index) * v->ref_size, v->ref_size);
    return 1;
}
int bp_dict_count(const struct bp_view *v, unsigned obj, unsigned *count) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n) || kind != BP_DICTIONARY || n > BP_MAX_OBJECTS) {
        return 0;
    }
    *count = (unsigned)n;
    return 1;
}
int bp_dict(const struct bp_view *v, unsigned obj, const char *key, unsigned *out) {
    unsigned kind;
    size_t at, n, i, want = strlen(key);
    int found = 0;
    if (!object(v, obj, &kind, &at, &n) || kind != BP_DICTIONARY) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        unsigned ref = (unsigned)read_be(v->p + at + i * v->ref_size, v->ref_size);
        const unsigned char *p;
        size_t len;
        if (!bp_bytes(v, ref, BP_ASCII_STRING, &p, &len)) {
            return 0;
        }
        if (len == want && !memcmp(p, key, want)) {
            if (found) {
                return 0;
            }
            found = 1;
            *out = (unsigned)read_be(v->p + at + (n + i) * v->ref_size, v->ref_size);
        }
    }
    return found;
}
int bp_array_count(const struct bp_view *v, unsigned obj, unsigned *count) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n) || kind != 10 || n > BP_MAX_OBJECTS) {
        return 0;
    }
    *count = (unsigned)n;
    return 1;
}
int bp_array_at(const struct bp_view *v, unsigned obj, unsigned index, unsigned *out) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n) || kind != 10 || index >= n) {
        return 0;
    }
    *out = (unsigned)read_be(v->p + at + (size_t)index * v->ref_size, v->ref_size);
    return 1;
}
void bp_init(struct bp_writer *w) {
    memset(w, 0, sizeof(*w));
    memcpy(w->bytes, "bplist00", BP_HEADER_BYTES);
    w->used = BP_HEADER_BYTES;
}
static int add(struct bp_writer *w, unsigned kind, size_t n, const unsigned char *p, size_t bytes) {
    int id;
    size_t head = n < BP_INLINE_LENGTH_LIMIT ? 1u : 2u + BP_EXTENDED_LENGTH_BYTES;
    size_t limit =
        BP_MAX_BYTES - (BP_WRITER_OFFSET_BYTES * BP_WRITER_MAX_OBJECTS + BP_TRAILER_BYTES);
    if (w->count >= BP_WRITER_MAX_OBJECTS || n > BP_MAX_OBJECT_LENGTH || bytes > limit - head ||
        w->used > limit - head - bytes) {
        return -1;
    }
    id = (int)w->count++;
    w->offsets[id] = (uint32_t)w->used;
    if (n < BP_INLINE_LENGTH_LIMIT) {
        w->bytes[w->used++] = (unsigned char)((kind << BP_TYPE_SHIFT) | n);
    } else {
        w->bytes[w->used++] = (unsigned char)((kind << BP_TYPE_SHIFT) | BP_INLINE_LENGTH_LIMIT);
        w->bytes[w->used++] = BP_EXTENDED_LENGTH_MARKER;
        write_be(w->bytes + w->used, n, BP_EXTENDED_LENGTH_BYTES);
        w->used += BP_EXTENDED_LENGTH_BYTES;
    }
    if (bytes) {
        memcpy(w->bytes + w->used, p, bytes);
    }
    w->used += bytes;
    return id;
}
int bp_bool(struct bp_writer *w, int value) {
    return add(w, BP_SIMPLE, value ? BP_TRUE_MARKER : BP_FALSE_MARKER, NULL, 0);
}
int bp_signed_int(struct bp_writer *w, int64_t value) {
    unsigned char bytes[BP_INTEGER_64_BYTES];
    write_be(bytes, (uint64_t)value, sizeof(bytes));
    return add(w, BP_INTEGER, BP_INTEGER_64_LOG2_BYTES, bytes, sizeof(bytes));
}
int bp_int(struct bp_writer *w, uint64_t value) {
    unsigned char b[BP_INTEGER_128_BYTES] = {0};
    /* Eight-byte plist integers are signed. Zero-extend uint64 values whose
     * high bit is set so independent decoders retain positive IDs/NTP64. */
    if (value > INT64_MAX) {
        write_be(b + BP_INTEGER_64_BYTES, value, BP_INTEGER_64_BYTES);
        return add(w, BP_INTEGER, BP_INTEGER_128_LOG2_BYTES, b, sizeof(b));
    }
    write_be(b, value, BP_INTEGER_64_BYTES);
    return add(w, BP_INTEGER, BP_INTEGER_64_LOG2_BYTES, b, BP_INTEGER_64_BYTES);
}
int bp_real(struct bp_writer *w, double value) {
    uint64_t bits;
    unsigned char bytes[BP_REAL64_BYTES];
    memcpy(&bits, &value, sizeof(bits));
    write_be(bytes, bits, sizeof(bytes));
    return add(w, BP_REAL, BP_REAL64_LOG2_BYTES, bytes, sizeof(bytes));
}
int bp_text(struct bp_writer *w, const char *s) {
    size_t n = strlen(s), i, at = 0, units = 0;
    uint32_t scalar;
    unsigned char *bytes;
    for (i = 0; i < n && (unsigned char)s[i] < WCP_UTF8_ASCII_LIMIT; i++) {
    }
    if (i == n) {
        return add(w, BP_ASCII_STRING, n, (const unsigned char *)s, n);
    }
    if (n > BP_MAX_BYTES / WCP_UTF16_UNIT_BYTES) {
        return -1;
    }
    bytes = malloc(n * WCP_UTF16_UNIT_BYTES);
    if (!bytes) {
        return -1;
    }
    while (at < n) {
        if (!wcp_utf8_next((const unsigned char *)s, n, &at, &scalar) ||
            units + WCP_UTF16_SURROGATE_UNITS > n) {
            free(bytes);
            return -1;
        }
        if (scalar >= WCP_UTF16_SUPPLEMENTARY_MIN) {
            scalar -= WCP_UTF16_SUPPLEMENTARY_MIN;
            write_be(bytes + units++ * WCP_UTF16_UNIT_BYTES,
                     WCP_UTF16_HIGH_SURROGATE | (scalar >> WCP_UTF16_SURROGATE_BITS),
                     WCP_UTF16_UNIT_BYTES);
            scalar = WCP_UTF16_LOW_SURROGATE | (scalar & WCP_UTF16_SURROGATE_MASK);
        }
        write_be(bytes + units++ * WCP_UTF16_UNIT_BYTES, scalar, WCP_UTF16_UNIT_BYTES);
    }
    int result = add(w, BP_UNICODE_STRING, units, bytes, units * WCP_UTF16_UNIT_BYTES);
    free(bytes);
    return result;
}
int bp_data(struct bp_writer *w, const void *p, size_t n) {
    return add(w, BP_DATA, n, p, n);
}
int bp_copy_scalar(struct bp_writer *w, const struct bp_view *v, unsigned obj) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n)) {
        return -1;
    }
    if (kind == BP_DATA && n <= BP_MAX_OBJECT_LENGTH) {
        return bp_data(w, v->p + at, n);
    }
    if (kind == BP_ASCII_STRING || kind == BP_UNICODE_STRING) {
        return add(w, kind, n, v->p + at, kind == BP_UNICODE_STRING ? n * WCP_UTF16_UNIT_BYTES : n);
    }
    if (kind == BP_INTEGER || kind == BP_REAL) {
        unsigned log = 0;
        while (((size_t)1 << log) < n) {
            ++log;
        }
        return add(w, kind, log, v->p + at, n);
    }
    return -1;
}
int bp_array(struct bp_writer *w, const unsigned *refs, unsigned n) {
    unsigned i;
    unsigned char b[BP_WRITER_MAX_OBJECTS];
    if (n > BP_WRITER_MAX_OBJECTS) {
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (refs[i] >= w->count) {
            return -1;
        }
        b[i] = (unsigned char)refs[i];
    }
    return add(w, BP_ARRAY, n, b, n);
}
int bp_object(struct bp_writer *w, const unsigned *keys, const unsigned *values, unsigned n) {
    unsigned i;
    unsigned char b[2 * BP_WRITER_MAX_OBJECTS];
    if (n > BP_WRITER_MAX_OBJECTS) {
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (keys[i] >= w->count || values[i] >= w->count) {
            return -1;
        }
        b[i] = (unsigned char)keys[i];
        b[n + i] = (unsigned char)values[i];
    }
    return add(w, BP_DICTIONARY, n, b, 2 * n);
}
int bp_finish(struct bp_writer *w, unsigned root, size_t *n) {
    size_t table = w->used;
    unsigned i;
    if (root >= w->count ||
        w->used + BP_WRITER_OFFSET_BYTES * w->count + BP_TRAILER_BYTES > BP_MAX_BYTES) {
        return 0;
    }
    for (i = 0; i < w->count; i++) {
        write_be(w->bytes + w->used, w->offsets[i], BP_WRITER_OFFSET_BYTES);
        w->used += BP_WRITER_OFFSET_BYTES;
    }
    memset(w->bytes + w->used, 0, BP_TRAILER_BYTES);
    w->bytes[w->used + BP_TRAILER_OFFSET_SIZE_AT] = BP_WRITER_OFFSET_BYTES;
    w->bytes[w->used + BP_TRAILER_REF_SIZE_AT] = BP_WRITER_REF_BYTES;
    write_be(w->bytes + w->used + BP_TRAILER_COUNT_AT, w->count, BP_INTEGER_64_BYTES);
    write_be(w->bytes + w->used + BP_TRAILER_ROOT_AT, root, BP_INTEGER_64_BYTES);
    write_be(w->bytes + w->used + BP_TRAILER_TABLE_AT, table, BP_INTEGER_64_BYTES);
    w->used += BP_TRAILER_BYTES;
    *n = w->used;
    return 1;
}

int bp_sint(const struct bp_view *v, unsigned obj, int64_t *out) {
    unsigned kind;
    size_t at, n;
    if (!object(v, obj, &kind, &at, &n) || kind != BP_INTEGER || n > BP_INTEGER_64_BYTES) {
        return 0;
    }
    uint64_t bits = read_be(v->p + at, (unsigned)n);
    /* plist integer widths below eight bytes represent nonnegative values. */
    *out = (int64_t)bits;
    return 1;
}
int bp_number(const struct bp_view *v, unsigned obj, double *out) {
    unsigned kind;
    size_t at, n;
    int64_t integer;
    if (bp_sint(v, obj, &integer)) {
        *out = (double)integer;
        return 1;
    }
    if (!object(v, obj, &kind, &at, &n) || kind != BP_REAL) {
        return 0;
    }
    uint64_t bits = read_be(v->p + at, (unsigned)n);
    if (n == BP_REAL32_BYTES) {
        uint32_t word = (uint32_t)bits;
        float value;
        memcpy(&value, &word, sizeof(value));
        *out = value;
    } else if (n == BP_REAL64_BYTES) {
        memcpy(out, &bits, sizeof(*out));
    } else {
        return 0;
    }
    return 1;
}
