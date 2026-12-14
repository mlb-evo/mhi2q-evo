#ifndef AIRPLAY_HTTP_H
#define AIRPLAY_HTTP_H
#include <stddef.h>
#include <stdint.h>
#define AP_HTTP_TYPE_BINARY_PLIST "application/x-apple-binary-plist"
#define AP_HTTP_MAX 65536u
#define AP_RESOURCE_MAX (8u * 1024u * 1024u)
#define AP_HTTP_HEADER_MAX_BYTES 8192u
#define AP_HTTP_HEADER_CONTENT_LENGTH "content-length"
#define AP_HTTP_HEADER_CONTENT_TYPE "content-type"
#define AP_HTTP_HEADER_TRANSFER_ENCODING "transfer-encoding"
#define AP_HTTP_HEADER_CSEQ "cseq"
/* Playback V2 stream binding (lower case, matched case-insensitively). */
#define AP_HTTP_HEADER_STREAM_ID "x-apple-streamid"
#define AP_HTTP_HTTP_VERSION "HTTP/1.1"
#define AP_HTTP_RTSP_VERSION "RTSP/1.0"
#define AP_HTTP_PATH_INFO "/info"
#define AP_HTTP_STATUS_OK "200"
#define AP_HTTP_METHOD_GET "GET"
#define AP_HTTP_METHOD_POST "POST"
#define AP_HTTP_METHOD_GET_PARAMETER "GET_PARAMETER"
#define AP_HTTP_METHOD_SET_PARAMETER "SET_PARAMETER"
#define AP_HTTP_METHOD_OPTIONS "OPTIONS"
#define AP_HTTP_METHOD_SETUP "SETUP"
#define AP_HTTP_METHOD_RECORD "RECORD"
#define AP_HTTP_METHOD_TEARDOWN "TEARDOWN"
/* HTTP/RTSP response status codes used by the receiver. */
enum ap_http_response_status {
    AP_HTTP_RESPONSE_OK = 200,
    AP_HTTP_RESPONSE_BAD_REQUEST = 400,
    AP_HTTP_RESPONSE_FORBIDDEN = 403,
    AP_HTTP_RESPONSE_NOT_FOUND = 404,
    AP_HTTP_RESPONSE_UNSUPPORTED_MEDIA_TYPE = 415,
    AP_HTTP_RESPONSE_PARAMETER_NOT_UNDERSTOOD = 451,
    AP_HTTP_RESPONSE_INVALID_STATE = 455,
    AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT = 461,
    AP_HTTP_RESPONSE_UNAVAILABLE = 503
};
/* Parser storage bound, including NUL; includes buffered audio control methods. */
#define AP_HTTP_METHOD_TEXT_BYTES 32u
#define AP_HTTP_CONTENT_TYPE_BYTES 128u
/* X-Apple-StreamID state. Unlike CSeq a malformed or repeated value does
 * not fail the message: legacy routes never read it, and the Playback V2
 * route refuses an invalid binding. */
enum ap_http_stream_id {
    AP_HTTP_STREAM_ID_ABSENT,
    AP_HTTP_STREAM_ID_VALID,
    AP_HTTP_STREAM_ID_INVALID
};
struct ap_http_request {
    char method[AP_HTTP_METHOD_TEXT_BYTES], path[128], cseq[24];
    char content_type[AP_HTTP_CONTENT_TYPE_BYTES];
    size_t head, body, total;
    unsigned response;
    enum ap_http_stream_id stream_id_state;
    uint64_t stream_id;
};
/* Case-insensitive suffix match used by the saved CarPlay URL dispatcher. */
int ap_http_path_is(const char *path, const char *suffix);
/* 1 complete, 0 incomplete, -1 invalid. No transfer encoding/chunked messages. */
int ap_http_parse_resource(const unsigned char *, size_t, struct ap_http_request *);
int ap_http_parse(const unsigned char *, size_t, struct ap_http_request *);
#endif
