#include "streams.h"
#include "../airplay/http.h"
#include "../../common/airplay/stream.h"
#include "../../common/async_log.h"
#include <string.h>
void cp_teardown_rejected_log(unsigned status, const char *reason) {
    cp_log_printf("teardown scope=streams reason=%s result=rejected status=%u\n", reason, status);
}
static unsigned refuse(unsigned status, const char *reason) {
    cp_teardown_rejected_log(status, reason);
    return status;
}
/* Resolves one selector against its lane: 0 when accepted, else the status. */
static unsigned resolve(const struct cp_teardown_lanes *lanes, void *owner,
                        struct cp_stream_selector *selector, const char **reason) {
    int lane = lanes->lane(owner, selector);
    if (lane == -2) {
        *reason = "ambiguous_selector";
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (lane == -3) {
        *reason = "stream_id_mismatch";
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    selector->lane = lane;
    unsigned known;
    if (lane < 0) {
        cp_log_printf("teardown scope=stream type=%llu reason=unsupported_type result=rejected\n",
                      (unsigned long long)selector->type);
        *reason = "unsupported_type";
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    uint64_t id = lanes->identity(owner, lane, selector->type, &known);
    if (!selector->id_present) {
        selector->id = id;
    } else if (!selector->id_valid || !known || selector->id != id) {
        cp_log_printf("teardown scope=stream type=%llu id=%llu id_valid=%u "
                      "reason=connection_id_mismatch result=rejected\n",
                      (unsigned long long)selector->type,
                      (unsigned long long)(selector->id_valid ? selector->id : 0),
                      selector->id_valid);
        *reason = "connection_id_mismatch";
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    return 0;
}
unsigned cp_stream_teardown(const struct bp_view *view, unsigned array,
                            struct cp_stream_selector *selected, unsigned capacity,
                            const struct cp_teardown_lanes *lanes, void *owner) {
    unsigned count;
    if (!bp_array_count(view, array, &count) || !count || count > capacity) {
        return refuse(AP_HTTP_RESPONSE_BAD_REQUEST, "invalid_streams");
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned entry, object, status;
        const char *reason;
        memset(&selected[i], 0, sizeof(selected[i]));
        if (!bp_array_at(view, array, i, &entry) || !bp_dict_valid(view, entry) ||
            !bp_dict(view, entry, AP_STREAM_FIELD_TYPE, &object) ||
            !bp_uint(view, object, &selected[i].type)) {
            return refuse(AP_HTTP_RESPONSE_BAD_REQUEST, "invalid_selector");
        }
        selected[i].id_present = bp_dict(view, entry, AP_STREAM_FIELD_ID, &selected[i].id_object);
        if (selected[i].id_present) {
            selected[i].id_valid = bp_uint(view, selected[i].id_object, &selected[i].id);
        }
        selected[i].stream_id_present = bp_dict(view, entry, AP_STREAM_FIELD_STREAM_ID, &object);
        if (selected[i].stream_id_present) {
            unsigned kind;
            size_t size;
            selected[i].stream_id_valid = bp_object_info(view, object, &kind, &size) &&
                                          kind == BP_INTEGER &&
                                          bp_uint(view, object, &selected[i].stream_id);
            if (!selected[i].stream_id_valid) {
                return refuse(AP_HTTP_RESPONSE_BAD_REQUEST, "invalid_stream_id");
            }
        }
        selected[i].role_present = bp_dict(view, entry, WAC_FIELD_AUDIO_TYPE, &object);
        if (selected[i].role_present) {
            const unsigned char *bytes;
            size_t size;
            if (!bp_bytes(view, object, BP_ASCII_STRING, &bytes, &size) ||
                (selected[i].role = ap_setup_classify_role(bytes, size)) == AP_SETUP_ROLE_UNKNOWN) {
                return refuse(AP_HTTP_RESPONSE_BAD_REQUEST, "invalid_audio_type");
            }
        }
        if ((status = resolve(lanes, owner, &selected[i], &reason))) {
            return refuse(status, reason);
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned j;
        for (j = 0; j < i && selected[j].lane != selected[i].lane; ++j) {
        }
        if (j < i) {
            continue;
        }
        int lane = selected[i].lane;
        unsigned active = lanes->close(owner, lane, selected[i].type);
        cp_log_printf("teardown scope=stream type=%u id=%llu reason=peer_request result=%s\n",
                      (unsigned)selected[i].type, (unsigned long long)selected[i].id,
                      active ? "closed" : "already_closed");
    }
    return AP_HTTP_RESPONSE_OK;
}

int cp_setup_reply_root(struct bp_writer *writer, const unsigned *items, unsigned count) {
    unsigned key = (unsigned)bp_text(writer, AP_STREAM_FIELD_LIST);
    unsigned value = (unsigned)bp_array(writer, items, count);
    return bp_object(writer, &key, &value, 1);
}

void cp_setup_pending_clear(struct cp_setup_pending *p) {
    volatile unsigned char *bytes = p->reply;
    for (size_t i = 0; i < p->reply_size; ++i) {
        bytes[i] = 0;
    }
    p->reply_size = p->count = p->active = 0;
}
int cp_stream_ids_used(const struct cp_stream_ids *ids, uint64_t id) {
    for (unsigned i = 0; i < ids->count; ++i) {
        if (ids->id[i] == id) {
            return 1;
        }
    }
    return 0;
}
int cp_stream_ids_reserve(struct cp_stream_ids *ids, uint64_t id) {
    if (ids->count == CP_STREAM_EPOCH_IDS) {
        return 0;
    }
    ids->id[ids->count++] = id;
    return 1;
}
void cp_stream_ids_clear(struct cp_stream_ids *ids) {
    memset(ids, 0, sizeof(*ids));
}
int cp_setup_reply_item(struct bp_writer *w, const struct setup_stream *stream, unsigned fields,
                        uint64_t stream_id) {
    enum { REPLY_ITEM_FIELDS = 7 };
    unsigned keys[REPLY_ITEM_FIELDS], values[REPLY_ITEM_FIELDS], count = 0;
    keys[count] = (unsigned)bp_text(w, AP_STREAM_FIELD_TYPE);
    values[count++] = (unsigned)bp_int(w, stream->type);
    keys[count] = (unsigned)bp_text(w, AP_STREAM_FIELD_DATA_PORT);
    values[count++] = (unsigned)bp_int(w, stream->data_port);
    if (fields & CP_SETUP_REPLY_CONTROL_PORT) {
        keys[count] = (unsigned)bp_text(w, AP_STREAM_FIELD_CONTROL_PORT);
        values[count++] = (unsigned)bp_int(w, stream->control_port);
    }
    if (fields & CP_SETUP_REPLY_STREAM_ID) {
        keys[count] = (unsigned)bp_text(w, AP_STREAM_FIELD_STREAM_ID);
        values[count++] = (unsigned)bp_int(w, stream_id);
    }
    if ((fields & CP_SETUP_REPLY_CONNECTION_ID) ||
        ((fields & CP_SETUP_REPLY_CONNECTION_ID_PRESENT) && stream->connection_id_present)) {
        keys[count] = (unsigned)bp_text(w, AP_STREAM_FIELD_ID);
        values[count++] = (unsigned)bp_int(w, stream->id);
    }
    if (fields & CP_SETUP_REPLY_BUFFERED) {
        keys[count] = (unsigned)bp_text(w, BAP_FIELD_BUFFER_SIZE);
        values[count++] = (unsigned)bp_int(w, stream->audio_buffer_bytes);
        keys[count] = (unsigned)bp_text(w, BAP_FIELD_ARRIVAL_LATENCY);
        values[count++] = (unsigned)bp_int(w, 0);
    }
    return bp_object(w, keys, values, count);
}
int cp_setup_reply_control_item(struct bp_writer *w, uint64_t type, uint64_t stream_id) {
    unsigned keys[2], values[2];
    keys[0] = (unsigned)bp_text(w, AP_STREAM_FIELD_TYPE);
    values[0] = (unsigned)bp_int(w, type);
    keys[1] = (unsigned)bp_text(w, AP_STREAM_FIELD_STREAM_ID);
    values[1] = (unsigned)bp_int(w, stream_id);
    return bp_object(w, keys, values, 2);
}

void cp_playback_reset(struct cp_playback *p) {
    memset(p, 0, sizeof(*p));
}
int cp_playback_find(const struct cp_playback *p, uint64_t stream_id) {
    for (unsigned i = 0; i < CP_PLAYBACK_STREAMS; ++i) {
        if (p->stream[i].active && p->stream[i].stream_id == stream_id) {
            return (int)i;
        }
    }
    return stream_id >= CP_PLAYBACK_FIRST_STREAM_ID &&
                   stream_id < (uint64_t)CP_PLAYBACK_FIRST_STREAM_ID + p->issued
               ? -1
               : -2;
}
unsigned cp_playback_open(struct cp_playback *p, const struct ap_setup_descriptor *d,
                          uint64_t *stream_id) {
    int free_slot = -1;
    if (!ap_setup_playback_valid(d)) {
        return AP_HTTP_RESPONSE_BAD_REQUEST;
    }
    if (d->wants_dedicated_socket.value) {
        return AP_HTTP_RESPONSE_UNSUPPORTED_TRANSPORT;
    }
    for (unsigned i = 0; i < CP_PLAYBACK_STREAMS; ++i) {
        if (!p->stream[i].active) {
            free_slot = free_slot < 0 ? (int)i : free_slot;
        } else if (d->instance_uuid_present &&
                   ap_setup_uuid_equal(d->instance_uuid, d->instance_uuid_size,
                                       p->stream[i].instance)) {
            return AP_HTTP_RESPONSE_INVALID_STATE;
        }
    }
    if (free_slot < 0 || p->issued >= CP_PLAYBACK_ISSUE_LIMIT) {
        return AP_HTTP_RESPONSE_UNAVAILABLE;
    }
    struct cp_playback_stream *e = &p->stream[free_slot];
    e->active = 1;
    e->stream_id = CP_PLAYBACK_FIRST_STREAM_ID + p->issued++;
    e->instance[0] = 0;
    if (d->instance_uuid_present) {
        memcpy(e->instance, d->instance_uuid, RX_UUID_TEXT_BYTES);
        e->instance[RX_UUID_TEXT_BYTES] = 0;
    }
    *stream_id = e->stream_id;
    return AP_HTTP_RESPONSE_OK;
}
unsigned cp_playback_close(struct cp_playback *p, uint64_t stream_id) {
    int slot = cp_playback_find(p, stream_id);
    if (slot < 0) {
        return 0;
    }
    memset(&p->stream[slot], 0, sizeof(p->stream[slot]));
    return 1;
}
