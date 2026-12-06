#include "../../common/navigation/stock_psf.h"
#include "../../common/navigation/stock_psf_format.h"
#include "../../../third_party/lzma/LzmaDec.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef struct {
    uint32_t id, attributes, geometry;
    uint16_t attribute_bytes, geometry_bytes;
    int32_t bounds[4];
} psf_row_t;
typedef struct {
    uint32_t id;
    int32_t x, y;
} psf_node_t;
struct cr_stock_psf {
    FILE *file;
    uint32_t file_bytes, data_end;
    psf_row_t *rows;
    size_t count;
    uint8_t schema[PSF_SCHEMA_BYTES];
    uint16_t stride;
    uint8_t node_schema[2 * PSF_HALF_BYTES];
    int lane_schema;
    uint8_t *attributes, *geometry;
    size_t attribute_bytes, geometry_bytes;
    uint32_t loaded;
    int loaded_valid;
    cr_stock_psf_open_timing_t opening;
    uint64_t io_ms, io_calls, io_bytes;
    int measuring_open;
};
static uint64_t clock_ms(void) {
    struct timespec time;
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0
               ? (uint64_t)time.tv_sec * 1000u + (unsigned)time.tv_nsec / 1000000u
               : 0;
}
static uint64_t elapsed_ms(uint64_t start) {
    uint64_t now = clock_ms();
    return now >= start ? now - start : 0;
}
/* One bounded scratch block is reused for opening only; no whole-map loading. */
enum { PSF_OPEN_BUFFER_BYTES = PSF_PAGE_BYTES + PSF_PAGE_MAX_ROWS * PSF_MASTER_BYTES };
static uint16_t le16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t le32(const uint8_t *p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t signed32(uint32_t n) {
    return n <= INT32_MAX ? (int32_t)n : -1 - (int32_t)(UINT32_MAX - n);
}
static int range(size_t length, size_t at, size_t bytes) {
    return at <= length && bytes <= length - at;
}
static int read_at(cr_stock_psf_t *p, uint32_t at, void *out, size_t bytes) {
    if (!range(p->file_bytes, at, bytes)) {
        return 0;
    }
    if (!p->measuring_open) {
        return !fseek(p->file, (long)at, SEEK_SET) && fread(out, 1, bytes, p->file) == bytes;
    }
    uint64_t start = clock_ms();
    size_t received = 0;
    int seek_ok = fseek(p->file, (long)at, SEEK_SET) == 0;
    if (seek_ok) {
        ++p->io_calls;
        received = fread(out, 1, bytes, p->file);
        p->io_bytes += received;
    }
    p->io_ms += elapsed_ms(start);
    return seek_ok && received == bytes;
}
typedef struct {
    uint8_t *bytes;
    uint32_t start, end;
    size_t count;
} psf_read_window_t;
static int read_window(cr_stock_psf_t *p, psf_read_window_t *window, uint32_t at, void *out,
                       size_t bytes) {
    if (!range(window->end, at, bytes) || bytes > PSF_OPEN_BUFFER_BYTES) {
        return 0;
    }
    if (at < window->start || !range(window->count, at - window->start, bytes)) {
        size_t available = window->end - at;
        window->count = available < PSF_OPEN_BUFFER_BYTES ? available : PSF_OPEN_BUFFER_BYTES;
        window->start = at;
        if (!read_at(p, at, window->bytes, window->count)) {
            window->count = 0;
            return 0;
        }
    }
    memcpy(out, window->bytes + at - window->start, bytes);
    return 1;
}
static int row_compare(const void *a, const void *b) {
    uint32_t x = ((const psf_row_t *)a)->id, y = ((const psf_row_t *)b)->id;
    return (x > y) - (x < y);
}
static int node_compare(const void *a, const void *b) {
    uint32_t x = ((const psf_node_t *)a)->id, y = ((const psf_node_t *)b)->id;
    return (x > y) - (x < y);
}
static const psf_row_t *find_row(cr_stock_psf_t *p, uint32_t id) {
    psf_row_t key = {0};
    key.id = id;
    return bsearch(&key, p->rows, p->count, sizeof(*p->rows), row_compare);
}
static int read_index(cr_stock_psf_t *p, uint8_t *buffer) {
    uint32_t cursor = PSF_HEADER_BYTES;
    int previous_group = -1;
    while (previous_group < PSF_LAST_GROUP) {
        uint32_t previous = 0, page_at[PSF_MAX_PAGES];
        size_t page_start[PSF_MAX_PAGES], page_count[PSF_MAX_PAGES];
        size_t pages = 0, group_start = p->count;
        unsigned group = 0;
        for (;;) {
            uint8_t header[PSF_PAGE_BYTES];
            if (pages == PSF_MAX_PAGES || !range(p->data_end, cursor, sizeof(header)) ||
                !read_at(p, cursor, header, sizeof(header))) {
                return 0;
            }
            uint32_t next = le32(header + PSF_PAGE_NEXT_OFFSET),
                     back = le32(header + PSF_PAGE_BACK_OFFSET),
                     count = le32(header + PSF_PAGE_COUNT_OFFSET);
            if (back != previous || !count || count > PSF_PAGE_MAX_ROWS ||
                count > PSF_MAX_INDEX - p->count ||
                !range(p->data_end, cursor + PSF_PAGE_BYTES, (size_t)count * PSF_MASTER_BYTES)) {
                return 0;
            }
            page_at[pages] = cursor;
            page_start[pages] = p->count;
            page_count[pages++] = count;
            ++p->opening.index_pages;
            size_t payload_bytes = (size_t)count * PSF_MASTER_BYTES;
            if (payload_bytes > PSF_OPEN_BUFFER_BYTES ||
                !read_at(p, cursor + PSF_PAGE_BYTES, buffer, payload_bytes)) {
                return 0;
            }
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t *bytes = buffer + (size_t)i * PSF_MASTER_BYTES;
                psf_row_t *r = p->rows + p->count++;
                r->id = bytes[PSF_MASTER_ID_OFFSET] |
                        ((uint32_t)bytes[PSF_MASTER_ID_OFFSET + 1] << 8) |
                        ((uint32_t)bytes[PSF_MASTER_ID_OFFSET + 2] << 16);
                unsigned flags = bytes[PSF_MASTER_FLAGS_OFFSET];
                if ((flags & PSF_COMPRESSION_MASK) != PSF_COMPRESSION_LZMA ||
                    (flags & ~(PSF_COMPRESSION_MASK | PSF_MASTER_WIDE))) {
                    return 0;
                }
                r->bounds[0] = signed32(le32(bytes));
                r->bounds[1] = signed32(le32(bytes + PSF_BOUNDS_YMIN_OFFSET));
                r->bounds[2] = signed32(le32(bytes + PSF_BOUNDS_XMAX_OFFSET));
                r->bounds[3] = signed32(le32(bytes + PSF_BOUNDS_YMAX_OFFSET));
                if (r->bounds[0] > r->bounds[2] || r->bounds[1] > r->bounds[3]) {
                    return 0;
                }
                unsigned current = r->id >> PSF_CLUSTER_GROUP_SHIFT;
                if (p->count == group_start + 1) {
                    group = current;
                }
                if (current != group || (int)group <= previous_group) {
                    return 0;
                }
                r->attributes = le32(bytes + PSF_ATTR_OFFSET);
                r->attribute_bytes = le16(bytes + PSF_ATTR_SIZE);
                r->geometry = le32(bytes + PSF_GEOMETRY_OFFSET);
                r->geometry_bytes = le16(bytes + PSF_GEOMETRY_SIZE);
                if (r->attribute_bytes < PSF_LZMA_HEADER_BYTES ||
                    r->geometry_bytes < PSF_LZMA_HEADER_BYTES ||
                    !range(p->data_end, r->attributes, r->attribute_bytes) ||
                    !range(p->data_end, r->geometry, r->geometry_bytes)) {
                    return 0;
                }
            }
            uint32_t end = cursor + PSF_PAGE_BYTES + count * PSF_MASTER_BYTES;
            if (next) {
                if (next != end) {
                    return 0;
                }
                previous = cursor;
                cursor = next;
                continue;
            }
            cursor = end;
            break;
        }
        if (pages > 1) {
            uint8_t count[PSF_WORD_BYTES];
            if (!read_at(p, cursor, count, sizeof(count)) || le32(count) != pages) {
                return 0;
            }
            cursor += PSF_WORD_BYTES;
            size_t directory_bytes = pages * PSF_PAGE_DIRECTORY_BYTES;
            if (directory_bytes > PSF_OPEN_BUFFER_BYTES ||
                !range(p->data_end, cursor, directory_bytes) ||
                !read_at(p, cursor, buffer, directory_bytes)) {
                return 0;
            }
            for (size_t page = 0; page < pages; ++page) {
                const uint8_t *bytes = buffer + page * PSF_PAGE_DIRECTORY_BYTES;
                cursor += PSF_PAGE_DIRECTORY_BYTES;
                if (le32(bytes + PSF_PAGE_TARGET_OFFSET) != page_at[page]) {
                    return 0;
                }
                int32_t xmin = signed32(le32(bytes)),
                        ymax = signed32(le32(bytes + PSF_BOUNDS_YMAX_OFFSET)),
                        xmax = signed32(le32(bytes + PSF_BOUNDS_XMAX_OFFSET)),
                        ymin = signed32(le32(bytes + PSF_BOUNDS_YMIN_OFFSET));
                for (size_t i = page_start[page]; i < page_start[page] + page_count[page]; ++i) {
                    const int32_t *b = p->rows[i].bounds;
                    if (b[0] < xmin || b[1] < ymin || b[2] > xmax || b[3] > ymax) {
                        return 0;
                    }
                }
            }
        }
        previous_group = (int)group;
    }
    for (size_t i = 0; i < p->count; ++i) {
        if (p->rows[i].attributes < cursor || p->rows[i].geometry < cursor) {
            return 0;
        }
    }
    return 1;
}
static int sort_index(cr_stock_psf_t *p) {
    qsort(p->rows, p->count, sizeof(*p->rows), row_compare);
    for (size_t i = 1; i < p->count; ++i) {
        if (p->rows[i - 1].id == p->rows[i].id) {
            return 0;
        }
    }
    return 1;
}
static int read_schema(cr_stock_psf_t *p, uint8_t *buffer) {
    enum { LANE_EXTENSION_PROPERTIES = 5, NODE_DIRECTORY_PROPERTIES = 2 };
    static const struct {
        uint16_t key;
        uint8_t at, width;
    } fields[] = {{PSF_ATTR_STRIDE_PROPERTY, 0, PSF_HALF_BYTES},
                  {PSF_PROP_TABLE, 0, PSF_HALF_BYTES},
                  {PSF_PROP_ENTRY_HEADER, 4, PSF_BYTE_BYTES},
                  {PSF_PROP_NODE_NARROW, 2, PSF_BYTE_BYTES},
                  {PSF_PROP_NODE_WIDE, 3, PSF_BYTE_BYTES},
                  {PSF_PROP_GEOMETRY_RECORD, PSF_SCHEMA_GEOMETRY_RECORD, PSF_HALF_BYTES},
                  {PSF_PROP_GEOMETRY_EXTRA, PSF_SCHEMA_GEOMETRY_EXTRA, PSF_BYTE_BYTES},
                  {PSF_PROP_SUB_HEADER, 9, PSF_BYTE_BYTES},
                  {PSF_PROP_POINT_DELTA, 10, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_141, 11, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_142, 12, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_143, 13, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_144, 14, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_154, 15, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_155, 16, PSF_BYTE_BYTES},
                  {PSF_PROP_EXTRA_156, 17, PSF_BYTE_BYTES},
                  {PSF_PROP_LANE_OVERRIDE_SIZE, PSF_SCHEMA_EXT_13, PSF_BYTE_BYTES},
                  {PSF_PROP_EXT_14_SIZE, PSF_SCHEMA_EXT_14, PSF_BYTE_BYTES},
                  {PSF_PROP_EXT_15_SIZE, PSF_SCHEMA_EXT_15, PSF_BYTE_BYTES},
                  {PSF_PROP_EXT_16_SIZE, PSF_SCHEMA_EXT_16, PSF_BYTE_BYTES},
                  {PSF_PROP_EXT_16_STRIDE, PSF_SCHEMA_EXT_16_STRIDE, PSF_BYTE_BYTES},
                  {PSF_PROP_NODE_DIRECTORY, 0, PSF_HALF_BYTES},
                  {PSF_PROP_NODE_INCIDENT_OFFSET, PSF_HALF_BYTES, PSF_HALF_BYTES}};
    uint8_t header[PSF_HEADER_BYTES];
    if (!read_at(p, 0, header, sizeof(header))) {
        return 0;
    }
    if (le32(header + PSF_FORMAT_OFFSET) != PSF_VERSION ||
        le32(header + PSF_HEADER_SIZE_OFFSET) != PSF_HEADER_BYTES ||
        le32(header + PSF_FILE_SIZE_OFFSET) != p->file_bytes) {
        return 0;
    }
    uint32_t at = le32(header + PSF_METADATA_OFFSET),
             size = le32(header + PSF_METADATA_SIZE_OFFSET);
    p->data_end = le32(header + PSF_DIRECTORY_OFFSET);
    if (p->data_end < PSF_HEADER_BYTES || at < p->data_end || !range(p->file_bytes, at, size) ||
        (uint64_t)at + size >= p->file_bytes ||
        (uint64_t)at + size != le32(header + PSF_SIGNATURE_OFFSET) ||
        (uint64_t)le32(header + PSF_DIRECTORY_OFFSET) + le32(header + PSF_DIRECTORY_SIZE_OFFSET) !=
            at) {
        return 0;
    }
    const unsigned node_first = sizeof(fields) / sizeof(fields[0]) - NODE_DIRECTORY_PROPERTIES;
    const uint32_t required = (1u << (node_first - LANE_EXTENSION_PROPERTIES)) - 1;
    const uint32_t lane_fields = (1u << node_first) - 1;
    const uint32_t all = (1u << (sizeof(fields) / sizeof(fields[0]))) - 1;
    uint32_t end = at + size, seen = 0;
    const uint32_t optional_end =
        at + (size < PSF_OPEN_BUFFER_BYTES ? size : PSF_OPEN_BUFFER_BYTES);
    psf_read_window_t window = {buffer, at, end, 0};
    while (seen != all && ((seen & required) != required || at < optional_end)) {
        uint8_t bytes[PSF_WORD_BYTES];
        if (!range(end, at, PSF_META_HEADER_BYTES) ||
            !read_window(p, &window, at, bytes, PSF_META_HEADER_BYTES)) {
            break;
        }
        at += PSF_META_HEADER_BYTES;
        unsigned key = le16(bytes + PSF_META_KEY_OFFSET), kind = le16(bytes + PSF_META_KIND_OFFSET),
                 width = 0;
        if (kind == PSF_META_BYTE) {
            width = PSF_BYTE_BYTES;
        } else if (kind == PSF_META_HALF) {
            width = PSF_HALF_BYTES;
        } else if (kind == PSF_META_WORD) {
            width = PSF_WORD_BYTES;
        }
        if (width) {
            if (!range(end, at, width) || !read_window(p, &window, at, bytes, width)) {
                break;
            }
            for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
                if (key == fields[i].key) {
                    if ((seen & (1u << i)) || width != fields[i].width) {
                        goto parsed;
                    }
                    if (!i) {
                        p->stride = le16(bytes);
                    } else {
                        uint8_t *schema = i < node_first ? p->schema : p->node_schema;
                        memcpy(schema + fields[i].at, bytes, width);
                    }
                    seen |= 1u << i;
                }
            }
            at += width;
        } else {
            if (kind == PSF_META_BYTES) {
                width = PSF_BYTE_BYTES;
            } else if (kind == PSF_META_HALVES) {
                width = PSF_HALF_BYTES;
            } else if (kind == PSF_META_WORDS) {
                width = PSF_WORD_BYTES;
            } else if (kind != PSF_META_STRINGS) {
                break;
            }
            if (!range(end, at, PSF_META_COUNT_BYTES) ||
                !read_window(p, &window, at, bytes, PSF_META_COUNT_BYTES)) {
                break;
            }
            unsigned count = le16(bytes);
            if (kind == PSF_META_STRINGS) {
                at += PSF_META_COUNT_BYTES;
                for (unsigned i = 0; i < count; ++i) {
                    do {
                        if (at >= optional_end ||
                            !read_window(p, &window, at, bytes, PSF_BYTE_BYTES)) {
                            goto parsed;
                        }
                        ++at;
                    } while (bytes[0]);
                }
                continue;
            }
            size_t bytes_to_skip = (size_t)count * width + PSF_META_COUNT_BYTES;
            if (!range(end, at, bytes_to_skip)) {
                break;
            }
            at += (uint32_t)bytes_to_skip;
        }
    }
