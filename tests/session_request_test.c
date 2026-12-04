#include "../src/carplay_manager/session/request.h"
#include "../src/carplay_manager/session/parameter.h"
#include <assert.h>
#include <string.h>
static enum cp_session_route route(const char *method, const char *path) {
    struct ap_http_request q;
    memset(&q, 0, sizeof(q));
    strcpy(q.method, method);
    strcpy(q.path, path);
    return cp_session_route(&q);
}
int main(void) {
    /* Independent literal method/path pairs. */
    assert(route("POST", "/command") == CP_ROUTE_COMMAND);
    assert(route("POST", "/feedback") == CP_ROUTE_FEEDBACK);
    assert(route("OPTIONS", "*") == CP_ROUTE_OPTIONS);
    assert(route("SETUP", "rtsp://fe80::1/123") == CP_ROUTE_SETUP);
    assert(route("RECORD", "rtsp://fe80::1/123") == CP_ROUTE_RECORD);
    assert(route("TEARDOWN", "rtsp://fe80::1/123") == CP_ROUTE_TEARDOWN);
    assert(route("GET", "/info") == CP_ROUTE_NOT_FOUND);
    assert(route("POST", "/auth-setup") == CP_ROUTE_NOT_FOUND);
    assert(route("GET_PARAMETER", "rtsp://fe80::1/123") == CP_ROUTE_GET_PARAMETER);
    assert(route("SET_PARAMETER", "rtsp://fe80::1/123") == CP_ROUTE_SET_PARAMETER);
    assert(route("POST", "/diag-info") == CP_ROUTE_DIAG_INFO);
    assert(route("GET", "/diag-info") == CP_ROUTE_NOT_FOUND);
    /* Shared auxiliary answers: literal RTSP statuses and body. */
    struct ap_http_request q;
    unsigned char out[64];
    size_t n;
    memset(&q, 0, sizeof(q));
    assert(cp_parameter_get(&q, NULL, "Audi", out, sizeof(out), &n) == 200 && !n);
    q.body = 6;
    strcpy(q.content_type, "Text/Parameters; charset=utf-8");
    assert(cp_parameter_get(&q, (const unsigned char *)"name\r\n", "Audi", out, sizeof(out), &n) ==
           200);
    assert(n == 12 && !memcmp(out, "name: Audi\r\n", 12));
    assert(cp_parameter_get(&q, (const unsigned char *)"name\r\n", "A\nB", out, sizeof(out), &n) ==
           503);
    q.body = 14;
    assert(cp_parameter_get(&q, (const unsigned char *)"name\r\nvolume\r\n", "Audi", out,
                            sizeof(out), &n) == 451);
    strcpy(q.content_type, "application/octet-stream");
    q.body = 6;
    assert(cp_parameter_get(&q, (const unsigned char *)"name\r\n", "Audi", out, sizeof(out), &n) ==
           415);
    strcpy(q.content_type, "text/parameters");
    q.body = 12;
    assert(cp_parameter_set(&q, (const unsigned char *)"volume: -10\n") == 451);
    q.body = 0;
    assert(cp_parameter_set(&q, NULL) == 200);
    /* Auxiliary routes by method only: a /command or /feedback path does not
     * make OPTIONS or GET_PARAMETER a session route here. */
    struct ap_http_request a;
    memset(&a, 0, sizeof(a));
    strcpy(a.method, "OPTIONS");
    strcpy(a.path, "/command");
    assert(cp_session_auxiliary_route(&a) == CP_ROUTE_OPTIONS);
    strcpy(a.method, "POST");
    assert(cp_session_auxiliary_route(&a) == CP_ROUTE_NOT_FOUND);
    strcpy(a.path, "/diag-info");
    assert(cp_session_auxiliary_route(&a) == CP_ROUTE_DIAG_INFO);
    strcpy(a.method, "SETUP");
    assert(cp_session_auxiliary_route(&a) == CP_ROUTE_NOT_FOUND);
    struct cp_auxiliary_reply reply;
    assert(cp_session_auxiliary(CP_ROUTE_OPTIONS, &a, NULL, "Audi", &reply) &&
           reply.status == 200 && !reply.type && !reply.size);
    assert(cp_session_auxiliary(CP_ROUTE_DIAG_INFO, &a, NULL, "Audi", &reply) &&
           reply.status == 200 && !reply.type && !reply.size);
    assert(!cp_session_auxiliary(CP_ROUTE_SETUP, &a, NULL, "Audi", &reply));
    q.body = 6;
    assert(cp_session_auxiliary(CP_ROUTE_GET_PARAMETER, &q, (const unsigned char *)"name\r\n",
                                "Audi", &reply) &&
           reply.status == 200 && !strcmp(reply.type, "text/parameters") && reply.size == 12 &&
           !memcmp(reply.body, "name: Audi\r\n", 12));
    q.body = 12;
    assert(cp_session_auxiliary(CP_ROUTE_SET_PARAMETER, &q, (const unsigned char *)"volume: -10\n",
                                "Audi", &reply) &&
           reply.status == 451 && !reply.type && !reply.size);
    return 0;
}
