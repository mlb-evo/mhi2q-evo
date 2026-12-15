/* Per-item, single-owner HTTP origin. Only the player opens sockets to us.
 * Remote URLs are fetched by the phone, never by the manager. */
#include "iphone_relay.h"
#include "../../../third_party/ireader-hls/hls-parser.h"
#include "../airplay/http.h"
#include "../../common/async_log.h"
#include "../../common/carplay_playback_protocol.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
enum {
    CLIENTS = 4,
    MAX_LINKS = 8192,
    LINK_BYTES = 4 * 1024 * 1024,
    PLAYLIST_LIMIT = 1024 * 1024,
    RESOURCE_TIMEOUT = 10000,
    MAX_REDIRECTS = 5
};
struct link_entry {
    char *url;
    unsigned next;
    int playlist;
};
struct client {
    int fd, head, range, expect_playlist;
    unsigned index, redirects;
    uint64_t deadline, id;
    size_t used, offset, limit, sent, size, header_n, header_at;
    char input[8192], header[384];
    unsigned char *data;
};
struct iphone_relay {
    int listener;
    struct client clients[CLIENTS];
    char prefix[80];
    unsigned count, buckets[1024];
    size_t bytes;
    struct link_entry links[MAX_LINKS];
};
static pthread_mutex_t serial_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t serial;
static uint64_t next_id(void) {
    pthread_mutex_lock(&serial_lock);
    uint64_t id = serial < INT64_MAX ? ++serial : 0;
    pthread_mutex_unlock(&serial_lock);
    return id;
}
static int field(const struct bp_view *v, unsigned obj, const char *name, unsigned kind,
                 const unsigned char **p, size_t *n) {
    unsigned a;
    return bp_dict(v, obj, name, &a) && bp_bytes(v, a, kind, p, n);
}
static int matches(const struct bp_view *v, unsigned obj, const char *name, const char *value) {
    const unsigned char *p;
    size_t n;
    return field(v, obj, name, BP_ASCII_STRING, &p, &n) && n == strlen(value) &&
           !memcmp(p, value, n);
}
static int suffix(const char *url, size_t n, const char *ending) {
    size_t i = 0, k = strlen(ending);
    while (i < n && url[i] != '?' && url[i] != '#') {
        i++;
    }
    return i >= k && !strncasecmp(url + i - k, ending, k);
}
int iphone_streaming(const struct bp_view *v, unsigned item, const unsigned char *url, size_t n) {
    return matches(v, item, "mediaType", "streaming") || suffix((const char *)url, n, ".m3u8");
}
static int configure(int fd) {
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0 &&
           fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0;
}
static void drop(struct client *c) {
    if (c->fd >= 0) {
        close(c->fd);
    }
    free(c->data);
    *c = (struct client){.fd = -1};
}
void iphone_close(struct iphone_relay **owner) {
    struct iphone_relay *r = *owner;
    if (!r) {
        return;
    }
    *owner = NULL;
    if (r->listener >= 0) {
        close(r->listener);
    }
    for (unsigned i = 0; i < CLIENTS; i++) {
        drop(&r->clients[i]);
    }
    for (unsigned i = 0; i < r->count; i++) {
        free(r->links[i].url);
    }
    free(r);
}
static const char *extension(const char *url) {
    static const char *const types[] = {".m3u8", ".ts",  ".m4s",  ".mp4", ".aac",
                                        ".vtt",  ".mp3", ".cmfv", ".cmfa"};
    for (unsigned i = 0; i < sizeof(types) / sizeof(*types); i++) {
        if (suffix(url, strlen(url), types[i])) {
            return types[i];
        }
    }
    return ".bin";
}
static unsigned intern(struct iphone_relay *r, const char *url) {
    size_t n = strlen(url);
    unsigned hash = 0;
    if (n > CPP_URL_LIMIT || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))) {
        return 0;
    }
    const char *host = strstr(url, "://") + 3;
    if (!*host || *host == '/' || *host == '?') {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned ch = (unsigned char)url[i];
        if (ch <= 32 || ch >= 127 || ch == '\\' || ch == '"') {
            return 0;
        }
        hash = hash * 33 + ch;
    }
    unsigned *bucket = &r->buckets[hash % 1024];
    for (unsigned j = *bucket; j; j = r->links[j - 1].next) {
        if (!strcmp(url, r->links[j - 1].url)) {
            return j;
        }
    }
    if (r->count >= MAX_LINKS || r->bytes + n + 1 > LINK_BYTES) {
        return 0;
    }
    char *copy = malloc(n + 1);
    if (!copy) {
        return 0;
    }
    memcpy(copy, url, n + 1);
    r->links[r->count++] = (struct link_entry){.url = copy, .next = *bucket};
    r->bytes += n + 1;
    *bucket = r->count;
    return r->count;
}
static void local_url(struct iphone_relay *r, unsigned index, char *out) {
    snprintf(out, IPHONE_LOCAL_URL, "%s%u%s", r->prefix, index,
             index == 1 || r->links[index - 1].playlist ? ".m3u8"
                                                        : extension(r->links[index - 1].url));
}
struct iphone_relay *iphone_open(const unsigned char *url, size_t n, char out[IPHONE_LOCAL_URL]) {
    if (!n || n > CPP_URL_LIMIT || memchr(url, 0, n)) {
        return NULL;
    }
    uint32_t nonce[4];
    int fd = open("/dev/urandom", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        fd = open("/dev/random", O_RDONLY | O_NONBLOCK);
    }
    if (fd < 0) {
        return NULL;
    }
    ssize_t got = read(fd, nonce, sizeof(nonce));
    close(fd);
    if (got != (ssize_t)sizeof(nonce)) {
        return NULL;
    }
    struct iphone_relay *r = calloc(1, sizeof(*r));
    if (!r) {
        return NULL;
    }
    for (unsigned i = 0; i < CLIENTS; i++) {
        r->clients[i].fd = -1;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    char root[CPP_URL_LIMIT + 1];
    memcpy(root, url, n);
    root[n] = 0;
    r->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (r->listener < 0 || !configure(r->listener) ||
        bind(r->listener, (struct sockaddr *)&addr, len) < 0 ||
        getsockname(r->listener, (struct sockaddr *)&addr, &len) < 0 ||
        listen(r->listener, CLIENTS) < 0 || !intern(r, root)) {
        iphone_close(&r);
        return NULL;
    }
    snprintf(r->prefix, sizeof(r->prefix), "http://127.0.0.1:%u/%08x%08x%08x%08x/",
             (unsigned)ntohs(addr.sin_port), (unsigned)nonce[0], (unsigned)nonce[1],
             (unsigned)nonce[2], (unsigned)nonce[3]);
    local_url(r, 1, out);
    cp_log_puts("iphone_relay opened=1");
    return r;
}
/* Resolve only HTTP(S) references. Preserve signed queries verbatim. */
static unsigned resolve(struct iphone_relay *r, const char *base, const char *ref, size_t n) {
    char url[CPP_URL_LIMIT + 1];
    if (!n || n > CPP_URL_LIMIT || memchr(ref, 0, n)) {
        return 0;
    }
    const char *host = strstr(base, "://") + 3;
    size_t authority = (size_t)(host - base) + strcspn(host, "/?#");
    size_t prefix = strcspn(base, "?#");
    int slash = 0;
    if (n >= 2 && ref[0] == '/' && ref[1] == '/') {
        prefix = host - base - 2;
    } else if (*ref == '/') {
        prefix = authority;
    } else if (*ref != '?') {
        size_t k = 0;
        while (k < n && ref[k] != '/' && ref[k] != '?' && ref[k] != ':') {
            k++;
        }
        if (k < n && ref[k] == ':') {
            prefix = 0;
        } else {
            if (prefix == authority) {
                slash = 1;
            }
            while (prefix > authority && base[prefix - 1] != '/') {
                prefix--;
            }
            while ((n >= 2 && ref[0] == '.' && ref[1] == '/') ||
                   (n >= 3 && !memcmp(ref, "../", 3))) {
                size_t skip = ref[1] == '/' ? 2 : 3;
                if (skip == 3 && prefix > authority + 1) {
                    prefix--;
                    while (prefix > authority && base[prefix - 1] != '/') {
                        prefix--;
                    }
                }
                n -= skip;
                ref += skip;
            }
        }
    }
    if (prefix + slash + n > CPP_URL_LIMIT) {
        return 0;
    }
    memcpy(url, base, prefix);
    if (slash) {
        url[prefix++] = '/';
    }
    memcpy(url + prefix, ref, n);
    url[prefix + n] = 0;
    return intern(r, url);
}
static int append(struct client *c, const char *p, size_t n) {
    if (n > PLAYLIST_LIMIT - c->size) {
        return 0;
    }
    memcpy(c->data + c->size, p, n);
    c->size += n;
    return 1;
}
static int starts_with(const char *line, const char *end, const char *prefix) {
    size_t n = strlen(prefix);
    return (size_t)(end - line) >= n && !memcmp(line, prefix, n);
}

/* Locate an attribute value while respecting quoted commas. */
static int attribute(const char *p, const char *end, const char *key, const char **value,
                     const char **value_end) {
    size_t key_size = strlen(key);
    while (p < end) {
        const char *name = p;
        while (p < end && *p != '=' && *p != ',') {
            p++;
        }
        if (p == end || *p != '=') {
            return -1;
        }
        int match = (size_t)(p - name) == key_size && !memcmp(name, key, key_size);
        p++;
        if (p < end && *p == '"') {
            const char *start = ++p;
            p = memchr(start, '"', end - start);
            if (!p || (p + 1 < end && p[1] != ',')) {
                return -1;
            }
            if (match) {
                *value = start;
                *value_end = p;
                return 1;
            }
            p++;
        } else {
            if (match) {
                return -1;
            }
            while (p < end && *p != ',') {
                p++;
            }
        }
        if (p < end) {
            p++;
        }
    }
    return 0;
}

static int avc_aac_variant(const char *line, const char *end) {
    const char *value, *value_end;
    if (attribute(line + sizeof("#EXT-X-STREAM-INF:") - 1, end, "CODECS", &value, &value_end) !=
        1) {
        return 0;
    }
    int avc = 0, aac = 0;
    while (value < value_end) {
        const char *comma = memchr(value, ',', value_end - value);
        const char *stop = comma ? comma : value_end;
        while (value < stop && *value == ' ') {
            value++;
        }
        avc |= starts_with(value, stop, "avc1.") || starts_with(value, stop, "avc3.");
        aac |= starts_with(value, stop, "mp4a.40.");
        value = comma ? comma + 1 : value_end;
    }
    return avc && aac;
}

/* Return the line after a complete STREAM-INF/URI pair. Only filter pairs
 * whose URI is on the immediately following line. */
static const char *variant_end(const char *line, const char *end) {
    const char *nl = memchr(line, '\n', end - line);
    if (!nl || nl + 1 == end || nl[1] == '#' || nl[1] == '\r' || nl[1] == '\n') {
        return NULL;
    }
    const char *uri_end = memchr(nl + 1, '\n', end - (nl + 1));
    return uri_end ? uri_end + 1 : end;
}

/* The model owns a copy, so the URI rewriter retains the original tag text. */
static int inspect_playlist(const unsigned char *data, size_t size) {
    int kind = hls_parser_probe((const char *)data, size);
    int status;
    if (kind == HLS_M3U8_MASTER) {
        struct hls_master_t *master = NULL;
        status = hls_master_parse(&master, (const char *)data, size);
        if (!status) {
            cp_log_printf("iphone_relay hls_model=master variants=%lu renditions=%lu version=%d\n",
                          (unsigned long)master->variant_count, (unsigned long)master->media_count,
                          master->version);
        }
        hls_master_free(&master);
    } else if (kind == HLS_M3U8_PLAYLIST) {
        struct hls_playlist_t *media = NULL;
        status = hls_playlist_parse(&media, (const char *)data, size);
        if (!status) {
            cp_log_printf(
                "iphone_relay hls_model=media segments=%lu sequence=%llu target=%llu endlist=%d\n",
                (unsigned long)media->count, (unsigned long long)media->media_sequence,
                (unsigned long long)media->target_duration, media->endlist);
        }
        hls_playlist_free(&media);
    } else {
        /* Empty live and LL-HLS-only snapshots remain eligible for rewriting.
         * Unknown tags are retained by the existing rewriter. */
        return 1;
    }
    if (status) {
        cp_log_printf("iphone_relay hls_model=rejected status=%d\n", status);
    }
    return status == 0;
}

static int playlist(struct iphone_relay *r, struct client *c, const unsigned char *data, size_t n) {
    if (n > PLAYLIST_LIMIT || memchr(data, 0, n)) {
        return 0;
    }
    if (!inspect_playlist(data, n)) {
        return 0;
    }
    c->data = malloc(PLAYLIST_LIMIT);
    if (!c->data) {
        return 0;
    }
    const char *base = r->links[c->index - 1].url;
    const char *line = (const char *)data, *end = line + n;
    unsigned variants = 0, compatible = 0, segments = 0, maps = 0, ranges = 0, ts = 0, mp4 = 0;
    for (const char *entry = line; entry < end;) {
        const char *nl = memchr(entry, '\n', end - entry);
        const char *stop = nl ? nl : end;
        if (stop > entry && stop[-1] == '\r') {
            stop--;
        }
        if (starts_with(entry, stop, "#EXT-X-STREAM-INF:")) {
            variants++;
            compatible += variant_end(entry, end) != NULL && avc_aac_variant(entry, stop);
        }
        segments += starts_with(entry, stop, "#EXTINF:");
        maps += starts_with(entry, stop, "#EXT-X-MAP:");
        ranges += starts_with(entry, stop, "#EXT-X-BYTERANGE:");
        if (entry < stop && *entry != '#') {
            ts += suffix(entry, stop - entry, ".ts");
            mp4 += suffix(entry, stop - entry, ".m4s") || suffix(entry, stop - entry, ".mp4");
        }
        entry = nl ? nl + 1 : end;
    }
    unsigned removed = 0;
    int next_is_playlist = 0;
    while (line < end) {
        const char *nl = memchr(line, '\n', end - line);
        const char *stop = nl ? nl : end;
        if (stop > line && stop[-1] == '\r') {
            stop--;
        }
        if (compatible && starts_with(line, stop, "#EXT-X-STREAM-INF:") &&
            !avc_aac_variant(line, stop)) {
            const char *after = variant_end(line, end);
            if (after) {
                removed++;
                line = after;
                continue;
            }
        }
        const char *ref = line, *tail = stop;
        /* Never turn content-key references into ordinary GET requests. */
        if ((stop - line >= 11 && !memcmp(line, "#EXT-X-KEY:", 11) &&
             (stop - line < 22 || memcmp(line + 11, "METHOD=NONE", 11))) ||
            (stop - line >= 19 && !memcmp(line, "#EXT-X-SESSION-KEY:", 19))) {
            cp_log_puts("iphone_relay unsupported=encrypted_playlist");
            return 0;
        }
        int is_playlist = 0;
        if (line == stop || *line == '#') {
            ref = NULL;
            if (starts_with(line, stop, "#EXT-X-STREAM-INF:")) {
                next_is_playlist = 1;
            }
            static const struct {
                const char *tag;
                int playlist;
            } uri_tags[] = {
                {"#EXT-X-MEDIA:", 1},
                {"#EXT-X-I-FRAME-STREAM-INF:", 1},
                {"#EXT-X-RENDITION-REPORT:", 1},
                {"#EXT-X-IMAGE-STREAM-INF:", 1},
                {"#EXT-X-MAP:", 0},
                {"#EXT-X-PART:", 0},
                {"#EXT-X-PRELOAD-HINT:", 0},
                {"#EXT-X-SESSION-DATA:", 0},
            };
            for (size_t i = 0; i < sizeof(uri_tags) / sizeof(uri_tags[0]); i++) {
                if (!starts_with(line, stop, uri_tags[i].tag)) {
                    continue;
                }
                int found = attribute(line + strlen(uri_tags[i].tag), stop, "URI", &ref, &tail);
                if (found < 0) {
                    return 0;
                }
                is_playlist = uri_tags[i].playlist;
                break;
            }
        } else {
            is_playlist = next_is_playlist;
            next_is_playlist = 0;
        }
        if (ref) {
            unsigned index = resolve(r, base, ref, tail - ref);
            if (!index) {
                return 0;
            }
            r->links[index - 1].playlist |= is_playlist;
            char url[IPHONE_LOCAL_URL];
            local_url(r, index, url);
            if (!append(c, line, ref - line) || !append(c, url, strlen(url)) ||
                !append(c, tail, stop - tail)) {
                return 0;
            }
        } else if (!append(c, line, stop - line)) {
            return 0;
        }
        if (!append(c, "\n", 1)) {
            return 0;
        }
        line = nl ? nl + 1 : end;
    }
    cp_log_printf("iphone_relay playlist index=%u variants=%u avc_aac=%u removed=%u segments=%u "
                  "map=%u byterange=%u ts_uri=%u mp4_uri=%u bytes=%lu\n",
                  c->index, variants, compatible, removed, segments, maps, ranges, ts, mp4,
                  (unsigned long)c->size);
    return 1;
}

static void error_reply(struct client *c) {
    free(c->data);
    c->data = NULL;
    c->size = 0;
    c->id = 0;
    c->header_n =
        snprintf(c->header, sizeof(c->header),
                 "HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
}
static int decimal(const char **at, size_t *value) {
    const char *p = *at;
    size_t v = 0;
    while (*p >= '0' && *p <= '9') {
        unsigned digit = *p++ - '0';
        if (v > (SIZE_MAX - digit) / 10) {
            return 0;
        }
        v = v * 10 + digit;
    }
    if (p == *at) {
        return 0;
    }
    *at = p;
    *value = v;
    return 1;
}
static int parse_client(struct iphone_relay *r, struct client *c) {
    const char *p = c->input;
    c->head = !strncmp(p, "HEAD ", 5);
    if (!c->head && strncmp(p, "GET ", 4)) {
        return 0;
    }
    p += c->head ? 5 : 4;
    const char *prefix = strchr(r->prefix + 7, '/');
    size_t index;
    if (strncmp(p, prefix, strlen(prefix))) {
        return 0;
    }
    p += strlen(prefix);
    if (!decimal(&p, &index) || !index || index > r->count) {
        return 0;
    }
    const char *ext = index == 1 ? ".m3u8" : extension(r->links[index - 1].url);
    if (r->links[index - 1].playlist && !strncmp(p, ".m3u8 HTTP/1.", sizeof(".m3u8 HTTP/1.") - 1)) {
        ext = ".m3u8";
    }
    if (strncmp(p, ext, strlen(ext)) || strncmp(p + strlen(ext), " HTTP/1.", 8)) {
        return 0;
    }
    while ((p = strstr(p, "\r\n")) != NULL) {
        p += 2;
        if (!strncmp(p, "\r\n", 2)) {
            break;
        }
        if (strncasecmp(p, "Range:", 6)) {
            continue;
        }
        if (c->range) {
            return 0;
        }
        p += 6;
        while (*p == ' ') {
            p++;
        }
        if (strncasecmp(p, "bytes=", 6)) {
            return 0;
        }
        p += 6;
        if (!decimal(&p, &c->offset) || *p != '-') {
            return 0;
        }
        p++;
        c->range = 1;
        if (*p != '\r') {
            if (!decimal(&p, &c->limit) || c->limit < c->offset || c->limit == SIZE_MAX) {
                return 0;
            }
            c->limit++;
        }
        if (strncmp(p, "\r\n", 2)) {
            return 0;
        }
    }
    c->index = index;
    c->expect_playlist = !strcmp(ext, ".m3u8");
    return 1;
}
static int retry(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}
static void pump(struct iphone_relay *r, struct client *c, uint64_t now) {
    if (c->fd < 0) {
        int fd = accept(r->listener, NULL, NULL);
        if (fd < 0) {
            return;
        }
        if (!configure(fd)) {
            close(fd);
            return;
        }
        c->fd = fd;
        c->deadline = now + RESOURCE_TIMEOUT;
    }
    if (now >= c->deadline) {
        cp_log_printf("iphone_relay timeout index=%u request=%llu\n", c->index,
                      (unsigned long long)c->id);
        drop(c);
        return;
    }
    if (!c->index && !c->header_n) {
        ssize_t got = recv(c->fd, c->input + c->used, sizeof(c->input) - 1 - c->used, 0);
        if (got < 0 && retry()) {
            return;
        }
        if (got <= 0) {
            drop(c);
            return;
        }
        c->used += got;
        c->input[c->used] = 0;
        if (!strstr(c->input, "\r\n\r\n")) {
            return;
        }
        if (!parse_client(r, c)) {
            drop(c);
            return;
        }
        cp_log_printf("iphone_relay local index=%u head=%d range=%d\n", c->index, c->head,
                      c->range);
    }
    if (!c->header_n) {
        return;
    }
    for (unsigned i = 0; i < 5; i++) {
        int header = c->header_at < c->header_n;
        if (!header && (c->head || c->sent == c->size)) {
            drop(c);
            return;
        }
        const void *at =
            header ? (const void *)(c->header + c->header_at) : (const void *)(c->data + c->sent);
        size_t left = header ? c->header_n - c->header_at : c->size - c->sent;
        ssize_t sent = send(c->fd, at, left > 65536 ? 65536 : left, MSG_NOSIGNAL);
        if (sent < 0 && retry()) {
            return;
        }
        if (sent <= 0) {
            drop(c);
            return;
        }
        if (header) {
            c->header_at += sent;
        } else {
            c->sent += sent;
        }
        c->deadline = now + RESOURCE_TIMEOUT;
    }
}
void iphone_tick(struct iphone_relay *r, uint64_t now) {
    if (r) {
        for (unsigned i = 0; i < CLIENTS; i++) {
            pump(r, &r->clients[i], now);
        }
    }
}
size_t iphone_request(struct iphone_relay *r, const struct ap_playback_scalar *uuid,
                      unsigned char *out, size_t cap) {
    if (!r) {
        return 0;
    }
    for (unsigned i = 0; i < CLIENTS; i++) {
        struct client *c = &r->clients[i];
        if (!c->index || c->id || c->header_n) {
            continue;
        }
        size_t n = 0;
        c->id = next_id();
        if (!c->id ||
            !ap_playback_load_encode(uuid, c->id, r->links[c->index - 1].url, out, cap, &n)) {
            error_reply(c);
            continue;
        }
        cp_log_printf("iphone_relay request=%llu index=%u\n", (unsigned long long)c->id, c->index);
        return n;
    }
    return 0;
}
static int deliver(struct iphone_relay *r, struct client *c, const unsigned char *p, size_t n) {
    if (n >= 10 && !memcmp(p, "\xef\xbb\xbf#EXTM3U", 10)) {
        p += 3;
        n -= 3;
    }
    int hls = n >= 7 && !memcmp(p, "#EXTM3U", 7);
    if (!n || (c->expect_playlist && !hls)) {
        return 0;
    }
    const char *ext = extension(r->links[c->index - 1].url);
    const char *type = hls                    ? "application/vnd.apple.mpegurl"
                       : !strcmp(ext, ".ts")  ? "video/mp2t"
                       : !strcmp(ext, ".aac") ? "audio/aac"
                       : !strcmp(ext, ".vtt") ? "text/vtt"
                       : !strcmp(ext, ".mp4") || !strcmp(ext, ".m4s") ? "video/mp4"
                                                                      : "application/octet-stream";
    if (hls) {
        if (!playlist(r, c, p, n)) {
            return 0;
        }
    } else {
        /* Inspect the complete FCUP object before applying the HTTP range. */
        const char *container = "unknown";
        if (n > 376 && p[0] == 0x47 && p[188] == 0x47 && p[376] == 0x47) {
            container = "mpegts";
        } else if (n >= 8 && (!memcmp(p + 4, "ftyp", 4) || !memcmp(p + 4, "styp", 4) ||
                              !memcmp(p + 4, "moof", 4))) {
            container = "mp4";
        }
        cp_log_printf("iphone_relay resource index=%u container=%s bytes=%lu\n", c->index,
                      container, (unsigned long)n);
        c->data = malloc(n);
        if (!c->data) {
            return 0;
        }
        memcpy(c->data, p, n);
        c->size = n;
    }
    char range[96] = "";
    if (c->range) {
        size_t full = c->size;
        if (c->offset >= full) {
            return 0;
        }
        c->sent = c->offset;
        if (c->limit && c->limit < full) {
            c->size = c->limit;
        }
        snprintf(range, sizeof(range), "Content-Range: bytes %lu-%lu/%lu\r\n",
                 (unsigned long)c->sent, (unsigned long)(c->size - 1), (unsigned long)full);
    }
    c->header_n = snprintf(c->header, sizeof(c->header),
                           "HTTP/1.1 %s\r\nContent-Type: %s\r\nAccept-Ranges: "
                           "bytes\r\n%sContent-Length: %lu\r\nConnection: close\r\n\r\n",
                           c->range ? "206 Partial Content" : "200 OK", type, range,
                           (unsigned long)(c->size - c->sent));
    return c->header_n < sizeof(c->header);
}
unsigned iphone_response(struct iphone_relay *r, const struct bp_view *v) {
    unsigned obj, a;
    uint64_t id, status = 0;
    if (!r || !matches(v, v->root, "kind", "response") || !bp_dict(v, v->root, "response", &obj) ||
        !bp_dict_valid(v, obj) || !bp_dict(v, obj, "FCUP_Response_RequestID", &a) ||
        !bp_uint(v, a, &id) || !id) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    for (unsigned i = 0; i < CLIENTS; i++) {
        struct client *c = &r->clients[i];
        if (c->id != id) {
            continue;
        }
        c->id = 0;
        const unsigned char *data = NULL;
        size_t n = 0;
        int ok = 0;
        if (bp_dict(v, obj, "FCUP_Response_StatusCode", &a) && !bp_uint(v, a, &status)) {
            status = 500;
        }
        if (status >= 300 && status < 400 && c->redirects++ < MAX_REDIRECTS) {
            unsigned headers;
            if (bp_dict(v, obj, "FCUP_Response_Headers", &headers) && bp_dict_valid(v, headers) &&
                (field(v, headers, "Location", BP_ASCII_STRING, &data, &n) ||
                 field(v, headers, "location", BP_ASCII_STRING, &data, &n))) {
                unsigned index = resolve(r, r->links[c->index - 1].url, (const char *)data, n);
                if (index) {
                    r->links[index - 1].playlist |= c->expect_playlist;
                    c->index = index;
                    ok = 1;
                }
            }
        } else if ((status == 200 || !status) &&
                   field(v, obj, "FCUP_Response_Data", BP_DATA, &data, &n)) {
            ok = deliver(r, c, data, n);
        }
        if (!ok) {
            error_reply(c);
        }
        cp_log_printf("iphone_relay response=%llu status=%lu bytes=%lu accepted=%d\n",
                      (unsigned long long)id, (unsigned long)status, (unsigned long)n, ok);
        return AP_HTTP_RESPONSE_OK;
    }
    return AP_HTTP_RESPONSE_NOT_FOUND;
}