parsed:
    p->lane_schema = (seen & lane_fields) == lane_fields &&
                     p->schema[PSF_SCHEMA_EXT_13] == PSF_EXT_LANE_NUMBERS_BYTES;
    if (seen != all) {
        memset(p->node_schema, 0, sizeof(p->node_schema));
    }
    return (seen & required) == required && p->stride >= PSF_ATTR_END_NODE + 1 &&
           le16(p->schema + PSF_GEOMETRY_TABLE) >= PSF_CLUSTER_HEADER_BYTES &&
           p->schema[PSF_SCHEMA_NARROW_NODE] >= PSF_NARROW_NODE_BYTES &&
           p->schema[PSF_SCHEMA_WIDE_NODE] >= PSF_WIDE_NODE_BYTES &&
           p->schema[PSF_SCHEMA_ENTRY_HEADER] >= PSF_ENTRY_HEADER_BYTES &&
           p->schema[PSF_SCHEMA_DELTA] == PSF_DELTA_XY_BYTES &&
           p->schema[PSF_SCHEMA_SUB_HEADER] >= PSF_SUB_HEADER_BYTES;
}
static void *decoder_allocate(ISzAllocPtr unused, size_t bytes) {
    (void)unused;
    return bytes <= PSF_MAX_DECODER_ALLOCATION ? malloc(bytes) : NULL;
}
static void decoder_free(ISzAllocPtr unused, void *address) {
    (void)unused;
    free(address);
}
static int decompress(cr_stock_psf_t *p, uint32_t at, size_t bytes, uint8_t **out,
                      size_t *out_bytes) {
    uint8_t *input = malloc(bytes);
    if (!input) {
        return 0;
    }
    int ok = read_at(p, at, input, bytes);
    size_t expected = ok ? le32(input + PSF_LZMA_SIZE_LOW_OFFSET) : 0;
    if (!ok || le32(input + PSF_LZMA_SIZE_HIGH_OFFSET) || !expected ||
        expected > PSF_MAX_EXPANDED) {
        free(input);
        return 0;
    }
    uint8_t *output = malloc(expected);
    if (!output) {
        free(input);
        return 0;
    }
    ISzAlloc allocator = {decoder_allocate, decoder_free};
    SizeT n = expected, used = bytes - PSF_LZMA_HEADER_BYTES;
    ELzmaStatus status = LZMA_STATUS_NOT_SPECIFIED;
    int result = LzmaDecode(output, &n, input + PSF_LZMA_HEADER_BYTES, &used, input,
                            PSF_LZMA_PROPERTIES_BYTES, LZMA_FINISH_END, &status, &allocator);
    free(input);
    if (result != SZ_OK || n != expected || used != bytes - PSF_LZMA_HEADER_BYTES ||
        (status != LZMA_STATUS_FINISHED_WITH_MARK &&
         status != LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK)) {
        free(output);
        return 0;
    }
    *out = output;
    *out_bytes = expected;
    return 1;
}
static int load_cluster(cr_stock_psf_t *p, const psf_row_t *row) {
    if (p->loaded_valid && p->loaded == row->id) {
        return 1;
    }
    p->loaded_valid = 0;
    free(p->attributes);
    free(p->geometry);
    p->attributes = p->geometry = NULL;
    if (!decompress(p, row->attributes, row->attribute_bytes, &p->attributes,
                    &p->attribute_bytes) ||
        !decompress(p, row->geometry, row->geometry_bytes, &p->geometry, &p->geometry_bytes)) {
        return 0;
    }
    if (p->geometry_bytes < PSF_CLUSTER_HEADER_BYTES ||
        p->attribute_bytes < PSF_ATTRIBUTE_HEADER_BYTES ||
        (p->geometry[PSF_CLUSTER_FLAGS] & ~(PSF_WIDE_COORDINATES | PSF_PACKED_OFFSETS)) ||
        p->attributes[PSF_ATTRIBUTE_EDGES_OFFSET] != p->geometry[PSF_CLUSTER_EDGES] ||
        !p->geometry[PSF_CLUSTER_MULTIPLIER] ||
        !range(p->attribute_bytes,
               le16(p->attributes + PSF_ATTRIBUTE_TABLE_OFFSET) & PSF_ATTR_OFFSET_MASK,
               (size_t)p->attributes[PSF_ATTRIBUTE_EDGES_OFFSET] * p->stride)) {
        return 0;
    }
    p->loaded = row->id;
    p->loaded_valid = 1;
    return 1;
}
static int raw_point(cr_stock_psf_t *p, size_t at, int wide, cr_map_point_t *out) {
    size_t n = wide ? PSF_WIDE_XY_BYTES : PSF_NARROW_XY_BYTES;
    if (!range(p->geometry_bytes, at, n)) {
        return 0;
    }
    const uint8_t *g = p->geometry;
    uint32_t dx = wide ? le32(g + at) : le16(g + at),
             dy = wide ? le32(g + at + PSF_WORD_BYTES) : le16(g + at + PSF_HALF_BYTES);
    int64_t x = (int64_t)signed32(le32(g + PSF_CLUSTER_ORIGIN_X_OFFSET)) +
                (int64_t)dx * g[PSF_CLUSTER_MULTIPLIER];
    int64_t y = (int64_t)signed32(le32(g + PSF_CLUSTER_ORIGIN_Y_OFFSET)) +
                (int64_t)dy * g[PSF_CLUSTER_MULTIPLIER];
    if (x < INT32_MIN || x > INT32_MAX || y < INT32_MIN || y > INT32_MAX) {
        return 0;
    }
    out->x = (double)x;
    out->y = (double)y;
    return 1;
}
static int node_point(cr_stock_psf_t *p, unsigned index, cr_map_point_t *out) {
    int wide = !!(p->geometry[PSF_CLUSTER_FLAGS] & PSF_WIDE_COORDINATES);
    unsigned stride = p->schema[wide ? PSF_SCHEMA_WIDE_NODE : PSF_SCHEMA_NARROW_NODE];
    return index < p->geometry[PSF_CLUSTER_NODES] &&
           stride >= (unsigned)(wide ? PSF_WIDE_NODE_BYTES : PSF_NARROW_NODE_BYTES) &&
           raw_point(p,
                     le16(p->geometry + PSF_CLUSTER_NODE_TABLE) + (size_t)index * stride +
                         PSF_NODE_COORD_OFFSET,
                     wide, out);
}
static int add_nodes(cr_stock_psf_t *p, psf_node_t *nodes, size_t *count) {
    unsigned n = p->geometry[PSF_CLUSTER_NODES];
    if (n > PSF_MAX_NODES - *count) {
        return 0;
    }
    for (unsigned i = 0; i < n; ++i) {
        cr_map_point_t xy;
        if (!node_point(p, i, &xy)) {
            return 0;
        }
        nodes[(*count)++] =
            (psf_node_t){(p->loaded << PSF_NODE_INDEX_BITS) | i, (int32_t)xy.x, (int32_t)xy.y};
    }
    return 1;
}
static int edge_offset(cr_stock_psf_t *p, unsigned index, size_t *out) {
    const uint8_t *g = p->geometry;
    size_t table = le16(p->schema + PSF_GEOMETRY_TABLE), at;
    if (g[PSF_CLUSTER_FLAGS] & PSF_PACKED_OFFSETS) {
        unsigned group = index / PSF_PACKED_GROUP_SIZE, within = index % PSF_PACKED_GROUP_SIZE;
        at = table + group * PSF_HALF_BYTES;
        if (!range(p->geometry_bytes, at, 2)) {
            return 0;
        }
        unsigned start = le16(g + at);
        if (within) {
            at = table + PSF_PACKED_BANK_BYTES + group * (PSF_PACKED_GROUP_SIZE - 1) + within - 1;
            if (!range(p->geometry_bytes, at, 1)) {
                return 0;
            }
            start += g[at];
        }
        *out = start & UINT16_MAX;
    } else {
        at = table + index * PSF_HALF_BYTES;
        if (!range(p->geometry_bytes, at, 2)) {
            return 0;
        }
        *out = le16(g + at);
    }
    return range(p->geometry_bytes, *out, 2);
}
static int endpoint(cr_stock_psf_t *p, const uint8_t *a, unsigned end, uint32_t *out) {
    unsigned mask = end ? PSF_END_FOREIGN : PSF_START_FOREIGN,
             index = a[end ? PSF_ATTR_END_NODE : PSF_ATTR_START_NODE];
    if (a[PSF_ATTR_NODE_FLAGS] & mask) {
        size_t at = (le16(p->attributes + PSF_ATTRIBUTE_TABLE_OFFSET) & PSF_ATTR_OFFSET_MASK) +
                    (size_t)p->attributes[PSF_ATTRIBUTE_EDGES_OFFSET] * p->stride;
        at += (at & 1) + (size_t)index * PSF_WORD_BYTES;
        if (!range(p->attribute_bytes, at, 4)) {
            return 0;
        }
        *out = le32(p->attributes + at);
    } else {
        *out = (p->loaded << PSF_NODE_INDEX_BITS) | index;
    }
    return 1;
}
static int append(cr_map_point_t *points, size_t *count, cr_map_point_t value, size_t edge_start) {
    if (*count > edge_start && points[*count - 1].x == value.x && points[*count - 1].y == value.y) {
        return 1;
    }
    if (*count == PSF_MAX_POINTS) {
        return 0;
    }
    points[(*count)++] = value;
    return 1;
}
/* Size prefixes match the saved ARM extension dispatcher at 0x14e3104.
 * Read only the fields needed to advance past unrelated extensions. */
