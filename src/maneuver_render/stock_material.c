#include "stock_material.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SEEN_VERSION = 1u << 0,
    SEEN_FORMAT = 1u << 1,
    SEEN_UNIFORMS = 1u << 2,
    SEEN_PROGRAM = 1u << 3,
    SEEN_ALL = SEEN_VERSION | SEEN_FORMAT | SEEN_UNIFORMS | SEEN_PROGRAM
};
static uint32_t little_u32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void decode(unsigned char *data, size_t size) {
    unsigned state = CR_STOCK_MATERIAL_CODEC_INITIAL;
    size_t i;
    for (i = 0; i < size; ++i) {
        unsigned plain = data[i] ^ state;
        data[i] = (unsigned char)plain;
        state = (state + plain + 1) & CR_STOCK_MATERIAL_BYTE_MASK;
    }
}
static int ascii_string(const unsigned char *p, size_t bytes, char *out, size_t capacity) {
    size_t end = 0, i;
    while (end < bytes && p[end]) {
        if (p[end] < 32 || p[end] > 126) {
            return 0;
        }
        ++end;
    }
    if (!end || end == bytes || end >= capacity) {
        return 0;
    }
    for (i = end; i < bytes; ++i) {
        if (p[i]) {
            return 0;
        }
    }
    memcpy(out, p, end);
    out[end] = 0;
    return 1;
}
static int uniform_names(unsigned char *p, size_t bytes, cr_stock_material_t *m) {
    size_t at = 0, end, i;
    decode(p, bytes);
    /* Native uniform decoder appends a NUL outside the encoded section. */
    ++bytes;
    while (at < bytes && p[at]) {
        end = at;
        while (end < bytes && p[end]) {
            ++end;
        }
        if (end == bytes || m->uniform_count == CR_STOCK_MATERIAL_MAX_UNIFORMS ||
            !ascii_string(p + at, end - at + 1, m->uniforms[m->uniform_count],
                          CR_STOCK_MATERIAL_NAME_BYTES)) {
            return 0;
        }
        for (i = 0; i < m->uniform_count; ++i) {
            if (!strcmp(m->uniforms[i], m->uniforms[m->uniform_count])) {
                return 0;
            }
        }
        ++m->uniform_count;
        at = end + 1;
    }
    while (at < bytes) {
        if (p[at++]) {
            return 0;
        }
    }
    return m->uniform_count != 0;
}
void cr_stock_material_free(cr_stock_material_t *m) {
    if (m) {
        cr_stock_blob_free(&m->program);
        memset(m, 0, sizeof(*m));
    }
}
int cr_stock_material_parse(const void *data, size_t bytes, cr_stock_material_t *out) {
    const unsigned char *source = data;
    cr_stock_material_t material;
    size_t at = 0, payload_bytes;
    unsigned seen = 0;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    memset(&material, 0, sizeof(material));
    if (!data || !bytes || bytes > CR_STOCK_MAX_FILE_BYTES) {
        return 0;
    }
    while (at < bytes) {
        uint32_t tag, size;
        unsigned bit;
        const unsigned char *payload;
        if (bytes - at < CR_STOCK_MATERIAL_HEADER_BYTES) {
            goto fail;
        }
        tag = little_u32(source + at);
        size = little_u32(source + at + sizeof(uint32_t));
        if (size < CR_STOCK_MATERIAL_HEADER_BYTES || size > bytes - at) {
            goto fail;
        }
        switch (tag) {
        case CR_STOCK_MATERIAL_VERSION:
            bit = SEEN_VERSION;
            break;
        case CR_STOCK_MATERIAL_FORMAT:
            bit = SEEN_FORMAT;
            break;
        case CR_STOCK_MATERIAL_UNIFORMS:
            bit = SEEN_UNIFORMS;
            break;
        case CR_STOCK_MATERIAL_PROGRAM:
            bit = SEEN_PROGRAM;
            break;
        default:
            goto fail;
        }
        if (seen & bit) {
            goto fail;
        }
        seen |= bit;
        payload = source + at + CR_STOCK_MATERIAL_HEADER_BYTES;
        payload_bytes = size - CR_STOCK_MATERIAL_HEADER_BYTES;
        if (tag == CR_STOCK_MATERIAL_VERSION) {
            if (!ascii_string(payload, payload_bytes, material.version, sizeof(material.version))) {
                goto fail;
            }
        } else if (tag == CR_STOCK_MATERIAL_FORMAT) {
            if (payload_bytes != sizeof(uint32_t)) {
                goto fail;
            }
            material.binary_format = little_u32(payload);
        } else if (tag == CR_STOCK_MATERIAL_UNIFORMS) {
            unsigned char *names;
            int ok;
            if (!payload_bytes ||
                payload_bytes > CR_STOCK_MATERIAL_MAX_UNIFORMS * CR_STOCK_MATERIAL_NAME_BYTES) {
                goto fail;
            }
            names = malloc(payload_bytes + 1);
            if (!names) {
                goto fail;
            }
            memcpy(names, payload, payload_bytes);
            names[payload_bytes] = 0;
            ok = uniform_names(names, payload_bytes, &material);
            free(names);
            if (!ok) {
                goto fail;
            }
        } else {
            if (!payload_bytes) {
                goto fail;
            }
            material.program.data = malloc(payload_bytes);
            if (!material.program.data) {
                goto fail;
            }
            material.program.size = payload_bytes;
            memcpy(material.program.data, payload, payload_bytes);
            decode(material.program.data, payload_bytes);
        }
        at += size;
    }
    if (seen != SEEN_ALL) {
        goto fail;
    }
    *out = material;
    return 1;
fail:
    cr_stock_material_free(&material);
    return 0;
}
static int material_load_path(const char *root, const char *path, cr_stock_material_t *out) {
    cr_stock_blob_t blob;
    int ok;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!cr_stock_resource_read(root, path, &blob)) {
        return 0;
    }
    ok = cr_stock_material_parse(blob.data, blob.size, out);
    cr_stock_blob_free(&blob);
    return ok;
}
int cr_stock_material_load(const char *root, cr_stock_material_t *out) {
    return material_load_path(root, "materials/ColorSpecular.mtlbin", out);
}
int cr_stock_road_material_load(const char *root, cr_stock_material_t *out) {
    return material_load_path(root, "materials/ColorFadeoutLighting.mtlbin", out);
}
static int direction(const float input[3], float sign, float out[3]) {
    float length;
    size_t i;
    for (i = 0; i < 3; ++i) {
        if (!isfinite(input[i])) {
            return 0;
        }
    }
    length = sqrtf(input[0] * input[0] + input[1] * input[1] + input[2] * input[2]);
    if (!isfinite(length) || length <= 0) {
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        out[i] = sign * input[i] / length;
    }
    return 1;
}
static int config_value(const cr_stock_kdk_t *doc, const char *name, size_t count, int required,
                        float *values) {
    const cr_stock_kdk_entry_t *e = cr_stock_kdk_find(doc, name);
    size_t i;
    if (!e) {
        return !required;
    }
    if (e->count != count || (count == 3 ? e->type != CR_STOCK_POSITION
                                         : e->type != CR_STOCK_FLOAT && e->type != CR_STOCK_SIZE)) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        if (!isfinite(e->numbers[i])) {
            return 0;
        }
        values[i] = e->numbers[i];
    }
    return 1;
}
int cr_stock_specular_properties_from_kdk(const cr_stock_kdk_t *doc,
                                          cr_stock_specular_properties_t *out) {
    /* libPathfinderApp.so defaults 0xeb1988..0xeb1f44; scalar parser fields
     * +0x464/+0x468/+0x46c. These are recovered values, not a substitute style. */
    cr_stock_specular_properties_t p = {{0, 0, 0}, {-1, 0.9f, -1}, 0.4f, 1, 8};
    float normalized[3];
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!doc || !config_value(doc, "LightDirection", 3, 1, p.light_direction) ||
        !config_value(doc, "SpecularLightDirection", 3, 0, p.specular_direction) ||
        !config_value(doc, "ArrowAmbientFactor", 1, 0, &p.ambient) ||
        !config_value(doc, "ArrowSpecularPower", 1, 0, &p.specular) ||
        !config_value(doc, "ArrowShininess", 1, 0, &p.shininess) ||
        !direction(p.light_direction, 1, normalized) ||
        !direction(p.specular_direction, 1, normalized)) {
        return 0;
    }
    *out = p;
    return 1;
}
int cr_stock_specular_prepare(const cr_stock_specular_properties_t *p, const float model_view[16],
                              const float normal[16], const float mvp[16],
                              const unsigned char bgr[3], cr_stock_specular_uniforms_t *out) {
    cr_stock_specular_uniforms_t u;
    size_t i;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!p || !model_view || !normal || !mvp || !bgr || !isfinite(p->ambient) ||
        !isfinite(p->specular) || !isfinite(p->shininess)) {
        return 0;
    }
    memset(&u, 0, sizeof(u));
    if (!direction(p->light_direction, -1, u.light) ||
        !direction(p->specular_direction, 1, u.specular_direction)) {
        return 0;
    }
    for (i = 0; i < 16; ++i) {
        if (!isfinite(model_view[i])) {
            return 0;
        }
        u.model_view[i] = model_view[i];
    }
    for (i = 0; i < 16; ++i) {
        if (!isfinite(normal[i]) || !isfinite(mvp[i])) {
            return 0;
        }
        u.normal[i] = normal[i];
        u.mvp[i] = mvp[i];
    }
    u.ambient[0] = p->ambient;
    u.ambient[1] = 1 - p->ambient;
    for (i = 0; i < 3; ++i) {
        u.specular_color[i] = p->specular;
        u.color[i] = bgr[2 - i] / (float)CR_STOCK_COLOR_CHANNEL_MAX;
    }
    u.color[3] = 1;
    u.shininess = p->shininess;
    *out = u;
    return 1;
}

