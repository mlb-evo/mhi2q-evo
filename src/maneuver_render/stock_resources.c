#include "stock_resources.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PATH_BYTES = 2048, XML_BYTES = 65536, TAG_BYTES = 32, ATTR_BYTES = 1024, ATTR_COUNT = 12 };
static int space(unsigned char c) {
    return c == ' ' || c == '\r' || c == '\n' || c == '\t';
}
static int letter(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static int name_char(unsigned char c) {
    return letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == ':';
}
static unsigned char lower(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

void cr_stock_blob_free(cr_stock_blob_t *blob) {
    if (blob) {
        free(blob->data);
        memset(blob, 0, sizeof(*blob));
    }
}
int cr_stock_resource_read(const char *root, const char *name, cr_stock_blob_t *out) {
    char path[PATH_BYTES];
    size_t used, component, i;
    FILE *file;
    long size;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!root || !*root || !name || !*name) {
        return 0;
    }
    used = strlen(root);
    if (used + 2 >= sizeof(path)) {
        return 0;
    }
    memcpy(path, root, used);
    path[used++] = '/';
    component = used;
    for (i = 0;; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c == '\\') {
            c = '/';
        }
        if (!c || c == '/') {
            size_t length = used - component;
            if (!length || (length == 1 && path[component] == '.') ||
                (length == 2 && path[component] == '.' && path[component + 1] == '.')) {
                return 0;
            }
            component = used + 1;
        }
        if (used + 1 >= sizeof(path) || c >= 127 || (c && c < 32) || c == ':') {
            return 0;
        }
        path[used++] = (char)lower(c);
        if (!c) {
            break;
        }
    }
    file = fopen(path, "rb");
    if (!file) {
        return 0;
    }
    if (fseek(file, 0, SEEK_END) || (size = ftell(file)) <= 0 || size > CR_STOCK_MAX_FILE_BYTES ||
        fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return 0;
    }
    out->data = malloc((size_t)size);
    if (!out->data) {
        fclose(file);
        return 0;
    }
    out->size = (size_t)size;
    if (fread(out->data, 1, out->size, file) != out->size || fgetc(file) != EOF || ferror(file)) {
        fclose(file);
        cr_stock_blob_free(out);
        return 0;
    }
    if (fclose(file)) {
        cr_stock_blob_free(out);
        return 0;
    }
    return 1;
}