static size_t counted_extension(const uint8_t *raw, size_t bytes, int named) {
    size_t at = named ? PSF_EXT_SHORT_RECORD_BYTES : PSF_EXT_SECOND_VALUE_OFFSET;
    unsigned count = raw[PSF_EXT_VALUE_OFFSET];
    for (unsigned i = 0; i < count; ++i) {
        if (at >= bytes) {
            return 0;
        }
        at += raw[at] & PSF_EXT_LONG_RECORD_FLAG ? PSF_EXT_LONG_RECORD_BYTES
                                                 : PSF_EXT_SHORT_RECORD_BYTES;
        if (named) {
            for (unsigned j = 0; j < PSF_EXT_NAMES_PER_RECORD; ++j) {
                if (at >= bytes) {
                    return 0;
                }
                const uint8_t *end = memchr(raw + at, 0, bytes - at);
                if (!end) {
                    return 0;
                }
                at = (size_t)(end - raw) + PSF_BYTE_BYTES;
            }
        }
        if (i + 1 < count) {
            at += PSF_BYTE_BYTES;
        }
    }
    return at;
}
static size_t extension_size(const uint8_t *raw, size_t bytes, const uint8_t *schema) {
    unsigned kind = raw[0] & PSF_EXT_KIND_MASK;
    switch (kind) {
    case PSF_EXT_SCHEMA_1:
        return schema[PSF_SCHEMA_EXT_1];
    case PSF_EXT_SCHEMA_7:
        return schema[PSF_SCHEMA_EXT_7];
    case PSF_EXT_SCHEMA_9:
        return schema[PSF_SCHEMA_EXT_9];
    case PSF_EXT_LANE_NUMBERS:
        return schema[PSF_SCHEMA_EXT_13];
    case PSF_EXT_SCHEMA_14:
        return schema[PSF_SCHEMA_EXT_14];
    default:
        break;
    }
    if (bytes <= PSF_EXT_VALUE_OFFSET) {
        return 0;
    }
    unsigned value = raw[PSF_EXT_VALUE_OFFSET], high = value >> PSF_EXT_NIBBLE_SHIFT;
    switch (kind) {
    case PSF_EXT_LENGTH_5_BITS:
        return value & PSF_EXT_LENGTH_MASK;
    case PSF_EXT_CONNECTIONS:
        return bytes > PSF_EXT_SECOND_VALUE_OFFSET ? le16(raw + PSF_EXT_VALUE_OFFSET) : 0;
    case PSF_EXT_LENGTH_BYTE_4:
    case PSF_EXT_LENGTH_BYTE_10:
        return value;
    case PSF_EXT_WORD_COUNTS_5:
    case PSF_EXT_WORD_COUNTS_8:
        return PSF_EXT_SECOND_VALUE_OFFSET + PSF_WORD_BYTES * ((value & PSF_EXT_LOW_NIBBLE) + high);
    case PSF_EXT_NAMED_RECORDS:
    case PSF_EXT_RECORDS:
        return counted_extension(raw, bytes, kind == PSF_EXT_NAMED_RECORDS);
    case PSF_EXT_BIT_RECORDS:
        if (bytes > PSF_EXT_SECOND_VALUE_OFFSET) {
            unsigned bits = raw[PSF_EXT_SECOND_VALUE_OFFSET];
            return PSF_EXT_BIT_HEADER_BYTES +
                   value *
                       (PSF_EXT_BITS_PER_BYTE + (bits & PSF_EXT_LOW_NIBBLE) +
                        (bits >> PSF_EXT_NIBBLE_SHIFT)) /
                       PSF_EXT_BITS_PER_BYTE;
        }
        return 0;
    case PSF_EXT_OPTIONAL_LENGTH: {
        unsigned offset = schema[PSF_SCHEMA_EXT_15];
        if (!(value & PSF_EXT_OPTIONAL_LENGTH_FLAG)) {
            return offset;
        }
        return offset < bytes && raw[offset] > offset ? raw[offset] : 0;
    }
    case PSF_EXT_COUNTED_16:
        return schema[PSF_SCHEMA_EXT_16] + high * schema[PSF_SCHEMA_EXT_16_STRIDE];
    case PSF_EXT_SIX_BYTE_RECORDS:
        return PSF_EXT_SECOND_VALUE_OFFSET + value * PSF_EXT_FIXED_RECORD_BYTES;
    default:
        return 0;
    }
}
static int subedge_numbers(const cr_stock_psf_t *p, unsigned encoded, size_t at, size_t end,
                           uint8_t number[2], uint32_t *connection) {
    unsigned base = encoded & PSF_LANE_NUMBER_MASK;
    number[0] = number[1] = base == PSF_LANE_NUMBER_DEFERRED ? PSF_LANE_NUMBER_UNKNOWN : base;
    if (!(encoded & PSF_SUB_EXTENSION)) {
        return 1;
    }
    int found = 0;
    for (unsigned i = 0; i < PSF_MAX_SUBEDGE_EXTENSIONS && at < end; ++i) {
        const uint8_t *raw = p->geometry + at;
        unsigned kind = raw[0] & PSF_EXT_KIND_MASK;
        size_t bytes = extension_size(raw, end - at, p->schema);
        if (!bytes || bytes > end - at) {
            return 0;
        }
        if (kind == PSF_EXT_LANE_NUMBERS) {
            if (found || bytes != PSF_EXT_LANE_NUMBERS_BYTES) {
                return 0;
            }
            found = 1;
            number[0] = raw[PSF_EXT_VALUE_OFFSET];
            number[1] = raw[PSF_EXT_SECOND_VALUE_OFFSET];
        } else if (kind == PSF_EXT_CONNECTIONS) {
            if (*connection) {
                return 0;
            }
            *connection = (uint32_t)at;
        }
        if (!(raw[0] & PSF_EXT_MORE)) {
            return 1;
        }
        at += bytes;
    }
    return 0;
}
static int decode_edge(cr_stock_psf_t *p, unsigned index, cr_map_edge_t *e, cr_map_point_t *points,
                       size_t *point_count, cr_stock_psf_lane_numbers_t *lanes) {
    size_t start;
    if (!edge_offset(p, index, &start)) {
        return 0;
    }
    size_t edge_end = p->geometry_bytes;
    int lane_bounds = lanes && p->lane_schema;
    if (lane_bounds && index + 1 < p->geometry[PSF_CLUSTER_EDGES]) {
        lane_bounds = edge_offset(p, index + 1, &edge_end) && edge_end > start;
    }
    const uint8_t *g = p->geometry,
                  *a = p->attributes +
                       (le16(p->attributes + PSF_ATTRIBUTE_TABLE_OFFSET) & PSF_ATTR_OFFSET_MASK) +
                       (size_t)index * p->stride;
    e->id = (p->loaded << PSF_NODE_INDEX_BITS) | index;
    if (!endpoint(p, a, 0, e->nodes) || !endpoint(p, a, 1, e->nodes + 1)) {
        return 0;
    }
    unsigned category = g[start + PSF_ENTRY_FLAGS_OFFSET] & PSF_CATEGORY_MASK;
    e->road_class = category == PSF_CATEGORY_UNKNOWN ? PSF_UNKNOWN_KDK_CLASS : category;
    unsigned flags = g[start + PSF_ENTRY_FLAGS_OFFSET], parts = g[start + PSF_ENTRY_PARTS_OFFSET];
    size_t cursor;
    if (!parts) {
        return 0;
    }
    if (flags & PSF_ENTRY_INDIRECT) {
        if (!range(p->geometry_bytes, start + p->schema[PSF_SCHEMA_ENTRY_HEADER], 1)) {
            return 0;
        }
        cursor = start + g[start + p->schema[PSF_SCHEMA_ENTRY_HEADER]];
    } else {
        static const unsigned mode_bytes[] = {0, 1, 4, 0};
        cursor = start + p->schema[PSF_SCHEMA_ENTRY_HEADER] +
                 mode_bytes[(flags >> PSF_ENTRY_MODE_SHIFT) & PSF_ENTRY_MODE_MASK] +
                 ((flags & PSF_ENTRY_ID) ? PSF_WORD_BYTES : 0);
    }
    size_t first = *point_count;
    int wide = !!(g[PSF_CLUSTER_FLAGS] & PSF_WIDE_COORDINATES);
    cr_map_point_t previous = {0, 0};
    for (unsigned part = 0; part < parts; ++part) {
        if (!range(p->geometry_bytes, cursor, PSF_SUB_HEADER_BYTES)) {
            return 0;
        }
        unsigned sub = g[cursor + PSF_SUB_FLAGS_OFFSET],
                 extension = g[cursor + PSF_SUB_EXTENSION_OFFSET],
                 count = g[cursor + PSF_SUB_COUNT_OFFSET];
        size_t extra =
            cursor + p->schema[PSF_SCHEMA_SUB_HEADER] + (size_t)count * p->schema[PSF_SCHEMA_DELTA];
        if (!range(p->geometry_bytes, cursor, extra - cursor)) {
            return 0;
        }
        cr_map_point_t xy;
        if (sub & PSF_SUB_START_NODE) {
            if (!node_point(p, a[PSF_ATTR_START_NODE], &xy)) {
                return 0;
            }
        } else {
            if (!raw_point(p, extra, wide, &xy)) {
                return 0;
            }
            extra += wide ? PSF_WIDE_XY_BYTES : PSF_NARROW_XY_BYTES;
        }
        if (part && (previous.x != xy.x || previous.y != xy.y)) {
            return 0;
        }
        if (!append(points, point_count, xy, first)) {
            return 0;
        }
        for (unsigned i = 0; i < count; ++i) {
            size_t at = cursor + p->schema[PSF_SCHEMA_SUB_HEADER] + i * p->schema[PSF_SCHEMA_DELTA];
            int dx = g[at] <= INT8_MAX ? g[at] : (int)g[at] - 256,
                dy = g[at + 1] <= INT8_MAX ? g[at + 1] : (int)g[at + 1] - 256;
            xy.x += dx * g[PSF_CLUSTER_MULTIPLIER];
            xy.y += dy * g[PSF_CLUSTER_MULTIPLIER];
            if (xy.x < INT32_MIN || xy.x > INT32_MAX || xy.y < INT32_MIN || xy.y > INT32_MAX ||
                !append(points, point_count, xy, first)) {
                return 0;
            }
        }
        if (sub & PSF_SUB_END_NODE) {
            if (!node_point(p, a[PSF_ATTR_END_NODE], &xy)) {
                return 0;
            }
        } else {
            if (!raw_point(p, extra, wide, &xy)) {
                return 0;
            }
            extra += wide ? PSF_WIDE_XY_BYTES : PSF_NARROW_XY_BYTES;
        }
        if (!append(points, point_count, xy, first)) {
            return 0;
        }
        previous = xy;
        int last = part + 1 == parts;
        size_t ext_at = extra, end = edge_end;
        if (!last) {
            if (extension & PSF_SUB_EXTENSION) {
                if (!range(p->geometry_bytes, extra, PSF_HALF_BYTES)) {
                    return 0;
                }
                ext_at += PSF_HALF_BYTES;
                extra = ext_at + le16(g + extra);
                end = extra;
            }
            if (!range(p->geometry_bytes, cursor, extra - cursor)) {
                return 0;
            }
            cursor = extra;
        }
        if (lane_bounds && (!part || last) && !!(sub & PSF_SUB_FINAL) == last && ext_at <= end &&
            end <= edge_end) {
            uint8_t number[2];
            uint32_t connection = 0;
            if (subedge_numbers(p, extension, ext_at, end, number, &connection)) {
                if (!part) {
                    memcpy(lanes->endpoint[0], number, sizeof(number));
                    lanes->connection[0] = connection;
                }
                if (last) {
                    memcpy(lanes->endpoint[1], number, sizeof(number));
                    lanes->connection[1] = connection;
                }
            }
        }
    }
    e->points = points + first;
    e->count = *point_count - first;
    return e->count >= 1;
}
static int intersects(cr_map_point_t a, cr_map_point_t b, const double bounds[4]) {
    double dx = b.x - a.x, dy = b.y - a.y, enter = 0, leave = 1;
    double directions[] = {-dx, dx, -dy, dy},
           distances[] = {a.x - bounds[0], bounds[2] - a.x, a.y - bounds[1], bounds[3] - a.y};
    for (unsigned i = 0; i < 4; ++i) {
        if (!directions[i]) {
            if (distances[i] < 0) {
                return 0;
            }
            continue;
        }
        double fraction = distances[i] / directions[i];
        if (directions[i] < 0) {
            enter = fmax(enter, fraction);
        } else {
            leave = fmin(leave, fraction);
        }
        if (enter > leave) {
            return 0;
        }
    }
    return 1;
}
int cr_stock_psf_project(int32_t latitude_e7, int32_t longitude_e7, int32_t *x, int32_t *y) {
    if (!x || !y) {
        return 0;
    }
    double lat = (double)latitude_e7 / CP_NAV_COORD_SCALE,
           lon = (double)longitude_e7 / CP_NAV_COORD_SCALE;
    if (fabs(lat) >= 85 || fabs(lon) > 180) {
        return 0;
    }
    double px = lon * 111194.92664492001,
           py = log(tan(.78539816339745 + lat * .00872664625997)) * 6371000.0;
    px += px < 0 ? -.5 : .5;
    py += py < 0 ? -.5 : .5;
    if (!isfinite(px) || !isfinite(py) || px < INT32_MIN || px > INT32_MAX || py < INT32_MIN ||
        py > INT32_MAX) {
        return 0;
    }
    *x = (int32_t)px;
    *y = (int32_t)py;
    return 1;
}
static void record_open_phase(cr_stock_psf_t *p, uint64_t start, uint64_t io_start,
                              uint64_t *read_ms, uint64_t *parse_ms) {
    uint64_t duration = elapsed_ms(start);
    *read_ms = p->io_ms - io_start;
    *parse_ms = duration >= *read_ms ? duration - *read_ms : 0;
}
cr_stock_psf_t *cr_stock_psf_open(const char *path) {
    uint64_t start = clock_ms();
    if (!path) {
        return NULL;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        return NULL;
    }
    struct stat st;
    if (fstat(fileno(file), &st) || !S_ISREG(st.st_mode) || st.st_size < PSF_HEADER_BYTES ||
        (uint64_t)st.st_size > LONG_MAX || (uint64_t)st.st_size > UINT32_MAX) {
        fclose(file);
        return NULL;
    }
    uint64_t allocation_start = clock_ms();
    cr_stock_psf_t *p = calloc(1, sizeof(*p));
    if (!p) {
        fclose(file);
        return NULL;
    }
    p->file = file;
    p->measuring_open = 1;
    p->file_bytes = (uint32_t)st.st_size;
    p->opening.open_ms = allocation_start >= start ? allocation_start - start : 0;
    p->rows = calloc(PSF_MAX_INDEX, sizeof(*p->rows));
    uint8_t *buffer = malloc(PSF_OPEN_BUFFER_BYTES);
    p->opening.allocate_ms = elapsed_ms(allocation_start);
    if (!p->rows || !buffer) {
        free(buffer);
        cr_stock_psf_close(p);
        return NULL;
    }
    uint64_t phase_start = clock_ms(), io_start = p->io_ms;
    int valid = read_schema(p, buffer);
    record_open_phase(p, phase_start, io_start, &p->opening.schema_read_ms,
                      &p->opening.schema_parse_ms);
    if (valid) {
        phase_start = clock_ms();
        io_start = p->io_ms;
        valid = read_index(p, buffer);
        record_open_phase(p, phase_start, io_start, &p->opening.index_read_ms,
                          &p->opening.index_parse_ms);
    }
    free(buffer);
    if (valid) {
        phase_start = clock_ms();
        valid = sort_index(p);
        p->opening.sort_ms = elapsed_ms(phase_start);
    }
    if (!valid) {
        cr_stock_psf_close(p);
        return NULL;
    }
    p->opening.read_ms = elapsed_ms(start);
    p->opening.read_calls = p->io_calls;
    p->opening.read_bytes = p->io_bytes;
    p->opening.index_rows = p->count;
    p->measuring_open = 0;
    return p;
}
void cr_stock_psf_open_timing(const cr_stock_psf_t *p, cr_stock_psf_open_timing_t *timing) {
    *timing = p->opening;
}
void cr_stock_psf_close(cr_stock_psf_t *p) {
    if (!p) {
        return;
    }
    if (p->file) {
        fclose(p->file);
    }
    free(p->rows);
    free(p->attributes);
    free(p->geometry);
    free(p);
}
void cr_stock_psf_area_free(cr_stock_psf_area_t *a) {
    if (!a) {
        return;
    }
    free(a->edges);
    free(a->points);
    free(a->lane_numbers);
    memset(a, 0, sizeof(*a));
}
static double psf_ground_scale(const struct cp_nav_fix *fix) {
    return cos((double)fix->latitude_e7 / CP_NAV_COORD_SCALE * .01745329252);
}
static double psf_query_radius(const struct cp_nav_fix *fix, double distance_m) {
    return ceil(fmax(PSF_QUERY_MIN_RADIUS_M, distance_m + PSF_QUERY_EXTRA_RADIUS_M) /
                psf_ground_scale(fix));
}
int cr_stock_psf_query(cr_stock_psf_t *p, const struct cp_nav_fix *fix, double distance_m,
                       cr_stock_psf_area_t *out) {
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!p || !fix || !fix->valid || !fix->source_epoch || !isfinite(distance_m) ||
        distance_m < 0 || distance_m > CR_MAP_MAX_LOOKAHEAD_M ||
        !cr_stock_psf_project(fix->latitude_e7, fix->longitude_e7, &out->origin_x,
                              &out->origin_y)) {
        return 0;
    }
    out->ground_scale = psf_ground_scale(fix);
    double radius = psf_query_radius(fix, distance_m);
    double bounds[] = {out->origin_x - radius, out->origin_y - radius, out->origin_x + radius,
                       out->origin_y + radius};
    out->edges = calloc(CR_MAP_MAX_EDGES, sizeof(*out->edges));
    out->points = calloc(PSF_MAX_POINTS, sizeof(*out->points));
    if (p->lane_schema) {
        out->lane_numbers = calloc(CR_MAP_MAX_EDGES, sizeof(*out->lane_numbers));
    }
    psf_node_t *nodes = calloc(PSF_MAX_NODES, sizeof(*nodes));
    if (!out->edges || !out->points || !nodes) {
        goto failed;
    }
    size_t count = 0, points = 0, node_count = 0, candidates = 0;
    for (size_t r = 0; r < p->count; ++r) {
        const int32_t *b = p->rows[r].bounds;
        if (b[0] > bounds[2] || b[1] > bounds[3] || b[2] < bounds[0] || b[3] < bounds[1]) {
            continue;
        }
        if (++candidates > PSF_MAX_CANDIDATES || !load_cluster(p, p->rows + r) ||
            !add_nodes(p, nodes, &node_count)) {
            goto failed;
        }
        for (unsigned index = 0; index < p->geometry[PSF_CLUSTER_EDGES]; ++index) {
            size_t first = points;
            cr_map_edge_t edge = {0};
            cr_stock_psf_lane_numbers_t lanes = {0};
            memset(lanes.endpoint, PSF_LANE_NUMBER_UNKNOWN, sizeof(lanes.endpoint));
            if (!decode_edge(p, index, &edge, out->points, &points,
                             out->lane_numbers ? &lanes : NULL)) {
                goto failed;
            }
            int hit = edge.count == 1 ? intersects(edge.points[0], edge.points[0], bounds) : 0;
            for (size_t i = 1; i < edge.count; ++i) {
                hit |= intersects(edge.points[i - 1], edge.points[i], bounds);
            }
            if (!hit) {
                points = first;
                continue;
            }
            if (count == CR_MAP_MAX_EDGES) {
                goto failed;
            }
            if (out->lane_numbers) {
                out->lane_numbers[count] = lanes;
            }
            out->edges[count++] = edge;
        }
    }
    qsort(nodes, node_count, sizeof(*nodes), node_compare);
    for (size_t i = 0; i < count; ++i) {
        for (unsigned end = 0; end < 2; ++end) {
            psf_node_t key = {out->edges[i].nodes[end], 0, 0};
            psf_node_t *node = bsearch(&key, nodes, node_count, sizeof(*nodes), node_compare);
            if (!node) {
                const psf_row_t *row = find_row(p, key.id >> PSF_NODE_INDEX_BITS);
                if (!row || ++candidates > PSF_MAX_CANDIDATES || !load_cluster(p, row) ||
                    !add_nodes(p, nodes, &node_count)) {
                    goto failed;
                }
                qsort(nodes, node_count, sizeof(*nodes), node_compare);
                node = bsearch(&key, nodes, node_count, sizeof(*nodes), node_compare);
            }
            const cr_map_edge_t *e = out->edges + i;
            cr_map_point_t xy = e->points[end ? e->count - 1 : 0];
            if (!node || xy.x != node->x || xy.y != node->y) {
                goto failed;
            }
        }
    }
    free(nodes);
    nodes = NULL;
    for (size_t i = 0; i < points; ++i) {
        out->points[i].x = (out->points[i].x - out->origin_x) * out->ground_scale;
        out->points[i].y = (out->points[i].y - out->origin_y) * out->ground_scale;
    }
    out->graph.edges = out->edges;
    out->graph.count = count;
    for (unsigned i = 0; i < 4; ++i) {
        out->graph.bounds[i] =
            (bounds[i] - (i % 2 ? out->origin_y : out->origin_x)) * out->ground_scale;
    }
    if (!count) {
        cr_stock_psf_area_free(out);
        return 0;
    }
    return 1;
