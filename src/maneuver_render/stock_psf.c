#include "stock_psf.h"
#include "stock_psf_format.h"
#include "../../third_party/lzma/LzmaDec.h"
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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
    uint8_t *attributes, *geometry;
    size_t attribute_bytes, geometry_bytes;
    uint32_t loaded;
    int loaded_valid;
};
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
    return range(p->file_bytes, at, bytes) && !fseek(p->file, (long)at, SEEK_SET) &&
           fread(out, 1, bytes, p->file) == bytes;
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
static int read_index(cr_stock_psf_t *p) {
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
            for (uint32_t i = 0; i < count; ++i) {
                uint8_t bytes[PSF_MASTER_BYTES];
                if (!read_at(p, cursor + PSF_PAGE_BYTES + i * PSF_MASTER_BYTES, bytes,
                             sizeof(bytes))) {
                    return 0;
                }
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
            uint8_t count[4];
            if (!read_at(p, cursor, count, sizeof(count)) || le32(count) != pages) {
                return 0;
            }
            cursor += PSF_WORD_BYTES;
            for (size_t page = 0; page < pages; ++page) {
                uint8_t bytes[PSF_PAGE_DIRECTORY_BYTES];
                if (!read_at(p, cursor, bytes, sizeof(bytes))) {
                    return 0;
                }
                cursor += sizeof(bytes);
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
    qsort(p->rows, p->count, sizeof(*p->rows), row_compare);
    for (size_t i = 1; i < p->count; ++i) {
        if (p->rows[i - 1].id == p->rows[i].id) {
            return 0;
        }
    }
    return 1;
}
static int read_schema(cr_stock_psf_t *p) {
    static const struct {
        uint16_t key;
        uint8_t at, width;
    } fields[] = {{PSF_ATTR_STRIDE_PROPERTY, 0, 2}, {PSF_PROP_TABLE, 0, 2},
                  {PSF_PROP_ENTRY_HEADER, 4, 1},    {PSF_PROP_NODE_NARROW, 2, 1},
                  {PSF_PROP_NODE_WIDE, 3, 1},       {PSF_PROP_GEOMETRY_RECORD, 6, 2},
                  {PSF_PROP_GEOMETRY_EXTRA, 8, 1},  {PSF_PROP_SUB_HEADER, 9, 1},
                  {PSF_PROP_POINT_DELTA, 10, 1},    {PSF_PROP_EXTRA_141, 11, 1},
                  {PSF_PROP_EXTRA_142, 12, 1},      {PSF_PROP_EXTRA_143, 13, 1},
                  {PSF_PROP_EXTRA_144, 14, 1},      {PSF_PROP_EXTRA_154, 15, 1},
                  {PSF_PROP_EXTRA_155, 16, 1},      {PSF_PROP_EXTRA_156, 17, 1}};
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
    uint32_t end = at + size, seen = 0, all = (1u << (sizeof(fields) / sizeof(fields[0]))) - 1;
    while (seen != all) {
        uint8_t bytes[4];
        if (!range(end, at, 4) || !read_at(p, at, bytes, 4)) {
            return 0;
        }
        at += 4;
        unsigned key = le16(bytes), kind = le16(bytes + 2), width = 0;
        if (kind == PSF_META_BYTE) {
            width = 1;
        } else if (kind == PSF_META_HALF) {
            width = 2;
        } else if (kind == PSF_META_WORD) {
            width = 4;
        }
        if (width) {
            if (!range(end, at, width) || !read_at(p, at, bytes, width)) {
                return 0;
            }
            for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
                if (key == fields[i].key) {
                    if ((seen & (1u << i)) || width != fields[i].width) {
                        return 0;
                    }
                    if (!i) {
                        p->stride = le16(bytes);
                    } else {
                        memcpy(p->schema + fields[i].at, bytes, width);
                    }
                    seen |= 1u << i;
                }
            }
            at += width;
        } else {
            if (kind == PSF_META_BYTES) {
                width = 1;
            } else if (kind == PSF_META_HALVES) {
                width = 2;
            } else if (kind == PSF_META_WORDS) {
                width = 4;
            } else {
                return 0;
            }
            if (!range(end, at, 2) || !read_at(p, at, bytes, 2)) {
                return 0;
            }
            size_t bytes_to_skip = (size_t)le16(bytes) * width + 2;
            if (!range(end, at, bytes_to_skip)) {
                return 0;
            }
            at += (uint32_t)bytes_to_skip;
        }
    }
    return p->stride >= PSF_ATTR_END_NODE + 1 &&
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
static int decode_edge(cr_stock_psf_t *p, unsigned index, cr_map_edge_t *e, cr_map_point_t *points,
                       size_t *point_count) {
    size_t start;
    if (!edge_offset(p, index, &start)) {
        return 0;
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
        if (part + 1 < parts) {
            if (extension & PSF_SUB_EXTENSION) {
                if (!range(p->geometry_bytes, extra, 2)) {
                    return 0;
                }
                extra += PSF_HALF_BYTES + le16(g + extra);
            }
            if (!range(p->geometry_bytes, cursor, extra - cursor)) {
                return 0;
            }
            cursor = extra;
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
cr_stock_psf_t *cr_stock_psf_open(const char *path) {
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
    cr_stock_psf_t *p = calloc(1, sizeof(*p));
    if (!p) {
        fclose(file);
        return NULL;
    }
    p->file = file;
    p->file_bytes = (uint32_t)st.st_size;
    p->rows = calloc(PSF_MAX_INDEX, sizeof(*p->rows));
    if (!p->rows || !read_schema(p) || !read_index(p)) {
        cr_stock_psf_close(p);
        return NULL;
    }
    return p;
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
    memset(a, 0, sizeof(*a));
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
    out->ground_scale = cos((double)fix->latitude_e7 / CP_NAV_COORD_SCALE * .01745329252);
    double radius = ceil(fmax(PSF_QUERY_MIN_RADIUS_M, distance_m + PSF_QUERY_EXTRA_RADIUS_M) /
                         out->ground_scale);
    double bounds[] = {out->origin_x - radius, out->origin_y - radius, out->origin_x + radius,
                       out->origin_y + radius};
    out->edges = calloc(CR_MAP_MAX_EDGES, sizeof(*out->edges));
    out->points = calloc(PSF_MAX_POINTS, sizeof(*out->points));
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
            if (!decode_edge(p, index, &edge, out->points, &points)) {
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
static cr_stock_psf_t *search_stock(const char *path, unsigned depth, unsigned *entries) {
    if (depth > PSF_SEARCH_DEPTH || *entries >= PSF_SEARCH_ENTRIES) {
        return NULL;
    }
    DIR *directory = opendir(path);
    if (!directory) {
        return NULL;
    }
    cr_stock_psf_t *found = NULL;
    struct dirent *entry;
    while (!found && *entries < PSF_SEARCH_ENTRIES && (entry = readdir(directory)) != NULL) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
            continue;
        }
        ++*entries;
        char name[PSF_PATH_BYTES];
        int n = snprintf(name, sizeof(name), "%s/%s", path, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(name)) {
            continue;
        }
        struct stat st;
        if (lstat(name, &st)) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            found = search_stock(name, depth + 1, entries);
        } else if (S_ISREG(st.st_mode) && !strcmp(entry->d_name, "BalticStates_Basic.psf")) {
            found = cr_stock_psf_open(name);
        }
    }
    closedir(directory);
    return found;
}
cr_stock_psf_t *cr_stock_psf_open_stock(void) {
    static const char *roots[] = {"/fs/sda0/navDatabase", "/mnt/navdb"};
    unsigned entries = 0;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); ++i) {
        cr_stock_psf_t *p = search_stock(roots[i], 0, &entries);
        if (p) {
            return p;
        }
    }
    return NULL;
}