int cr_stock_road_properties_from_kdk(const cr_stock_kdk_t *doc, cr_stock_road_properties_t *out) {
    cr_stock_road_properties_t p;
    const cr_stock_kdk_entry_t *fade;
    float normalized[3];
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    memset(&p, 0, sizeof(p));
    fade = cr_stock_kdk_find(doc, "FadeEdges");
    if (!fade || fade->type != CR_STOCK_BOOL || fade->count != 1 || fade->numbers[0] != 1 ||
        !config_value(doc, "LightDirection", 3, 1, p.light_direction) ||
        !config_value(doc, "FogStart", 1, 1, &p.fog_start) ||
        !config_value(doc, "FogEnd", 1, 1, &p.fog_end) ||
        !direction(p.light_direction, 1, normalized) || p.fog_start == p.fog_end ||
        !isfinite(p.fog_end - p.fog_start)) {
        return 0;
    }
    *out = p;
    return 1;
}
int cr_stock_road_prepare(const cr_stock_road_properties_t *p, const float mvp[16],
                          const unsigned char bgr[3], cr_stock_road_uniforms_t *out) {
    cr_stock_road_uniforms_t u;
    float span;
    size_t i;
    if (!out) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    memset(&u, 0, sizeof(u));
    if (!p || !mvp || !bgr || !isfinite(p->fog_start) || !isfinite(p->fog_end) ||
        !direction(p->light_direction, -1, u.light)) {
        return 0;
    }
    span = p->fog_end - p->fog_start;
    if (!isfinite(span) || span == 0) {
        return 0;
    }
    u.fog_start = -1 / span;
    u.fog_end = p->fog_end / span;
    if (!isfinite(u.fog_start) || !isfinite(u.fog_end)) {
        return 0;
    }
    for (i = 0; i < 16; ++i) {
        if (!isfinite(mvp[i])) {
            return 0;
        }
        u.mvp[i] = mvp[i];
    }
    for (i = 0; i < 3; ++i) {
        u.color[i] = bgr[2 - i] / (float)CR_STOCK_COLOR_CHANNEL_MAX;
    }
    u.color[3] = 1;
    u.ambient[0] = 0.2f;
    u.ambient[1] = 0.8f;
    *out = u;
    return 1;
}