failed:
    free(nodes);
    cr_stock_psf_area_free(out);
    return 0;
}
static int node_reference(const cr_stock_psf_t *p, const uint8_t *block, size_t bytes,
                          uint32_t node, unsigned selector, uint32_t *target) {
    unsigned index = node & PSF_NODE_INDEX_MASK;
    size_t table = le16(p->node_schema), incident = le16(p->node_schema + PSF_HALF_BYTES);
    if (!table || !incident || bytes <= PSF_ATTRIBUTE_NODES_OFFSET ||
        index >= block[PSF_ATTRIBUTE_NODES_OFFSET]) {
        return 0;
    }
    int packed = !!(le16(block + PSF_ATTRIBUTE_TABLE_OFFSET) & PSF_ATTRIBUTE_PACKED_NODES);
    unsigned group = packed ? index / PSF_NODE_PACKED_GROUP : index;
    size_t address = table + group * PSF_HALF_BYTES;
    if (!range(bytes, address, PSF_HALF_BYTES)) {
        return 0;
    }
    size_t at = le16(block + address);
    if (packed && index % PSF_NODE_PACKED_GROUP) {
        address = table + index + PSF_NODE_PACKED_BANK - group;
        if (!range(bytes, address, PSF_BYTE_BYTES)) {
            return 0;
        }
        at += block[address];
    }
    if (!range(bytes, at, PSF_BYTE_BYTES)) {
        return 0;
    }
    unsigned local = block[at] >> PSF_NODE_INCIDENT_LOCAL_SHIFT;
    unsigned foreign = block[at] & PSF_NODE_INCIDENT_FOREIGN_MASK;
    at += incident;
    if (selector >= local + foreign || !range(bytes, at, local + foreign * PSF_WORD_BYTES)) {
        return 0;
    }
    *target = selector < local ? (node & ~(uint32_t)PSF_NODE_INDEX_MASK) | block[at + selector]
                               : le32(block + at + local + (selector - local) * PSF_WORD_BYTES);
    return 1;
}
typedef struct {
    const uint8_t *rows;
    unsigned count, mask;
} psf_connection_table_t;

