#include "parameter.h"
#include "../airplay/plist.h"
#include "../../common/async_log.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>
void cp_parameter_log_name(char out[CP_PARAMETER_LOG_NAME_BYTES + 1], const unsigned char *p,
                           size_t n) {
    size_t i;
    for (i = 0; i < n && i < CP_PARAMETER_LOG_NAME_BYTES; ++i) {
        unsigned char c = p[i];
        out[i] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                         c == '_' || c == '-' || c == '.'
                     ? (char)c
                     : '?';
    }
    out[i] = 0;
}
int cp_parameter_media_type(const char *actual, const char *expected) {
    size_t n = strlen(expected), i;
    for (i = 0; i < n; ++i) {
        if (!actual[i] || tolower((unsigned char)actual[i]) != expected[i]) {
            return 0;
        }
    }
    return actual[n] == 0 || actual[n] == ';' || actual[n] == ' ' || actual[n] == '\t';
}
/* Validate the whole text request before returning or applying anything. */
static unsigned text_parameter(const unsigned char *body, size_t n, int get) {
    size_t at = 0;
    unsigned names = 0;
    if (n > CP_PARAMETER_TEXT_BYTES || memchr(body, 0, n)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    while (at < n) {
        size_t end = at, first = at, last, key_end;
        while (end < n && body[end] != '\r' && body[end] != '\n') {
            ++end;
        }
        last = end;
        while (first < last && (body[first] == ' ' || body[first] == '\t')) {
            ++first;
        }
        while (last > first && (body[last - 1] == ' ' || body[last - 1] == '\t')) {
            --last;
        }
        if (first < last) {
            key_end = first;
            while (key_end < last && body[key_end] != ':') {
                ++key_end;
            }
            char name[CP_PARAMETER_LOG_NAME_BYTES + 1];
            cp_parameter_log_name(name, body + first, key_end - first);
            cp_log_printf("session_parameter format=text operation=%s name=%s value_bytes=%lu\n",
                          get ? "get" : "set", name,
                          (unsigned long)(key_end < last ? last - key_end - 1u : 0));
            if (!get || key_end != last || last - first != sizeof(CP_PARAMETER_NAME) - 1u ||
                memcmp(body + first, CP_PARAMETER_NAME, sizeof(CP_PARAMETER_NAME) - 1u) ||
                names++) {
                return AP_HTTP_RESPONSE_PARAMETER_NOT_UNDERSTOOD;
            }
        }
        at = end;
        if (at < n && body[at] == '\r') {
            ++at;
        }
        if (at < n && body[at] == '\n') {
            ++at;
        }
    }
    return get && !names ? AP_HTTP_RESPONSE_BAD_REQUEST : AP_HTTP_RESPONSE_OK;
}
unsigned cp_parameter_get(const struct ap_http_request *q, const unsigned char *body,
                          const char *receiver_name, unsigned char *out, size_t capacity,
                          size_t *size) {
    *size = 0;
    if (!q->body) {
        return AP_HTTP_RESPONSE_OK;
    }
    if (q->content_type[0] && !cp_parameter_media_type(q->content_type, CP_PARAMETER_TYPE_TEXT)) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_MEDIA_TYPE;
    }
    unsigned status = text_parameter(body, q->body, 1);
    if (status != AP_HTTP_RESPONSE_OK) {
        return status;
    }
    if (!receiver_name || strchr(receiver_name, '\r') || strchr(receiver_name, '\n')) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    int count = snprintf((char *)out, capacity, CP_PARAMETER_NAME ": %s" CP_PARAMETER_LINE_END,
                         receiver_name);
    if (count < 0 || (size_t)count >= capacity) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    *size = (size_t)count;
    return AP_HTTP_RESPONSE_OK;
}
unsigned cp_parameter_set(const struct ap_http_request *q, const unsigned char *body) {
    struct bp_view v;
    unsigned property, value;
    const unsigned char *p;
    size_t n;
    if (!q->body) {
        return AP_HTTP_RESPONSE_OK;
    }
    if (cp_parameter_media_type(q->content_type, CP_PARAMETER_TYPE_TEXT) ||
        (!q->content_type[0] &&
         (q->body < BP_HEADER_BYTES || memcmp(body, BP_MAGIC, BP_HEADER_BYTES)))) {
        return text_parameter(body, q->body, 0);
    }
    if (q->content_type[0] &&
        !cp_parameter_media_type(q->content_type, AP_HTTP_TYPE_BINARY_PLIST)) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_MEDIA_TYPE;
    }
    if (!bp_open(&v, body, q->body) || !bp_dict_valid(&v, v.root) ||
        !bp_dict(&v, v.root, CP_PARAMETER_PROPERTY, &property) ||
        !bp_bytes(&v, property, BP_ASCII_STRING, &p, &n) || !n || memchr(p, 0, n) ||
        !bp_dict(&v, v.root, CP_PARAMETER_VALUE, &value)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    char name[CP_PARAMETER_LOG_NAME_BYTES + 1];
    cp_parameter_log_name(name, p, n);
    cp_log_printf("session_property name=%s result=unsupported effect=none\n", name);
    /* No native property setter is available. In particular, acknowledging
     * volume/timelineOffset cannot stand in for applying it. */
    return AP_HTTP_RESPONSE_PARAMETER_NOT_UNDERSTOOD;
}

enum cp_session_route cp_session_auxiliary_route(const struct ap_http_request *q) {
    if (!strcmp(q->method, AP_HTTP_METHOD_POST) && ap_http_path_is(q->path, CP_SESSION_DIAG_PATH)) {
        return CP_ROUTE_DIAG_INFO;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_GET_PARAMETER)) {
        return CP_ROUTE_GET_PARAMETER;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_SET_PARAMETER)) {
        return CP_ROUTE_SET_PARAMETER;
    }
    if (!strcmp(q->method, AP_HTTP_METHOD_OPTIONS)) {
        return CP_ROUTE_OPTIONS;
    }
    return CP_ROUTE_NOT_FOUND;
}
int cp_session_auxiliary(enum cp_session_route route, const struct ap_http_request *q,
                         const unsigned char *body, const char *receiver_name,
                         struct cp_auxiliary_reply *reply) {
    reply->status = AP_HTTP_RESPONSE_OK;
    reply->type = NULL;
    reply->size = 0;
    switch (route) {
    case CP_ROUTE_OPTIONS:
    case CP_ROUTE_DIAG_INFO:
        return 1;
    case CP_ROUTE_GET_PARAMETER:
        reply->type = CP_PARAMETER_TYPE_TEXT;
        reply->status = cp_parameter_get(q, body, receiver_name, reply->body, sizeof(reply->body),
                                         &reply->size);
        return 1;
    case CP_ROUTE_SET_PARAMETER:
        reply->status = cp_parameter_set(q, body);
        return 1;
    default:
        return 0;
    }
}
