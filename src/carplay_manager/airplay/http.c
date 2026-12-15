#include "http.h"
#include <string.h>
#include <ctype.h>
static int token_eq(const unsigned char *p, size_t n, const char *s) {
    size_t i;
    if (n != strlen(s)) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (tolower(p[i]) != s[i]) {
            return 0;
        }
    }
    return 1;
}
int ap_http_path_is(const char *path, const char *suffix) {
    size_t n = strlen(path), want = strlen(suffix);
    return n >= want && token_eq((const unsigned char *)path + n - want, want, suffix);
}
static int parse(const unsigned char *p, size_t n, struct ap_http_request *r, size_t limit) {
    size_t end = 0, line = 0, at, a, b, i, length = 0;
    unsigned has_length = 0, has_cseq = 0, has_type = 0;
    memset(r, 0, sizeof(*r));
    if (n > limit && (limit == AP_HTTP_MAX || n - limit > AP_HTTP_MAX)) {
        return -1;
    }
    for (i = 0; i + 3 < n; i++) {
        if (!memcmp(p + i, "\r\n\r\n", 4)) {
            end = i + 4;
            break;
        }
    }
    if (!end) {
        return n >= AP_HTTP_HEADER_MAX_BYTES ? -1 : 0;
    }
    if (end > AP_HTTP_HEADER_MAX_BYTES) {
        return -1;
    }
    for (i = 0; i < end; i++) {
        if (!p[i] || (p[i] < 32 && p[i] != '\r' && p[i] != '\n' && p[i] != '\t')) {
            return -1;
        }
    }
    while (line + 1 < end && memcmp(p + line, "\r\n", 2)) {
        line++;
    }
    if (line + 1 >= end) {
        return -1;
    }
    for (a = 0; a < line && p[a] != ' '; a++)
        ;
    for (b = a + 1; b < line && p[b] != ' '; b++)
        ;
    if (a == 0 || a >= sizeof(r->method) || b <= a + 1 || b >= line ||
        b - a - 1 >= sizeof(r->path)) {
        return -1;
    }
    if ((a == 8 && !memcmp(p, "RTSP/1.0", 8)) || (a == 8 && !memcmp(p, "HTTP/1.1", 8))) {
        r->response = 1;
        if (b - a != 4 || p[a + 1] < '1' || p[a + 1] > '5' || !isdigit(p[a + 2]) ||
            !isdigit(p[a + 3])) {
            return -1;
        }
    } else if (line - b - 1 != 8 ||
               (memcmp(p + b + 1, "RTSP/1.0", 8) && memcmp(p + b + 1, "HTTP/1.1", 8))) {
        return -1;
    }
    memcpy(r->method, p, a);
    memcpy(r->path, p + a + 1, b - a - 1);
    at = line + 2;
    while (at < end - 2) {
        size_t colon = at, stop = at, value, value_end;
        while (stop + 1 < end && memcmp(p + stop, "\r\n", 2)) {
            stop++;
        }
        while (colon < stop && p[colon] != ':') {
            colon++;
        }
        if (colon == at || colon >= stop) {
            return -1;
        }
        value = colon + 1;
        while (value < stop && (p[value] == ' ' || p[value] == '\t')) {
            value++;
        }
        value_end = stop;
        while (value_end > value && (p[value_end - 1] == ' ' || p[value_end - 1] == '\t')) {
            value_end--;
        }
        if (token_eq(p + at, colon - at, AP_HTTP_HEADER_CONTENT_LENGTH)) {
            if (has_length++ || value == value_end) {
                return -1;
            }
            for (i = value; i < value_end; i++) {
                if (p[i] < '0' || p[i] > '9' || length > (limit - (p[i] - '0')) / 10) {
                    return -1;
                }
                length = length * 10 + p[i] - '0';
            }
        } else if (token_eq(p + at, colon - at, AP_HTTP_HEADER_CONTENT_TYPE)) {
            if (has_type++ || value == value_end || value_end - value >= sizeof(r->content_type)) {
                return -1;
            }
            memcpy(r->content_type, p + value, value_end - value);
        } else if (token_eq(p + at, colon - at, AP_HTTP_HEADER_TRANSFER_ENCODING)) {
            return -1;
        } else if (token_eq(p + at, colon - at, AP_HTTP_HEADER_CSEQ)) {
            if (has_cseq++ || value == value_end || value_end - value >= sizeof(r->cseq)) {
                return -1;
            }
            for (i = value; i < value_end; i++) {
                if (!isdigit(p[i])) {
                    return -1;
                }
            }
            memcpy(r->cseq, p + value, value_end - value);
        } else if (token_eq(p + at, colon - at, AP_HTTP_HEADER_STREAM_ID)) {
            uint64_t id = 0;
            int valid = r->stream_id_state == AP_HTTP_STREAM_ID_ABSENT && value != value_end;
            for (i = value; valid && i < value_end; i++) {
                valid =
                    p[i] >= '0' && p[i] <= '9' && id <= (UINT64_MAX - (uint64_t)(p[i] - '0')) / 10u;
                id = valid ? id * 10u + (uint64_t)(p[i] - '0') : 0;
            }
            r->stream_id_state = valid ? AP_HTTP_STREAM_ID_VALID : AP_HTTP_STREAM_ID_INVALID;
            r->stream_id = valid ? id : 0;
        }
        at = stop + 2;
    }
    if (length > limit - end ||
        (length > AP_HTTP_MAX - end &&
         (r->response || strcmp(r->method, "POST") || strcmp(r->path, "/command") ||
          r->stream_id_state != AP_HTTP_STREAM_ID_VALID || r->stream_id < 3))) {
        return -1;
    }
    r->head = end;
    r->body = length;
    r->total = end + length;
    return n < r->total ? 0 : 1;
}

int ap_http_parse(const unsigned char *p, size_t n, struct ap_http_request *r) {
    return parse(p, n, r, AP_HTTP_MAX);
}
int ap_http_parse_resource(const unsigned char *p, size_t n, struct ap_http_request *r) {
    return parse(p, n, r, AP_RESOURCE_MAX);
}