static int connection_table(const cr_stock_psf_t *p, const uint8_t *raw, size_t available,
                            int toward_end, psf_connection_table_t *out) {
    if (available < PSF_CONNECTION_HEADER_BYTES ||
        (raw[0] & PSF_EXT_KIND_MASK) != PSF_EXT_CONNECTIONS ||
        le16(p->schema + PSF_SCHEMA_GEOMETRY_RECORD) != PSF_CONNECTION_HEADER_BYTES ||
        p->schema[PSF_SCHEMA_GEOMETRY_EXTRA] != PSF_CONNECTION_ROW_BYTES) {
        return 0;
    }
    size_t size = le16(raw + PSF_EXT_VALUE_OFFSET);
    unsigned rows = raw[PSF_CONNECTION_ROW_COUNT_OFFSET];
    unsigned groups = raw[PSF_CONNECTION_GROUP_COUNT_OFFSET];
    if (size > available || !range(size, PSF_CONNECTION_HEADER_BYTES, groups)) {
        return 0;
    }
    unsigned references = 0;
    for (unsigned i = 0; i < groups; ++i) {
        unsigned cumulative = raw[PSF_CONNECTION_HEADER_BYTES + i];
        if (cumulative < references) {
            return 0;
        }
        references = cumulative;
    }
    size_t start = PSF_CONNECTION_HEADER_BYTES + groups + references * PSF_WORD_BYTES;
    if (start + rows * PSF_CONNECTION_ROW_BYTES != size) {
        return 0;
    }
    for (unsigned i = 0; i < rows; ++i) {
        unsigned flags = raw[start + i * PSF_CONNECTION_ROW_BYTES];
        if ((flags & PSF_CONNECTION_EXPLICIT_REFERENCES) &&
            (flags >> PSF_CONNECTION_SELECTOR_SHIFT) >= groups) {
            return 0;
        }
    }
    out->rows = raw + start;
    out->count = rows;
    out->mask = le16(raw + PSF_CONNECTION_MASK_OFFSET + (toward_end ? 0 : PSF_HALF_BYTES));
    return 1;
}

