#include "control.h"
#include "../../session/io.h"
#include "../../../common/wireless_audio/buffered_audio.h"
#include "../../session/parameter.h"
#include "../../session/request.h"
#include "../../airplay/plist.h"
#include "../../airplay/playback.h"
#include "../../../common/async_log.h"
#include "../../profile/screen_commands.h"
#include <errno.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
static int sensitive_field(const char *field) {
    char lower[WIRED_DIAGNOSTIC_NAME_BYTES + 1];
    size_t i;
    for (i = 0; field[i] && i < WIRED_DIAGNOSTIC_NAME_BYTES; ++i) {
        lower[i] = (char)tolower((unsigned char)field[i]);
    }
    lower[i] = 0;
    static const char *const private_names[] = {
        "key",      "secret", "token",     "password",   "certificate", "signature", "identity",
        "deviceid", "serial", "bluetooth", "macaddress", "nonce",       "challenge"};
    for (i = 0; i < sizeof(private_names) / sizeof(private_names[0]); ++i) {
        if (strstr(lower, private_names[i])) {
            return 1;
        }
    }
    return 0;
}
static int public_scalar(const char *field) {
    static const char *const names[] = {
        "resourceID", "entity",      "permanentEntity", "appStateID",  "speechMode",
        "type",       "audioFormat", "audioLatencyMs",  "status",      "reason",
        "error",      "sampleRate",  "dataPort",        "controlPort", "timingPort",
        "features",   "nightMode"};
    /* Type-103 control timeline values: RTP timestamps and sequence numbers. */
    static const char *const buffered[] = {
        BAP_FIELD_RATE,          BAP_FIELD_RTP_TIME,        BAP_FIELD_FLUSH_FROM_SEQ,
        BAP_FIELD_FLUSH_FROM_TS, BAP_FIELD_FLUSH_UNTIL_SEQ, BAP_FIELD_FLUSH_UNTIL_TS};
    for (unsigned i = 0; i < sizeof(buffered) / sizeof(buffered[0]); ++i) {
        if (!strcmp(field, buffered[i])) {
            return 1;
        }
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!strcmp(field, names[i])) {
            return 1;
        }
    }
    return 0;
}
static void log_object(const char *source, const struct bp_view *v, unsigned obj, const char *field,
                       unsigned depth, unsigned *budget, unsigned *parents) {
    unsigned kind;
    size_t count;
    if (!*budget || !bp_object_info(v, obj, &kind, &count)) {
        return;
    }
    --*budget;
    if (sensitive_field(field)) {
        cp_log_printf("wired_plist source=%s depth=%u field=%s kind=%u size=%lu redacted=1\n",
                      source, depth, field, kind, (unsigned long)count);
        return;
    }
    uint64_t value;
    if (public_scalar(field) && (kind == BP_INTEGER || kind == BP_SIMPLE) &&
        bp_uint(v, obj, &value)) {
        cp_log_printf("wired_plist source=%s depth=%u field=%s kind=%u size=%lu value=%llu\n",
                      source, depth, field, kind, (unsigned long)count, (unsigned long long)value);
    } else {
        cp_log_printf("wired_plist source=%s depth=%u field=%s kind=%u size=%lu\n", source, depth,
                      field, kind, (unsigned long)count);
    }
    if (depth == WIRED_DIAGNOSTIC_DEPTH) {
        return;
    }
    for (unsigned i = 0; i < depth; ++i) {
        if (parents[i] == obj) {
            return;
        }
    }
    parents[depth] = obj;
    if (kind == BP_DICTIONARY) {
        if (!bp_dict_valid(v, obj)) {
            cp_log_printf("wired_plist source=%s field=%s invalid_dictionary=1\n", source, field);
            return;
        }
        for (unsigned i = 0; i < count && *budget; ++i) {
            unsigned key, child;
            const unsigned char *p;
            size_t n;
            char name[WIRED_DIAGNOSTIC_NAME_BYTES + 1];
            if (!bp_dict_at(v, obj, i, &key, &child) ||
                !bp_bytes(v, key, BP_ASCII_STRING, &p, &n)) {
                break;
            }
            cp_parameter_log_name(name, p, n);
            log_object(source, v, child, name, depth + 1u, budget, parents);
        }
    } else if (kind == BP_ARRAY) {
        for (unsigned i = 0; i < count && *budget; ++i) {
            unsigned child;
            if (!bp_array_at(v, obj, i, &child)) {
                break;
            }
            log_object(source, v, child, "item", depth + 1u, budget, parents);
        }
    }
}
void usb_airplay_control_log_plist(const char *source, const struct bp_view *v, unsigned obj) {
    unsigned budget = WIRED_DIAGNOSTIC_NODES, parents[WIRED_DIAGNOSTIC_DEPTH + 1];
    log_object(source, v, obj, "root", 0, &budget, parents);
    if (!budget) {
        cp_log_printf("wired_plist source=%s truncated=1 node_limit=%u\n", source,
                      WIRED_DIAGNOSTIC_NODES);
    }
}
void usb_airplay_control_log_request(const char *source, const struct ap_http_request *q,
                                     const unsigned char *body) {
    struct bp_view v;
    if (!q->body) {
        cp_log_printf("wired_request source=%s body=empty\n", source);
    } else if (bp_open(&v, body, q->body)) {
        cp_log_printf("wired_request source=%s body=bplist bytes=%lu\n", source,
                      (unsigned long)q->body);
        usb_airplay_control_log_plist(source, &v, v.root);
    } else {
        cp_log_printf("wired_request source=%s body=%s bytes=%lu\n", source,
                      cp_parameter_media_type(q->content_type, WIRED_CONTROL_TYPE_XML) ? "xml"
                                                                                       : "unparsed",
                      (unsigned long)q->body);
    }
}
static void erase(struct usb_airplay_control *c) {
    cp_channel_clear(&c->channel);
    mss_wipe(&c->current, sizeof(c->current));
    mss_wipe(&c->deferred, sizeof(c->deferred));
    c->have_deferred = 0;
    c->timing_port = 0;
    if (c->session) {
        cp_record_reset(&c->session->record);
    }
    c->alt_screen = c->view_areas = c->main_buffered = c->video_playback = c->setup_seen = 0;
    mss_wipe(&c->info, sizeof(c->info));
    mss_wipe(&c->configuration, sizeof(c->configuration));
    mss_wipe(&c->info_writer, sizeof(c->info_writer));
}
void usb_airplay_control_init(struct usb_airplay_control *c) {
    mss_wipe(c, sizeof(*c));
    cp_channel_clear(&c->channel);
    usb_airplay_sap_init(&c->security);
    c->stage = "detached";
}
int usb_airplay_control_clear(struct usb_airplay_control *c) {
    if (!usb_airplay_sap_clear(&c->security)) {
        return 0;
    }
    struct cp_session *session = c->session;
    cp_channel_clear(&c->channel);
    usb_airplay_control_init(c);
    c->session = session;
    return 1;
}
void usb_airplay_control_stop(struct usb_airplay_control *c, uint64_t now) {
    erase(c);
    usb_airplay_sap_stop(&c->security, now);
    c->state = WIRED_CONTROL_STOPPING;
    c->stage = "stopping";
}
static int fail(struct usb_airplay_control *c, const char *stage, int error, uint64_t now) {
    erase(c);
    usb_airplay_sap_stop(&c->security, now);
    c->state = WIRED_CONTROL_FAILED;
    c->error = error;
    c->stage = stage;
    errno = error;
    cp_log_printf("wired_control=failed stage=%s errno=%d\n", stage, error);
    return 0;
}
static int current(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                   uint64_t now) {
    if (c->state == WIRED_CONTROL_DETACHED || c->state == WIRED_CONTROL_STOPPING ||
        c->state == WIRED_CONTROL_FAILED) {
        errno = c->error ? c->error : ENOTCONN;
        return 0;
    }
    if (!owner.usb_authenticated || !owner.usb_epoch || !owner.control_epoch ||
        owner.usb_epoch != c->owner.usb_epoch || owner.control_epoch != c->owner.control_epoch) {
        return fail(c, "owner", ESTALE, now);
    }
    if (now < c->now_ms) {
        return fail(c, "clock", EINVAL, c->now_ms);
    }
    c->now_ms = now;
    if (cp_control_establish_expired(c->progress_ms, now, c->setup_seen)) {
        return fail(c, "idle_deadline", ETIMEDOUT, now);
    }
    return 1;
}
int usb_airplay_control_open(struct usb_airplay_control *c, const char *helper,
                             struct usb_airplay_control_owner owner, uint64_t now) {
    if (c->state != WIRED_CONTROL_DETACHED || c->security.client.pid) {
        errno = EBUSY;
        return 0;
    }
    if (!helper || !*helper || strlen(helper) >= sizeof(c->helper) || !owner.usb_authenticated ||
        !owner.usb_epoch || !owner.control_epoch || !c->session) {
        errno = EINVAL;
        return 0;
    }
    if (!cp_phase_advance(&c->session->lifetime.phase, CP_PHASE_CONNECT)) {
        errno = EBUSY;
        return 0;
    }
    strcpy(c->helper, helper);
    c->owner = owner;
    c->now_ms = c->progress_ms = now;
    c->state = WIRED_CONTROL_WAIT_AUTH;
    c->stage = "wait_auth";
    return 1;
}
int usb_airplay_control_set_device(struct usb_airplay_control *c,
                                   struct usb_airplay_control_owner o,
                                   const struct carplay_info_device *info,
                                   const struct dm_configuration *config, uint64_t now) {
    if (!current(c, o, now)) {
        return 0;
    }
    if (c->state != WIRED_CONTROL_WAIT_AUTH || c->channel.input_n || c->channel.tx_n || !info ||
        !memchr(info->device, 0, sizeof(info->device)) || !carplay_info_mac_valid(info->device) ||
        !carplay_info_configuration_valid(config)) {
        return fail(c, "info_profile", EINVAL, now);
    }
    c->info = *info;
    c->configuration = *config;
    cp_log_printf(
        "wired_control=profile_ready features=0x%llx width=%d height=%d hid=playback,knob\n",
        (unsigned long long)carplay_info_features(CARPLAY_INFO_WIRED), config->width,
        config->height);
    return 1;
}
int usb_airplay_control_configure(struct usb_airplay_control *c, struct usb_airplay_control_owner o,
                                  const struct dm_configuration *config, uint64_t generation,
                                  uint64_t now) {
    if (!current(c, o, now)) {
        return 0;
    }
    if (cp_profile_offer(&c->session->profile, generation) != CP_PROFILE_APPLY) {
        return 1;
    }
    if (!config || !carplay_info_configuration_valid(config)) {
        cp_log_printf(
            "dsicarplay=profile_unavailable reason=configuration_incompatible generation=%llu\n",
            (unsigned long long)generation);
        c->profile_unavailable = 1;
        return 1;
    }
    c->configuration = *config;
    c->profile_unavailable = 0;
    cp_profile_applied(&c->session->profile, generation);
    return 1;
}
int usb_airplay_control_feed(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                             const unsigned char *p, size_t n, uint64_t now) {
    if (!current(c, owner, now)) {
        return 0;
    }
    if ((!p && n) || n > cp_channel_capacity(&c->channel) - c->channel.input_n) {
        return fail(c, "input_bound", EMSGSIZE, now);
    }
    if (n) {
        memcpy(cp_channel_data(&c->channel) + c->channel.input_n, p, n);
        c->channel.input_n += n;
        c->channel.diagnostic.rx_bytes += (uint64_t)n;
        c->channel.diagnostic.last_rx_ms = now;
    }
    /* Fragments alone cannot keep the bootstrap alive indefinitely. */
    return 1;
}
/* Queues a reply to the given request; the reply mirrors its protocol. */
static int reply_to(struct usb_airplay_control *c, const struct usb_airplay_control_request *to,
                    unsigned status, const unsigned char *p, size_t n, const char *type,
                    uint64_t now) {
    const struct ap_http_request *q = &to->request;
    char head[WIRED_CONTROL_HEADER_BYTES];
    if ((!p && n) || n > WIRED_CONTROL_BODY_BYTES) {
        return fail(c, "response_bound", EMSGSIZE, now);
    }
    int h = snprintf(
        head, sizeof(head), "%s %u %s\r\n%s%s%s%sContent-Type: %s\r\nContent-Length: %lu\r\n\r\n",
        to->protocol, status, status == AP_HTTP_RESPONSE_OK ? "OK" : "Error",
        *q->cseq ? "CSeq: " : "", q->cseq, *q->cseq ? "\r\n" : "",
        !strcmp(q->method, AP_HTTP_METHOD_OPTIONS) ? "Public: " CP_SESSION_PUBLIC_METHODS "\r\n"
                                                   : "",
        type, (unsigned long)n);
    if (h < 0 || h >= WIRED_CONTROL_HEADER_BYTES) {
        return fail(c, "response_header", EOVERFLOW, now);
    }
    if (!cp_channel_queue(&c->channel, head, (size_t)h) || !cp_channel_queue(&c->channel, p, n)) {
        return fail(c, "response_queue", ENOBUFS, now);
    }
    return 1;
}
static int response(struct usb_airplay_control *c, unsigned status, const unsigned char *p,
                    size_t n, const char *type, uint64_t now) {
    return reply_to(c, &c->current, status, p, n, type, now);
}
static int auxiliary_response(struct usb_airplay_control *c, unsigned status,
                              const unsigned char *body, size_t n, const char *type, uint64_t now) {
    if (!response(c, status, body, n, type, now)) {
        return 0;
    }
    cp_log_printf("wired_control=request_response method=%s status=%u body_bytes=%lu\n",
                  c->current.request.method, status, (unsigned long)c->current.request.body);
    return 1;
}
/* The state of the session phase when no request is pending. */
static enum usb_airplay_control_state phase_state(const struct usb_airplay_control *c) {
    return cp_phase_in_session(c->session->lifetime.phase)        ? WIRED_CONTROL_READY
           : c->session->lifetime.phase == CP_PHASE_AUTHENTICATED ? WIRED_CONTROL_WAIT_SETUP
                                                                  : WIRED_CONTROL_WAIT_AUTH;
}
static int setup(struct usb_airplay_control *c, const unsigned char *p, size_t n, uint64_t now) {
    struct bp_view v;
    unsigned obj;
    uint64_t et;
    const unsigned char *ekey, *iv;
    size_t key_size, iv_size;
    if (!bp_open(&v, p, n) || !bp_dict_valid(&v, v.root) ||
        bp_dict(&v, v.root, AP_STREAM_FIELD_LIST, &obj) ||
        !bp_dict(&v, v.root, WIRED_CONTROL_FIELD_ET, &obj) || !bp_uint(&v, obj, &et) ||
        et != WIRED_AIRPLAY_ENCRYPTION_MFI_SAP ||
        !bp_dict(&v, v.root, WIRED_CONTROL_FIELD_EKEY, &obj) ||
        !bp_bytes(&v, obj, BP_DATA, &ekey, &key_size) || key_size != MSS_KEY_BYTES ||
        !bp_dict(&v, v.root, WIRED_CONTROL_FIELD_EIV, &obj) ||
        !bp_bytes(&v, obj, BP_DATA, &iv, &iv_size) || iv_size != MSS_IV_BYTES) {
        return fail(c, "initial_setup", EINVAL, now);
    }
    unsigned features, count;
    if (bp_dict(&v, v.root, CP_SCREEN_FIELD_FEATURES, &features)) {
        if (!bp_array_count(&v, features, &count)) {
            return fail(c, "setup_features", EINVAL, now);
        }
        for (unsigned i = 0; i < count; i++) {
            unsigned item;
            const unsigned char *p;
            size_t n;
            if (!bp_array_at(&v, features, i, &item) ||
                !bp_bytes(&v, item, BP_ASCII_STRING, &p, &n)) {
                return fail(c, "setup_feature", EINVAL, now);
            }
            if (n == sizeof(CP_SCREEN_FEATURE_ALT) - 1 && !memcmp(p, CP_SCREEN_FEATURE_ALT, n)) {
                c->alt_screen = 1;
            }
            if (n == sizeof(CP_SCREEN_FEATURE_VIEWS) - 1 &&
                !memcmp(p, CP_SCREEN_FEATURE_VIEWS, n)) {
                c->view_areas = 1;
            }
            if (n == sizeof(WI_SESSION_FEATURE_MAIN_BUFFERED) - 1 &&
                !memcmp(p, WI_SESSION_FEATURE_MAIN_BUFFERED, n)) {
                c->main_buffered = 1;
            }
            if (n == sizeof(AP_PLAYBACK_FEATURE) - 1 && !memcmp(p, AP_PLAYBACK_FEATURE, n)) {
                c->video_playback = 1;
            }
        }
    }
    if (bp_dict(&v, v.root, WIRED_CONTROL_FIELD_TIMING_PORT, &obj)) {
        uint64_t port;
        if (!bp_uint(&v, obj, &port) || !port || port > UINT16_MAX) {
            return fail(c, "timing_port", EINVAL, now);
        }
        c->timing_port = (uint16_t)port;
    }
    if (!usb_airplay_sap_setup(&c->security, c->owner.control_epoch, (unsigned)et, ekey,
                               (unsigned)key_size, iv, (unsigned)iv_size, now)) {
        return fail(c, "sap_decrypt", errno, now);
    }
    c->state = WIRED_CONTROL_KEY_PENDING;
    return 1;
}
/* A SETUP whose body parses without streams is the session SETUP. */
static int session_setup_body(const struct ap_http_request *q, const unsigned char *body) {
    struct bp_view v;
    unsigned streams;
    return bp_open(&v, body, q->body) && !bp_dict(&v, v.root, AP_STREAM_FIELD_LIST, &streams);
}
/* One complete request; 0 when none is ready or one failed (state says). */
static int dispatch(struct usb_airplay_control *c, uint64_t now) {
    struct ap_http_request q;
    c->channel.allow_resources = c->session && c->session->playback.negotiated;
    enum cp_channel_input parsed = cp_channel_next(&c->channel, &q);
    if (parsed < 0) {
        fail(c, "request_framing", EINVAL, now);
        return 0;
    }
    if (parsed == CP_CHANNEL_INCOMPLETE) {
        return 0;
    }
    if (q.response) {
        fail(c, "peer_response", EINVAL, now);
        return 0;
    }
    c->current.request = q;
    char *protocol = c->current.protocol;
    size_t line = 0;
    while (line + WIRED_CONTROL_LINE_END_BYTES <= q.head &&
           memcmp(cp_channel_data(&c->channel) + line, WIRED_CONTROL_LINE_END,
                  WIRED_CONTROL_LINE_END_BYTES)) {
        line++;
    }
    memcpy(protocol, cp_channel_data(&c->channel) + line - (sizeof(c->current.protocol) - 1),
           sizeof(c->current.protocol) - 1);
    protocol[sizeof(c->current.protocol) - 1] = 0;
    const unsigned char *body = cp_channel_data(&c->channel) + q.head;
    int okay;
    if ((!strcmp(q.method, AP_HTTP_METHOD_GET) || !strcmp(q.method, AP_HTTP_METHOD_POST)) &&
        ap_http_path_is(q.path, AP_HTTP_PATH_INFO) && c->info.device[0]) {
        /* Saved USB phones send altScreenURLs in a binary-plist GET body.
         * The current complete receiver profile remains authoritative; this
         * request does not grant capabilities or start a media session. */
        struct bp_view requested;
        if (q.body &&
            (!bp_open(&requested, body, q.body) || !bp_dict_valid(&requested, requested.root))) {
            return fail(c, "info_request", EINVAL, now);
        }
        usb_airplay_control_log_request("info", &q, body);
        if (c->profile_unavailable) {
            if (!auxiliary_response(c, AP_HTTP_RESPONSE_UNAVAILABLE, NULL, 0,
                                    WIRED_CONTROL_TYPE_PLIST, now)) {
                return 0;
            }
        } else {
            cp_profile_freeze(&c->session->profile);
            size_t n;
            if (!carplay_info_build_session(&c->info_writer, CARPLAY_INFO_WIRED, c->info.device,
                                            NULL, 1, &c->configuration, 1,
                                            c->session->playback.allowed, &n) ||
                !response(c, AP_HTTP_RESPONSE_OK, c->info_writer.bytes, n, WIRED_CONTROL_TYPE_PLIST,
                          now)) {
                return fail(c, "info_response", EINVAL, now);
            }
            mss_wipe(&c->info_writer, sizeof(c->info_writer));
            c->stage = "info_queued";
            cp_log_puts("wired_control=info_queued media_ready=0");
        }
    } else if (!strcmp(q.method, AP_HTTP_METHOD_POST) &&
               ap_http_path_is(q.path, WIRED_CONTROL_AUTH_PATH) &&
               (c->state == WIRED_CONTROL_WAIT_AUTH || c->state == WIRED_CONTROL_WAIT_SETUP)) {
        okay = usb_airplay_sap_auth(&c->security, c->helper, c->owner.control_epoch, body,
                                    (unsigned)q.body, now);
        if (!okay) {
            return fail(c, "auth_request", errno, now);
        }
        c->state = WIRED_CONTROL_AUTH_PENDING;
    } else if (c->session->lifetime.phase == CP_PHASE_AUTHENTICATED &&
               !strcmp(q.method, AP_HTTP_METHOD_SETUP) && session_setup_body(&q, body)) {
        /* The session SETUP is the transport's: SAP keys and resources. */
        cp_profile_freeze(&c->session->profile);
        c->setup_seen = 1;
        if (!setup(c, body, q.body, now)) {
            return 0;
        }
    } else {
        /* Every other request goes to the session layer: the shared engine
         * admits it by phase and answers auxiliary requests. */
        c->state = WIRED_CONTROL_SESSION_PENDING;
        c->progress_ms = now;
        return 1;
    }
    cp_channel_consume(&c->channel, &q);
    c->progress_ms = now;
    return 1;
}
int usb_airplay_control_poll(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                             uint64_t now) {
    if (c->state == WIRED_CONTROL_STOPPING || c->state == WIRED_CONTROL_FAILED) {
        usb_airplay_sap_poll(&c->security, c->owner.control_epoch, now);
        if (c->state == WIRED_CONTROL_STOPPING && c->security.state == WIRED_SECURITY_IDLE) {
            return usb_airplay_control_clear(c);
        }
        return 0;
    }
    if (!current(c, owner, now)) {
        return 0;
    }
    usb_airplay_sap_poll(&c->security, c->owner.control_epoch, now);
    if (c->security.state == WIRED_SECURITY_FAILED) {
        return fail(c, "sap", c->security.client.error ? c->security.client.error : EIO, now);
    }
    if (c->state == WIRED_CONTROL_AUTH_PENDING && c->security.state == WIRED_SECURITY_AUTH_READY) {
        unsigned char body[MSS_PAYLOAD_MAX];
        unsigned n = 0;
        int okay = usb_airplay_sap_auth_response(&c->security, c->owner.control_epoch, body,
                                                 sizeof(body), &n) &&
                   response(c, AP_HTTP_RESPONSE_OK, body, n, WIRED_CONTROL_TYPE_BYTES, now);
        mss_wipe(body, sizeof(body));
        if (!okay) {
            if (c->state != WIRED_CONTROL_FAILED) {
                fail(c, "auth_response", EIO, now);
            }
            return 0;
        }
        /* Authenticated once the reply is queued, as WLAN pair-verify; a
         * repeated auth-setup keeps the authenticated phase. */
        if (c->session->lifetime.phase == CP_PHASE_CONNECTED &&
            !cp_phase_advance(&c->session->lifetime.phase, CP_PHASE_AUTHENTICATE)) {
            return fail(c, "phase", EPROTO, now);
        }
        c->state = WIRED_CONTROL_WAIT_SETUP;
        c->progress_ms = now;
    } else if (c->state == WIRED_CONTROL_KEY_PENDING &&
               c->security.state == WIRED_SECURITY_KEY_READY) {
        c->state = WIRED_CONTROL_SETUP_PREPARED;
        c->stage = "setup_resources_required";
        c->progress_ms = now;
        cp_log_puts("wired_control=setup_prepared media_ready=0");
    }
    /* Every complete request is handled until one is pending; the control
     * channel is not read while the whole-TEARDOWN reply drains. */
    while ((c->state == WIRED_CONTROL_WAIT_AUTH || c->state == WIRED_CONTROL_WAIT_SETUP ||
            c->state == WIRED_CONTROL_READY) &&
           !cp_phase_finishing(c->session->lifetime.phase) && dispatch(c, now)) {
    }
    return c->state != WIRED_CONTROL_FAILED;
}
int usb_airplay_control_tx(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                           uint64_t now, const unsigned char **p, size_t *n) {
    if (p) {
        *p = NULL;
    }
    if (n) {
        *n = 0;
    }
    if (!current(c, owner, now) || !p || !n || !cp_channel_pending(&c->channel)) {
        return 0;
    }
    *p = c->channel.tx + c->channel.tx_at;
    *n = cp_channel_pending(&c->channel);
    return 1;
}
int usb_airplay_control_sent(struct usb_airplay_control *c, struct usb_airplay_control_owner owner,
                             size_t n, uint64_t now) {
    if (!current(c, owner, now)) {
        return 0;
    }
    if (n > cp_channel_pending(&c->channel)) {
        return fail(c, "write_completion", EINVAL, now);
    }
    if (n) {
        c->progress_ms = now;
        c->channel.diagnostic.tx_bytes += (uint64_t)n;
        c->channel.diagnostic.last_tx_ms = now;
    }
    c->channel.tx_at += n;
    if (c->channel.tx_at == c->channel.tx_n) {
        mss_wipe(c->channel.tx, c->channel.tx_n);
        c->channel.tx_at = c->channel.tx_n = 0;
    }
    return 1;
}
int usb_airplay_control_setup_response(struct usb_airplay_control *c,
                                       struct usb_airplay_control_owner owner,
                                       const unsigned char *p, size_t n, uint64_t now) {
    struct bp_view v;
    if (!current(c, owner, now)) {
        return 0;
    }
    if (c->state != WIRED_CONTROL_SETUP_PREPARED || !p || !bp_open(&v, p, n) ||
        !bp_dict_valid(&v, v.root)) {
        return fail(c, "setup_response", EINVAL, now);
    }
    if (!response(c, AP_HTTP_RESPONSE_OK, p, n, WIRED_CONTROL_TYPE_PLIST, now)) {
        return 0;
    }
    /* The session begins once its reply is queued, as on WLAN. */
    if (!cp_phase_advance(&c->session->lifetime.phase, CP_PHASE_SETUP)) {
        return fail(c, "phase", EPROTO, now);
    }
    c->state = WIRED_CONTROL_READY;
    c->progress_ms = now;
    return 1;
}
int usb_airplay_control_screen_keys(struct usb_airplay_control *c,
                                    struct usb_airplay_control_owner owner, uint64_t id,
                                    unsigned char key[WIRED_SCREEN_KEY_BYTES],
                                    unsigned char iv[WIRED_SCREEN_IV_BYTES], uint64_t now) {
    if (current(c, owner, now) &&
        (c->state == WIRED_CONTROL_SETUP_PREPARED || c->state == WIRED_CONTROL_READY ||
         c->state == WIRED_CONTROL_SESSION_PENDING) &&
        usb_airplay_sap_screen_keys(&c->security, c->owner.control_epoch, id, key, iv)) {
        return 1;
    }
    if (key) {
        mss_wipe(key, WIRED_SCREEN_KEY_BYTES);
    }
    if (iv) {
        mss_wipe(iv, WIRED_SCREEN_IV_BYTES);
    }
    return 0;
}
int usb_airplay_control_session_request(struct usb_airplay_control *c,
                                        struct usb_airplay_control_owner owner,
                                        const struct ap_http_request **q,
                                        const unsigned char **body, uint64_t now) {
    if (q) {
        *q = NULL;
    }
    if (body) {
        *body = NULL;
    }
    if (!current(c, owner, now) || c->state != WIRED_CONTROL_SESSION_PENDING || !q || !body) {
        return 0;
    }
    *q = &c->current.request;
    *body = cp_channel_data(&c->channel) + c->current.request.head;
    return 1;
}
int usb_airplay_control_session_response(struct usb_airplay_control *c,
                                         struct usb_airplay_control_owner owner, unsigned status,
                                         const unsigned char *body, size_t n, uint64_t now) {
    return usb_airplay_control_session_reply(c, owner, status, NULL, body, n, now);
}
int usb_airplay_control_session_defer(struct usb_airplay_control *c,
                                      struct usb_airplay_control_owner owner, uint64_t now) {
    if (!current(c, owner, now)) {
        return 0;
    }
    if (c->state != WIRED_CONTROL_SESSION_PENDING || c->have_deferred) {
        return fail(c, "session_defer", EPROTO, now);
    }
    c->deferred = c->current;
    c->have_deferred = 1;
    cp_channel_consume(&c->channel, &c->current.request);
    c->state = phase_state(c);
    return 1;
}
const struct ap_http_request *
usb_airplay_control_reply_request(const struct usb_airplay_control *c) {
    return c->state == WIRED_CONTROL_SESSION_PENDING ? &c->current.request
           : c->have_deferred                        ? &c->deferred.request
                                                     : NULL;
}
int usb_airplay_control_session_reply(struct usb_airplay_control *c,
                                      struct usb_airplay_control_owner owner, unsigned status,
                                      const char *type, const unsigned char *body, size_t n,
                                      uint64_t now) {
    if (!current(c, owner, now)) {
        return 0;
    }
    type = type ? type : WIRED_CONTROL_TYPE_PLIST;
    if (c->state == WIRED_CONTROL_SESSION_PENDING) {
        if (c->current.request.total > c->channel.input_n ||
            !reply_to(c, &c->current, status, body, n, type, now)) {
            return fail(c, "session_response", EPROTO, now);
        }
        cp_channel_consume(&c->channel, &c->current.request);
        /* A request answered before the session SETUP returns to its phase. */
        c->state = phase_state(c);
    } else if (c->have_deferred) {
        if (!reply_to(c, &c->deferred, status, body, n, type, now)) {
            return fail(c, "session_response", EPROTO, now);
        }
        mss_wipe(&c->deferred, sizeof(c->deferred));
        c->have_deferred = 0;
    } else {
        return fail(c, "session_response", EPROTO, now);
    }
    c->progress_ms = now;
    return 1;
}
