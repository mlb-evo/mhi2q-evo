#include "geometry.h"
#include <stdint.h>
#include <string.h>
struct bits {
    unsigned char data[4096];
    size_t n, at;
    int bad;
};
static uint32_t get(struct bits *b, unsigned n) {
    uint32_t value = 0;
    unsigned i;
    if (n > 32 || b->at + n > b->n * 8) {
        b->bad = 1;
        return 0;
    }
    for (i = 0; i < n; i++) {
        value = (value << 1) | ((b->data[b->at / 8] >> (7 - b->at % 8)) & 1);
        b->at++;
    }
    return value;
}
static uint32_t ue(struct bits *b) {
    unsigned zeros = 0;
    while (!b->bad && !get(b, 1)) {
        if (++zeros > 30) {
            b->bad = 1;
            return 0;
        }
    }
    return ((uint32_t)1 << zeros) - 1 + get(b, zeros);
}
static int rbsp(struct bits *b, const unsigned char *p, size_t n, unsigned type) {
    size_t i;
    unsigned zeros = 0;
    memset(b, 0, sizeof(*b));
    if (!p || n < 2 || n > sizeof(b->data) || (p[0] & 0x80) || (p[0] & 31) != type)
        return 0;
    for (i = 1; i < n; i++) {
        if (zeros >= 2 && p[i] == 3) {
            if (i + 1 == n || p[i + 1] > 3)
                return 0;
            zeros = 0;
            continue;
        }
        if (zeros >= 2 && p[i] < 3)
            return 0;
        b->data[b->n++] = p[i];
        zeros = p[i] ? 0 : zeros + 1;
    }
    return 1;
}
int wsg_sps(const unsigned char *p, size_t n, struct wsg_geometry *out) {
    struct bits b;
    struct wsg_geometry g;
    uint32_t poc, w, h, crop[4] = {0};
    unsigned i, count;
    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    memset(&g, 0, sizeof(g));
    if (!rbsp(&b, p, n, 7))
        return 0;
    g.profile = get(&b, 8);
    if (get(&b, 8) & 3)
        return 0;
    g.level = get(&b, 8);
    g.sps_id = ue(&b);
    if (g.sps_id > 31 || (g.profile != 66 && g.profile != 77 && g.profile != 100))
        return 0;
    if (g.profile == 100) {
        if (ue(&b) != 1 || ue(&b) != 0 || ue(&b) != 0 || get(&b, 1) || get(&b, 1))
            return 0;
    }
    if (ue(&b) > 12)
        return 0;
    poc = ue(&b);
    if (poc == 0) {
        if (ue(&b) > 12)
            return 0;
    } else if (poc == 1) {
        get(&b, 1);
        ue(&b);
        ue(&b);
        count = ue(&b);
        if (count > 255)
            return 0;
        for (i = 0; i < count; i++)
            ue(&b);
    } else if (poc != 2)
        return 0;
    if (ue(&b) > 16)
        return 0;
    get(&b, 1);
    w = ue(&b);
    h = ue(&b);
    if (w >= 512 || h >= 512 || !get(&b, 1))
        return 0; /* progressive only */
    get(&b, 1);
    if (get(&b, 1))
        for (i = 0; i < 4; i++)
            crop[i] = ue(&b);
    get(&b, 1); /* VUI presence, remaining VUI is not interpreted */
    if (b.bad)
        return 0;
    g.coded_width = (w + 1) * 16;
    g.coded_height = (h + 1) * 16;
    for (i = 0; i < 4; i++)
        if (crop[i] > 4096)
            return 0;
    if (2 * (crop[0] + crop[1]) >= g.coded_width || 2 * (crop[2] + crop[3]) >= g.coded_height)
        return 0;
    g.width = g.coded_width - 2 * (crop[0] + crop[1]);
    g.height = g.coded_height - 2 * (crop[2] + crop[3]);
    *out = g;
    return 1;
}
int wsg_config(const unsigned char *p, size_t n, unsigned width, unsigned height) {
    size_t at = 0, k;
    struct wsg_geometry g;
    struct bits b;
    unsigned pps, sps;
    if (!p)
        return 0;
    if (n >= 8 && !memcmp(p + 4, "avcC", 4))
        at = 8;
    if (n - at < 8 || (p[at + 5] & 31) != 1)
        return 0;
    at += 6;
    k = (size_t)p[at] << 8 | p[at + 1];
    at += 2;
    if (k > n - at || !wsg_sps(p + at, k, &g) || g.width != width || g.height != height)
        return 0;
    at += k;
    if (n - at < 3 || p[at++] != 1)
        return 0;
    k = (size_t)p[at] << 8 | p[at + 1];
    at += 2;
    if (k > n - at || !rbsp(&b, p + at, k, 8))
        return 0;
    pps = ue(&b);
    sps = ue(&b);
    return !b.bad && pps <= 255 && sps == g.sps_id;
}