/* Native lane ordinals run right to left. The forward mask ranks low bits
 * first, the reverse mask high bits first. Return the physical panel order. */
static int lane_bits(unsigned mask, int toward_end, unsigned count, unsigned *bits) {
    unsigned found = 0;
    for (unsigned bit = 0; bit < PSF_CONNECTION_MASK_BITS; ++bit) {
        if (mask & (1u << bit)) {
            if (found == count) {
                return 0;
            }
            bits[toward_end ? count - 1 - found : found] = bit;
            ++found;
        }
    }
    return found == count;
}

typedef struct {
    cr_stock_psf_lane_split_t split;
    unsigned destination[CR_PSF_SPLIT_BRANCHES][CR_PSF_SPLIT_LANES];
} psf_split_links_t;

static int direct_split(const cr_stock_psf_t *p, const uint8_t *raw, size_t available, int end,
                        const uint8_t *block, size_t block_bytes, uint32_t node,
                        psf_split_links_t *out) {
    psf_connection_table_t table;
    unsigned bits[CR_PSF_SPLIT_LANES];
    if (!connection_table(p, raw, available, end, &table) ||
        !lane_bits(table.mask, end, CR_PSF_SPLIT_LANES, bits)) {
        return 0;
    }
    psf_split_links_t links = {0};
    for (unsigned i = 0; i < table.count; ++i) {
        const uint8_t *row = table.rows + i * PSF_CONNECTION_ROW_BYTES;
        unsigned flags = row[0];
        if (!!(flags & PSF_CONNECTION_AT_END) != end) {
            continue;
        }
        unsigned fields = row[PSF_CONNECTION_ROW_FIELDS_OFFSET];
        unsigned bit = fields & PSF_CONNECTION_LANE_MASK;
        unsigned lane = bit == bits[1];
        uint32_t target;
        if (bit != bits[lane] ||
            (flags & (PSF_CONNECTION_EXPLICIT_REFERENCES | PSF_CONNECTION_ALTERNATE_ROLE |
                      PSF_CONNECTION_ADDITIONAL_FLAG)) ||
            !node_reference(p, block, block_bytes, node, flags >> PSF_CONNECTION_SELECTOR_SHIFT,
                            &target) ||
            !target) {
            return 0;
        }
        unsigned branch = 0;
        while (branch < CR_PSF_SPLIT_BRANCHES && links.split.edge_id[branch] &&
               links.split.edge_id[branch] != target) {
            ++branch;
        }
        unsigned member = 1u << lane;
        if (branch == CR_PSF_SPLIT_BRANCHES || (links.split.members[branch] & member)) {
            return 0;
        }
        links.split.edge_id[branch] = target;
        links.split.members[branch] |= member;
        links.destination[branch][lane] = fields >> PSF_CONNECTION_DESTINATION_SHIFT;
    }
    unsigned left = links.split.members[0], right = links.split.members[1];
    if (!left || !right || left == right || (left | right) != (1u << CR_PSF_SPLIT_LANES) - 1) {
        return 0;
    }
    *out = links;
    return 1;
}