typedef struct {
    char key[TAG_BYTES], value[ATTR_BYTES];
} attribute_t;
typedef struct {
    char name[TAG_BYTES];
    attribute_t attrs[ATTR_COUNT];
    size_t count;
    int close, empty;
} tag_t;
typedef struct {
    const char *p, *end;
} cursor_t;
static void skip_space(cursor_t *c) {
    while (c->p < c->end && space((unsigned char)*c->p)) {
        ++c->p;
    }
}
static int starts(cursor_t *c, const char *s) {
    size_t n = strlen(s);
    return (size_t)(c->end - c->p) >= n && !memcmp(c->p, s, n);
}
static int identifier(cursor_t *c, char *out, size_t cap) {
    size_t n = 0;
    if (c->p == c->end || !letter((unsigned char)*c->p)) {
        return 0;
    }
    while (c->p < c->end && name_char((unsigned char)*c->p)) {
        if (n + 1 >= cap) {
            return 0;
        }
        out[n++] = *c->p++;
    }
    out[n] = 0;
    return 1;
}
static int quoted(cursor_t *c, char *out, size_t cap) {
    size_t n = 0;
    char quote;
    if (c->p == c->end || (*c->p != '\'' && *c->p != '"')) {
        return 0;
    }
    quote = *c->p++;
    while (c->p < c->end && *c->p != quote) {
        unsigned char value = (unsigned char)*c->p++;
        if (value == '&') {
            static const char *entities[] = {"amp;", "lt;", "gt;", "quot;", "apos;"};
            static const char values[] = {'&', '<', '>', '"', '\''};
            size_t i;
            for (i = 0; i < sizeof(values); ++i) {
                if (starts(c, entities[i])) {
                    break;
                }
            }
            if (i == sizeof(values)) {
                return 0;
            }
            value = (unsigned char)values[i];
            c->p += strlen(entities[i]);
        } else if (value == '<' || value < 32 || value >= 127) {
            return 0;
        }
        if (n + 1 >= cap) {
            return 0;
        }
        out[n++] = (char)value;
    }
    if (c->p == c->end) {
        return 0;
    }
    ++c->p;
    out[n] = 0;
    return 1;
}
static int misc(cursor_t *c) {
    for (;;) {
        skip_space(c);
        if (!starts(c, "<!--")) {
            return 1;
        }
        c->p += 4;
        while (c->p < c->end && !starts(c, "--")) {
            ++c->p;
        }
        if (!starts(c, "-->")) {
            return 0;
        }
        c->p += 3;
    }
}
static int tag(cursor_t *c, tag_t *t) {
    memset(t, 0, sizeof(*t));
    if (!starts(c, "<")) {
        return 0;
    }
    ++c->p;
    if (starts(c, "/")) {
        t->close = 1;
        ++c->p;
    }
    if (!identifier(c, t->name, sizeof(t->name))) {
        return 0;
    }
    for (;;) {
        const char *before = c->p;
        size_t i;
        skip_space(c);
        if (starts(c, ">")) {
            ++c->p;
            return 1;
        }
        if (!t->close && starts(c, "/>")) {
            c->p += 2;
            t->empty = 1;
            return 1;
        }
        if (before == c->p || t->close || t->count == ATTR_COUNT) {
            return 0;
        }
        if (!identifier(c, t->attrs[t->count].key, TAG_BYTES)) {
            return 0;
        }
        for (i = 0; i < t->count; ++i) {
            if (!strcmp(t->attrs[i].key, t->attrs[t->count].key)) {
                return 0;
            }
        }
        skip_space(c);
        if (!starts(c, "=")) {
            return 0;
        }
        ++c->p;
        skip_space(c);
        if (!quoted(c, t->attrs[t->count].value, ATTR_BYTES)) {
            return 0;
        }
        ++t->count;
    }
}
static const char *attr(const tag_t *t, const char *key) {
    size_t i;
    for (i = 0; i < t->count; ++i) {
        if (!strcmp(t->attrs[i].key, key)) {
            return t->attrs[i].value;
        }
    }
    return NULL;
}
static int numbers(const char *text, float *out, size_t *count) {
    const char *p = text;
    *count = 0;
    if (!p) {
        return 0;
    }
    while (*p) {
        char *end;
        float value;
        while (space((unsigned char)*p)) {
            ++p;
        }
        if (!*p) {
            break;
        }
        errno = 0;
        value = strtof(p, &end);
        if (end == p || errno || !isfinite(value) || (*end && !space((unsigned char)*end)) ||
            *count == CR_STOCK_KDK_MAX_VALUES) {
            return 0;
        }
        out[(*count)++] = value;
        p = end;
    }
    return *count != 0;
}
static int colors(const char *text, uint32_t *out, size_t *count) {
    const char *p = text;
    *count = 0;
    if (!p) {
        return 0;
    }
    while (*p) {
        uint32_t value = 0;
        size_t i;
        while (space((unsigned char)*p)) {
            ++p;
        }
        if (!*p) {
            break;
        }
        if (p[0] != '0' || p[1] != 'x') {
            return 0;
        }
        p += 2;
        for (i = 0; i < 6; ++i) {
            unsigned char c = lower((unsigned char)*p);
            unsigned digit;
            if (c >= '0' && c <= '9') {
                digit = c - '0';
            } else if (c >= 'a' && c <= 'f') {
                digit = c - 'a' + 10;
            } else {
                return 0;
            }
            value = value * 16 + digit;
            ++p;
        }
        if ((*p && !space((unsigned char)*p)) || *count == CR_STOCK_KDK_MAX_VALUES) {
            return 0;
        }
        out[(*count)++] = value;
    }
    return *count != 0;
}
static int setting(const tag_t *t, cr_stock_kdk_entry_t *entry) {
    static const char *types[] = {
        "size",          "float",      "number",   "bool",     "color",   "sizeArray", "floatArray",
        "varFloatArray", "colorArray", "position", "points2D", "texture", "visibility"};
    const char *name = attr(t, "name");
    size_t type, i;
    if (!t->empty || t->close || !name || !*name || strlen(name) >= sizeof(entry->name)) {
        return 0;
    }
    for (type = 0; type < sizeof(types) / sizeof(types[0]); ++type) {
        if (!strcmp(t->name, types[type])) {
            break;
        }
    }
    if (type == sizeof(types) / sizeof(types[0])) {
        return 0;
    }
    strcpy(entry->name, name);
    entry->type = (cr_stock_kdk_type_t)type;
    if (entry->type == CR_STOCK_POSITION || entry->type == CR_STOCK_POINTS_2D) {
        static const char *position[] = {"x", "y", "z"};
        static const char *points[] = {"x0", "y0", "x1", "y1", "x2", "y2", "x3", "y3"};
        size_t expected = entry->type == CR_STOCK_POSITION ? 3 : 8;
        const char **keys = entry->type == CR_STOCK_POSITION ? position : points;
        if (t->count != expected + 1) {
            return 0;
        }
        for (i = 0; i < expected; ++i) {
            float values[CR_STOCK_KDK_MAX_VALUES];
            size_t count;
            if (!numbers(attr(t, keys[i]), values, &count) || count != 1) {
                return 0;
            }
            entry->numbers[i] = values[0];
        }
        entry->count = expected;
        return 1;
    }
    if (t->count != 2 || !attr(t, "value")) {
        return 0;
    }
    if (entry->type == CR_STOCK_COLOR || entry->type == CR_STOCK_COLOR_ARRAY) {
        if (!colors(attr(t, "value"), entry->colors, &entry->count)) {
            return 0;
        }
        return entry->type != CR_STOCK_COLOR || entry->count == 1;
    }
    if (entry->type == CR_STOCK_TEXTURE) {
        const char *value = attr(t, "value");
        if (strlen(value) >= sizeof(entry->texture)) {
            return 0;
        }
        strcpy(entry->texture, value);
        entry->count = 1;
        return 1;
    }
    if (!numbers(attr(t, "value"), entry->numbers, &entry->count)) {
        return 0;
    }
    if ((entry->type <= CR_STOCK_BOOL || entry->type == CR_STOCK_VISIBILITY) && entry->count != 1) {
        return 0;
    }
    if ((entry->type == CR_STOCK_BOOL || entry->type == CR_STOCK_VISIBILITY) &&
        entry->numbers[0] != 0 && entry->numbers[0] != 1) {
        return 0;
    }
    if (entry->type == CR_STOCK_NUMBER && floorf(entry->numbers[0]) != entry->numbers[0]) {
        return 0;
    }
    return 1;
}
const cr_stock_kdk_entry_t *cr_stock_kdk_find(const cr_stock_kdk_t *doc, const char *name) {
    size_t i;
    if (!doc || !name) {
        return NULL;
    }
    for (i = 0; i < doc->count; ++i) {
        if (!strcmp(doc->entries[i].name, name)) {
            return doc->entries + i;
        }
    }
    return NULL;
}
void cr_stock_kdk_free(cr_stock_kdk_t *doc) {
    free(doc);
}
int cr_stock_kdk_parse(const void *xml, size_t bytes, cr_stock_kdk_t **out) {
    cursor_t c;
    cr_stock_kdk_t *doc;
    tag_t *t;
    int ok = 0;
    if (!out) {
        return 0;
    }
    *out = NULL;
    if (!xml || !bytes || bytes > XML_BYTES || memchr(xml, 0, bytes)) {
        return 0;
    }
    c.p = xml;
    c.end = c.p + bytes;
    if (bytes >= 3 && !memcmp(c.p, "\xef\xbb\xbf", 3)) {
        c.p += 3;
    }
    doc = calloc(1, sizeof(*doc));
    t = malloc(sizeof(*t));
    if (!doc || !t) {
        goto done;
    }
    if (!misc(&c)) {
        goto done;
    }
    if (starts(&c, "<?xml ")) {
        c.p += 6;
        while (c.p < c.end && !starts(&c, "?>")) {
            ++c.p;
        }
        if (!starts(&c, "?>")) {
            goto done;
        }
        c.p += 2;
    }
    if (!misc(&c) || !tag(&c, t) || strcmp(t->name, "ExitViewConfig") || t->count || t->close ||
        t->empty) {
        goto done;
    }
    for (;;) {
        if (!misc(&c) || !tag(&c, t)) {
            goto done;
        }
        if (t->close) {
            if (strcmp(t->name, "ExitViewConfig") || !misc(&c) || c.p != c.end) {
                goto done;
            }
            ok = 1;
            break;
        }
        if (doc->count == CR_STOCK_KDK_MAX_ENTRIES || !setting(t, doc->entries + doc->count)) {
            goto done;
        }
        if (cr_stock_kdk_find(doc, doc->entries[doc->count].name)) {
            goto done;
        }
        ++doc->count;
    }
done:
    free(t);
    if (ok) {
        *out = doc;
    } else {
        free(doc);
    }
    return ok;
}
int cr_stock_kdk_load(const char *root, cr_stock_kdk_t **out) {
    cr_stock_blob_t blob;
    int ok;
    if (!out) {
        return 0;
    }
    *out = NULL;
    if (!cr_stock_resource_read(root, "kdk.xml", &blob)) {
        return 0;
    }
    ok = cr_stock_kdk_parse(blob.data, blob.size, out);
    cr_stock_blob_free(&blob);
    return ok;
}