static int shared_destinations(cr_stock_psf_t *p, uint32_t edge_id, uint32_t at, int at_end,
                               unsigned members, const unsigned *destination, unsigned count) {
    const psf_row_t *row = find_row(p, edge_id >> PSF_NODE_INDEX_BITS);
    psf_connection_table_t table;
    unsigned bits[CR_PSF_SPLIT_LANES];
    int toward_end = !at_end; /* Travel leaves the junction on the target edge. */
    if (!at || !row || !load_cluster(p, row) || !range(p->geometry_bytes, at, PSF_BYTE_BYTES) ||
        !connection_table(p, p->geometry + at, p->geometry_bytes - at, toward_end, &table) ||
        !lane_bits(table.mask, toward_end, count, bits)) {
        return 0;
    }
    unsigned present = 0, target = 0;
    for (unsigned i = 0; i < table.count; ++i) {
        const uint8_t *record = table.rows + i * PSF_CONNECTION_ROW_BYTES;
        if (!!(record[0] & PSF_CONNECTION_AT_END) == toward_end) {
            present |= 1u << (record[PSF_CONNECTION_ROW_FIELDS_OFFSET] & PSF_CONNECTION_LANE_MASK);
        }
    }
    for (unsigned lane = 0; lane < CR_PSF_SPLIT_LANES; ++lane) {
        if (!(members & (1u << lane))) {
            continue;
        }
        if (target == count || destination[lane] != bits[target] ||
            !(present & (1u << destination[lane]))) {
            return 0;
        }
        ++target;
    }
    return target == count;
}
int cr_stock_psf_lane_split(cr_stock_psf_t *p, const cr_stock_psf_area_t *area,
                            const cr_map_match_t *match, cr_stock_psf_lane_split_t *out) {
    memset(out, 0, sizeof(*out));
    if (!p || !area->lane_numbers || match->reason != CR_MAP_MATCHED) {
        return 0;
    }
    size_t entry = 0;
    while (entry < area->graph.count && area->edges[entry].id != match->incoming_edge_id) {
        ++entry;
    }
    if (entry == area->graph.count) {
        return 0;
    }
    const cr_map_edge_t *edge = area->edges + entry;
    int end = edge->nodes[1] == match->node_id;
    if (edge->nodes[end] != match->node_id || edge->nodes[!end] == match->node_id) {
        return 0;
    }
    uint32_t at = area->lane_numbers[entry].connection[end];
    const psf_row_t *row = find_row(p, edge->id >> PSF_NODE_INDEX_BITS);
    if (!at || !row || !load_cluster(p, row) || !range(p->geometry_bytes, at, PSF_BYTE_BYTES)) {
        return 0;
    }
    uint8_t *foreign = NULL;
    const uint8_t *attributes = p->attributes;
    size_t bytes = p->attribute_bytes;
    uint32_t node_cluster = match->node_id >> PSF_NODE_INDEX_BITS;
    if (node_cluster != row->id) {
        const psf_row_t *node_row = find_row(p, node_cluster);
        if (!node_row ||
            !decompress(p, node_row->attributes, node_row->attribute_bytes, &foreign, &bytes)) {
            return 0;
        }
        attributes = foreign;
    }
    psf_split_links_t links;
    int valid = direct_split(p, p->geometry + at, p->geometry_bytes - at, end, attributes, bytes,
                             match->node_id, &links);
    free(foreign);
    if (!valid || (links.split.edge_id[0] != match->outgoing_edge_id &&
                   links.split.edge_id[1] != match->outgoing_edge_id)) {
        return 0;
    }
    unsigned shared = links.split.members[0] & links.split.members[1];
    for (unsigned branch = 0; branch < CR_PSF_SPLIT_BRANCHES; ++branch) {
        uint32_t target = links.split.edge_id[branch];
        unsigned members = links.split.members[branch];
        unsigned count = members == (1u << CR_PSF_SPLIT_LANES) - 1 ? CR_PSF_SPLIT_LANES : 1;
        if (target == edge->id) {
            return 0;
        }
        size_t i = 0;
        while (i < area->graph.count && area->edges[i].id != target) {
            ++i;
        }
        if (i == area->graph.count) {
            return 0;
        }
        const cr_map_edge_t *outgoing = area->edges + i;
        int at_end = outgoing->nodes[1] == match->node_id;
        if ((outgoing->nodes[0] == match->node_id) == at_end) {
            return 0;
        }
        const cr_stock_psf_lane_numbers_t *lanes = area->lane_numbers + i;
        const uint8_t *number = lanes->endpoint[at_end];
        if (number[0] != count || number[1] != count ||
            (shared && !shared_destinations(p, target, lanes->connection[at_end], at_end, members,
                                            links.destination[branch], count))) {
            return 0;
        }
    }
    *out = links.split;
    return 1;
}

enum { PSF_CATALOG_MAPS = 128, PSF_CATALOG_BOXES = 128 };
typedef struct {
    char path[PSF_PATH_BYTES];
    struct stat identity;
    int32_t bounds[PSF_CATALOG_BOXES][4];
    size_t count;
} psf_catalog_map_t;
struct cr_stock_psf_catalog {
    size_t count;
    unsigned truncated; /* CR_STOCK_PSF_CATALOG_* reasons; found regions remain usable */
    psf_catalog_map_t maps[PSF_CATALOG_MAPS];
};

static int same_map_file(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtime == b->st_mtime;
}
static int ends_with(const char *name, const char *suffix) {
    size_t n = strlen(name), length = strlen(suffix);
    return n >= length && !strcmp(name + n - length, suffix);
}
static int catalog_add(cr_stock_psf_catalog_t *catalog, const char *path, const struct stat *st) {
    if (!ends_with(path, "_Basic.psf") || ends_with(path, "WorldCartographicLayer_Basic.psf")) {
        return 1;
    }
    for (size_t i = 0; i < catalog->count; ++i) {
        if (!strcmp(catalog->maps[i].path, path) ||
            (st->st_ino && same_map_file(&catalog->maps[i].identity, st))) {
            return 1;
        }
    }
    cr_stock_psf_t *p = cr_stock_psf_open(path);
    if (!p) {
        return 1; /* Unsupported format or index. */
    }
    struct stat opened;
    if (fstat(fileno(p->file), &opened) || !same_map_file(st, &opened)) {
        cr_stock_psf_close(p);
        catalog->truncated |= CR_STOCK_PSF_CATALOG_CHANGED;
        return 1; /* Replaced during discovery; the next scan sees the new file. */
    }
    if (catalog->count == PSF_CATALOG_MAPS) {
        cr_stock_psf_close(p);
        catalog->truncated |= CR_STOCK_PSF_CATALOG_FULL;
        return 0;
    }
    psf_catalog_map_t *map = catalog->maps + catalog->count++;
    memcpy(map->path, path, strlen(path) + 1);
    map->identity = opened;
    /* Envelopes of consecutive validated master rectangles are a bounded
     * prefilter. They cannot exclude a block that the full query would use. */
    size_t stride = (p->count + PSF_CATALOG_BOXES - 1) / PSF_CATALOG_BOXES;
    for (size_t i = 0; i < p->count; ++i) {
        int32_t *box = map->bounds[i / stride];
        const int32_t *bounds = p->rows[i].bounds;
        if (i % stride == 0) {
            memcpy(box, bounds, sizeof(map->bounds[0]));
            ++map->count;
        } else {
            for (unsigned axis = 0; axis < 2; ++axis) {
                if (bounds[axis] < box[axis]) {
                    box[axis] = bounds[axis];
                }
                if (bounds[axis + 2] > box[axis + 2]) {
                    box[axis + 2] = bounds[axis + 2];
                }
            }
        }
    }
    cr_stock_psf_close(p);
    return 1;
}
static int scan_catalog(cr_stock_psf_catalog_t *catalog, const char *path, unsigned depth,
                        unsigned *entries) {
    struct stat st;
    if (depth > PSF_SEARCH_DEPTH) {
        catalog->truncated |= CR_STOCK_PSF_CATALOG_DEPTH_LIMIT;
        return 1;
    }
    if (lstat(path, &st)) {
        if (errno != ENOENT && errno != ENOTDIR) {
            catalog->truncated |= CR_STOCK_PSF_CATALOG_UNREADABLE;
        }
        return 1;
    }
    if (S_ISREG(st.st_mode)) {
        return catalog_add(catalog, path, &st);
    }
    if (!S_ISDIR(st.st_mode)) {
        return 1;
    }
    DIR *dir = opendir(path);
    if (!dir) {
        /* An unreadable subtree cannot hide the readable regions. */
        catalog->truncated |= CR_STOCK_PSF_CATALOG_UNREADABLE;
        return 1;
    }
    int complete = 1;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno) {
                catalog->truncated |= CR_STOCK_PSF_CATALOG_UNREADABLE;
            }
            break;
        }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        char name[PSF_PATH_BYTES];
        int n = snprintf(name, sizeof(name), "%s/%s", path, entry->d_name);
        if (++*entries > PSF_SEARCH_ENTRIES) {
            catalog->truncated |= CR_STOCK_PSF_CATALOG_ENTRY_LIMIT;
            complete = 0;
            break;
        }
        if (n < 0 || (size_t)n >= sizeof(name)) {
            catalog->truncated |= CR_STOCK_PSF_CATALOG_UNREADABLE;
            continue;
        }
        if (!scan_catalog(catalog, name, depth + 1, entries)) {
            complete = 0;
            break;
        }
    }
    closedir(dir);
    return complete;
}
cr_stock_psf_catalog_t *cr_stock_psf_catalog_scan(const char *const *roots, size_t count) {
    cr_stock_psf_catalog_t *catalog = calloc(1, sizeof(*catalog));
    if (!catalog) {
        return NULL;
    }
    unsigned entries = 0;
    /* Discovery limits stop the walk but keep every validated region found.
     * The caller reports truncated() so incomplete coverage is visible. */
    for (size_t i = 0; i < count; ++i) {
        if (strlen(roots[i]) >= PSF_PATH_BYTES) {
            catalog->truncated |= CR_STOCK_PSF_CATALOG_UNREADABLE;
            continue;
        }
        if (!scan_catalog(catalog, roots[i], 0, &entries)) {
            break;
        }
    }
    if (!catalog->count) {
        free(catalog);
        return NULL;
    }
    return catalog;
}
cr_stock_psf_catalog_t *cr_stock_psf_catalog_scan_stock(void) {
    static const char *const roots[] = {"/mnt/navdb", "/fs/sda0/navDatabase"};
    return cr_stock_psf_catalog_scan(roots, sizeof(roots) / sizeof(roots[0]));
}
void cr_stock_psf_catalog_free(cr_stock_psf_catalog_t *catalog) {
    free(catalog);
}
size_t cr_stock_psf_catalog_count(const cr_stock_psf_catalog_t *catalog) {
    return catalog ? catalog->count : 0;
}
unsigned cr_stock_psf_catalog_truncated(const cr_stock_psf_catalog_t *catalog) {
    return catalog ? catalog->truncated : 0;
}
int cr_stock_psf_catalog_current(const cr_stock_psf_catalog_t *catalog, size_t index) {
    if (index >= cr_stock_psf_catalog_count(catalog)) {
        return 0;
    }
    const psf_catalog_map_t *map = catalog->maps + index;
    struct stat current;
    return lstat(map->path, &current) == 0 && S_ISREG(current.st_mode) &&
           same_map_file(&map->identity, &current);
}
cr_stock_psf_t *cr_stock_psf_catalog_open(const cr_stock_psf_catalog_t *catalog, size_t index) {
    if (!cr_stock_psf_catalog_current(catalog, index)) {
        return NULL;
    }
    cr_stock_psf_t *p = cr_stock_psf_open(catalog->maps[index].path);
    struct stat opened;
    if (p && (fstat(fileno(p->file), &opened) ||
              !same_map_file(&catalog->maps[index].identity, &opened))) {
        cr_stock_psf_close(p);
        return NULL;
    }
    return p;
}
int cr_stock_psf_catalog_covers(const cr_stock_psf_catalog_t *catalog, size_t index,
                                const struct cp_nav_fix *fix, double distance_m) {
    int32_t x, y;
    if (index >= cr_stock_psf_catalog_count(catalog) || !fix || !fix->valid ||
        !isfinite(distance_m) || distance_m < 0 || distance_m > CR_MAP_MAX_LOOKAHEAD_M ||
        !cr_stock_psf_project(fix->latitude_e7, fix->longitude_e7, &x, &y)) {
        return 0;
    }
    double radius = psf_query_radius(fix, distance_m);
    const psf_catalog_map_t *map = catalog->maps + index;
    for (size_t i = 0; i < map->count; ++i) {
        const int32_t *b = map->bounds[i];
        if (b[0] <= x + radius && b[2] >= x - radius && b[1] <= y + radius && b[3] >= y - radius) {
            return 1;
        }
    }
    return 0;
}
