#include "rgd_tlv.h"
#include "../../common/iap2/iap2_control_codec.h"
#include "../../common/iap2/iap2_messages.h"
#include <string.h>

/* Value widths of fixed-size fields. */
enum { RGD_U8_BYTES = 1, RGD_U16_BYTES = 2, RGD_U32_BYTES = 4, RGD_U64_BYTES = 8 };
/* iOS packs multi-part text (street + stop) with newlines. The cluster line and
 * the line-based Java bus text are single-line, so newlines become this separator. */
static const char rgd_line_separator[] = " / ";

static unsigned rd16(const unsigned char *p) {
    return (unsigned)p[0] << 8 | p[1];
}
static uint32_t rd32(const unsigned char *p) {
    return (uint32_t)rd16(p) << 16 | rd16(p + 2);
}
static uint64_t rd64(const unsigned char *p) {
    return (uint64_t)rd32(p) << 32 | rd32(p + 4);
}

static void copy_text(char *out, size_t cap, const unsigned char *p, size_t n) {
    size_t at = 0;
    for (size_t i = 0; i < n && p[i] && at + 1 < cap; ++i) {
        if (p[i] == '\r' || p[i] == '\n') {
            if (p[i] == '\r' && i + 1 < n && p[i + 1] == '\n') {
                ++i;
            }
            for (size_t s = 0; s + 1 < sizeof(rgd_line_separator) && at + 1 < cap; ++s) {
                out[at++] = rgd_line_separator[s];
            }
            continue;
        }
        out[at++] = (char)p[i];
    }
    out[at] = 0;
}

/* Exit info is UTF-8; keep bytes >= 0x80 and replace ASCII controls. */
static void copy_printable(char *out, size_t cap, const unsigned char *p, size_t n) {
    size_t at = 0;
    for (size_t i = 0; i < n && p[i] && at + 1 < cap; ++i) {
        out[at++] = (p[i] >= 0x80 || (p[i] >= 0x20 && p[i] < 0x7f)) ? (char)p[i] : '?';
    }
    out[at] = 0;
}

static void read_u16_list(const unsigned char *p, size_t n, uint16_t *out, uint16_t *count,
                          unsigned cap) {
    *count = 0;
    for (size_t i = 0; i + RGD_U16_BYTES <= n && *count < cap; i += RGD_U16_BYTES) {
        out[(*count)++] = (uint16_t)rd16(p + i);
    }
}

static void lane_reset(struct rgd_lane *lane, unsigned position) {
    memset(lane, 0, sizeof(*lane));
    lane->position = (uint16_t)position;
    lane->direction = IAP2_RGD_ANGLE_NONE;
}

/* One LaneInformation group; a group may pack several position-led lanes.
 * Clears *complete unless every lane carries both position and status and the
 * group fits without truncation (an ordered, explicit snapshot). */
static unsigned parse_lane_information(const unsigned char *p, size_t n, struct rgd_lane *lanes,
                                       unsigned cap, uint8_t *complete) {
    enum { LANE_HAS_POSITION = 1u, LANE_HAS_STATUS = 2u };
    unsigned char fields[RGD_MAX_LANES] = {0};
    int current = -1, highlighted = 0;
    unsigned count = 0;
    size_t at = 0;
    if (!cap || n < IAP2_CONTROL_TLV_HEADER_BYTES) {
        *complete = 0;
        return 0;
    }
    while (at + IAP2_CONTROL_TLV_HEADER_BYTES <= n) {
        unsigned length = rd16(p + at), tag = rd16(p + at + IAP2_CONTROL_TLV_TAG_OFFSET);
        const unsigned char *v = p + at + IAP2_CONTROL_TLV_HEADER_BYTES;
        size_t vn = length - IAP2_CONTROL_TLV_HEADER_BYTES;
        if (tag <= IAP2_RGD_LANE_INFO_HIGHLIGHT &&
            (tag == IAP2_RGD_LANE_INFO_POSITION || current < 0)) {
            if (count >= cap) {
                *complete = 0;
                break;
            }
            current = (int)count++;
            lane_reset(&lanes[current], (unsigned)current);
            highlighted = 0;
        }
        at += length;
        if (tag > IAP2_RGD_LANE_INFO_HIGHLIGHT) {
            continue; /* forward-compatible field */
        }
        struct rgd_lane *lane = &lanes[current];
        if (tag == IAP2_RGD_LANE_INFO_POSITION) {
            if (vn >= RGD_U8_BYTES) {
                fields[current] |= LANE_HAS_POSITION;
            }
            if (vn >= RGD_U16_BYTES) {
                lane->position = (uint16_t)rd16(v);
            } else if (vn >= RGD_U8_BYTES) {
                lane->position = v[0];
            }
        } else if (tag == IAP2_RGD_LANE_INFO_STATUS && vn >= RGD_U8_BYTES) {
            lane->status = v[0];
            fields[current] |= LANE_HAS_STATUS;
        } else if (tag == IAP2_RGD_LANE_INFO_ANGLE) {
            size_t i = 0;
            while (i < vn && lane->angle_count < RGD_MAX_LANE_ANGLES) {
                int16_t angle;
                if (i + RGD_U16_BYTES <= vn) {
                    angle = (int16_t)rd16(v + i);
                    i += RGD_U16_BYTES;
                } else {
                    angle = (int16_t)v[i++];
                }
                lane->angles[lane->angle_count++] = angle;
                if (!highlighted && lane->direction == IAP2_RGD_ANGLE_NONE) {
                    lane->direction = angle;
                }
            }
            if (i < vn) {
                *complete = 0;
            }
        } else if (tag == IAP2_RGD_LANE_INFO_HIGHLIGHT && vn >= RGD_U8_BYTES) {
            lane->direction = vn >= RGD_U16_BYTES ? (int16_t)rd16(v) : (int16_t)v[0];
            highlighted = 1;
        }
    }
    if (at != n) {
        *complete = 0;
    }
    for (unsigned i = 0; i < count; ++i) {
        if (fields[i] != (LANE_HAS_POSITION | LANE_HAS_STATUS)) {
            *complete = 0;
        }
    }
    return count;
}

/* Framing of a TLV sequence; LaneInformation is the only nested container. */
static int sequence_valid(const unsigned char *p, size_t n, int lane_message) {
    for (size_t at = 0; at < n;) {
        if (n - at < IAP2_CONTROL_TLV_HEADER_BYTES) {
            return 0;
        }
        unsigned length = rd16(p + at);
        if (length < IAP2_CONTROL_TLV_HEADER_BYTES || length > n - at) {
            return 0;
        }
        if (lane_message &&
            rd16(p + at + IAP2_CONTROL_TLV_TAG_OFFSET) == IAP2_RGD_LANE_INFORMATION &&
            !sequence_valid(p + at + IAP2_CONTROL_TLV_HEADER_BYTES,
                            length - IAP2_CONTROL_TLV_HEADER_BYTES, 0)) {
            return 0;
        }
        at += length;
    }
    return 1;
}

/* The whole CSM is checked before any field can reach the caches. */
static int message_valid(const unsigned char *m, size_t n, unsigned id) {
    return m && n >= IAP2_CONTROL_CSM_HEADER_BYTES &&
           !memcmp(m, IAP2_CONTROL_CSM_MARKER, IAP2_CONTROL_CSM_MARKER_BYTES) &&
           rd16(m + IAP2_CONTROL_CSM_LENGTH_OFFSET) == n &&
           rd16(m + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) == id &&
           sequence_valid(m + IAP2_CONTROL_CSM_HEADER_BYTES, n - IAP2_CONTROL_CSM_HEADER_BYTES,
                          id == IAP2_MSG_LANE_GUIDANCE_UPDATE);
}

struct tlv_cursor {
    const unsigned char *p;
    size_t n, at;
};
/* Next TLV of an already validated message. */
static int next_tlv(struct tlv_cursor *c, unsigned *tag, const unsigned char **v, size_t *vn) {
    if (c->at + IAP2_CONTROL_TLV_HEADER_BYTES > c->n) {
        return 0;
    }
    unsigned length = rd16(c->p + c->at);
    *tag = rd16(c->p + c->at + IAP2_CONTROL_TLV_TAG_OFFSET);
    *v = c->p + c->at + IAP2_CONTROL_TLV_HEADER_BYTES;
    *vn = length - IAP2_CONTROL_TLV_HEADER_BYTES;
    c->at += length;
    return 1;
}

int rgd_parse_update(const unsigned char *m, size_t n, struct rgd_update *out) {
    unsigned unknown = 0, tag = 0;
    const unsigned char *v = NULL;
    size_t vn = 0;
    memset(out, 0, sizeof(*out));
    if (!message_valid(m, n, IAP2_MSG_ROUTE_GUIDANCE_UPDATE)) {
        return -1;
    }
    struct tlv_cursor c = {m, n, IAP2_CONTROL_CSM_HEADER_BYTES};
    while (next_tlv(&c, &tag, &v, &vn)) {
        switch (tag) {
        case IAP2_RGD_UPDATE_COMPONENT:
            read_u16_list(v, vn, out->component_ids, &out->component_count, RGD_MAX_COMPONENTS);
            out->present |= RGD_UPD_COMPONENT_IDS;
            break;
        case IAP2_RGD_UPDATE_ROUTE_STATE:
            if (vn >= RGD_U8_BYTES) {
                out->route_state = v[0];
                out->present |= RGD_UPD_ROUTE_STATE;
            }
            break;
        case IAP2_RGD_UPDATE_MANEUVER_STATE:
            if (vn >= RGD_U8_BYTES) {
                out->maneuver_state = v[0];
                out->present |= RGD_UPD_MANEUVER_STATE;
            }
            break;
        case IAP2_RGD_UPDATE_CURRENT_ROAD:
            copy_text(out->current_road, sizeof(out->current_road), v, vn);
            out->present |= RGD_UPD_CURRENT_ROAD;
            break;
        case IAP2_RGD_UPDATE_DESTINATION:
            copy_text(out->destination, sizeof(out->destination), v, vn);
            out->present |= RGD_UPD_DESTINATION;
            break;
        case IAP2_RGD_UPDATE_ETA:
            if (vn >= RGD_U64_BYTES) {
                out->eta = rd64(v);
                out->present |= RGD_UPD_ETA;
            }
            break;
        case IAP2_RGD_UPDATE_TIME_REMAINING:
            if (vn >= RGD_U64_BYTES) {
                out->time_remaining = rd64(v);
                out->present |= RGD_UPD_TIME_REMAINING;
            }
            break;
        case IAP2_RGD_UPDATE_DISTANCE_REMAINING:
            if (vn >= RGD_U32_BYTES) {
                out->distance_remaining = rd32(v);
                out->present |= RGD_UPD_DISTANCE_REMAINING;
            }
            break;
        case IAP2_RGD_UPDATE_DISTANCE_STRING:
            copy_text(out->distance_string, sizeof(out->distance_string), v, vn);
            out->present |= RGD_UPD_DISTANCE_STRING;
            break;
        case IAP2_RGD_UPDATE_DISTANCE_UNITS:
            if (vn >= RGD_U8_BYTES) {
                out->distance_units = v[0];
                out->present |= RGD_UPD_DISTANCE_UNITS;
            }
            break;
        case IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER:
            if (vn >= RGD_U32_BYTES) {
                out->dist_to_maneuver = rd32(v);
                out->present |= RGD_UPD_DIST_TO_MANEUVER;
            }
            break;
        case IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER_STRING:
            copy_text(out->dist_to_maneuver_string, sizeof(out->dist_to_maneuver_string), v, vn);
            out->present |= RGD_UPD_DIST_TO_MANEUVER_STR;
            break;
        case IAP2_RGD_UPDATE_DISTANCE_TO_MANEUVER_UNITS:
            if (vn >= RGD_U8_BYTES) {
                out->dist_to_maneuver_units = v[0];
                out->present |= RGD_UPD_DIST_TO_MANEUVER_UNITS;
            }
            break;
        case IAP2_RGD_UPDATE_MANEUVER_COUNT:
            if (vn >= RGD_U16_BYTES) {
                out->maneuver_count = (uint16_t)rd16(v);
                out->present |= RGD_UPD_MANEUVER_COUNT;
            }
            break;
        case IAP2_RGD_UPDATE_MANEUVER_LIST:
            read_u16_list(v, vn, out->maneuver_list, &out->maneuver_list_count,
                          RGD_MAX_MANEUVER_LIST);
            out->present |= RGD_UPD_MANEUVER_LIST;
            break;
        case IAP2_RGD_UPDATE_SHOWN_IN_APP:
            if (vn >= RGD_U8_BYTES) {
                out->shown_in_app = v[0];
                out->present |= RGD_UPD_SHOWN_IN_APP;
            }
            break;
        case IAP2_RGD_UPDATE_LANE_INDEX:
            if (vn >= RGD_U16_BYTES) {
                out->lane_index = (uint16_t)rd16(v);
                out->present |= RGD_UPD_LANE_INDEX;
            }
            break;
        case IAP2_RGD_UPDATE_LANE_TOTAL:
            if (vn >= RGD_U16_BYTES) {
                out->lane_total = (uint16_t)rd16(v);
                out->present |= RGD_UPD_LANE_TOTAL;
            }
            break;
        case IAP2_RGD_UPDATE_LANE_SHOWING:
            if (vn >= RGD_U8_BYTES) {
                out->lane_showing = v[0];
                out->present |= RGD_UPD_LANE_SHOWING;
            }
            break;
        case IAP2_RGD_UPDATE_SOURCE_NAME:
            copy_text(out->source_name, sizeof(out->source_name), v, vn);
            out->present |= RGD_UPD_SOURCE_NAME;
            break;
        case IAP2_RGD_UPDATE_SOURCE_SUPPORTS_RG:
            if (vn >= RGD_U8_BYTES) {
                out->source_supports_rg = v[0];
                out->present |= RGD_UPD_SOURCE_SUPPORTS_RG;
            }
            break;
        default:
            if (tag < IAP2_RGD_UPDATE_IGNORED_FIRST || tag > IAP2_RGD_UPDATE_IGNORED_LAST) {
                ++unknown;
            }
            break;
        }
    }
    return (int)unknown;
}

int rgd_parse_maneuver(const unsigned char *m, size_t n, struct rgd_maneuver *out) {
    unsigned unknown = 0, tag = 0;
    const unsigned char *v = NULL;
    size_t vn = 0;
    memset(out, 0, sizeof(*out));
    if (!message_valid(m, n, IAP2_MSG_ROUTE_GUIDANCE_MANEUVER_UPDATE)) {
        return -1;
    }
    struct tlv_cursor c = {m, n, IAP2_CONTROL_CSM_HEADER_BYTES};
    while (next_tlv(&c, &tag, &v, &vn)) {
        switch (tag) {
        case IAP2_RGD_MANEUVER_COMPONENT:
            read_u16_list(v, vn, out->component_ids, &out->component_count, RGD_MAX_COMPONENTS);
            out->present |= RGD_MAN_COMPONENT_IDS;
            break;
        case IAP2_RGD_MANEUVER_INDEX:
            if (vn >= RGD_U16_BYTES) {
                out->index = (uint16_t)rd16(v);
                out->present |= RGD_MAN_INDEX;
            }
            break;
        case IAP2_RGD_MANEUVER_DESCRIPTION:
            copy_text(out->description, sizeof(out->description), v, vn);
            out->present |= RGD_MAN_DESCRIPTION;
            break;
        case IAP2_RGD_MANEUVER_TYPE:
            if (vn >= RGD_U8_BYTES) {
                out->type = v[0];
                out->present |= RGD_MAN_TYPE;
            }
            break;
        case IAP2_RGD_MANEUVER_AFTER_ROAD:
            copy_text(out->after_road, sizeof(out->after_road), v, vn);
            out->present |= RGD_MAN_AFTER_ROAD;
            break;
        case IAP2_RGD_MANEUVER_DISTANCE_BETWEEN:
            if (vn >= RGD_U32_BYTES) {
                out->distance_between = rd32(v);
                out->present |= RGD_MAN_DISTANCE_BETWEEN;
            }
            break;
        case IAP2_RGD_MANEUVER_DISTANCE_STRING:
            copy_text(out->distance_string, sizeof(out->distance_string), v, vn);
            out->present |= RGD_MAN_DISTANCE_STRING;
            break;
        case IAP2_RGD_MANEUVER_DISTANCE_UNITS:
            if (vn >= RGD_U8_BYTES) {
                out->distance_units = v[0];
                out->present |= RGD_MAN_DISTANCE_UNITS;
            }
            break;
        case IAP2_RGD_MANEUVER_DRIVING_SIDE:
            if (vn >= RGD_U8_BYTES) {
                out->driving_side = v[0];
                out->present |= RGD_MAN_DRIVING_SIDE;
            }
            break;
        case IAP2_RGD_MANEUVER_JUNCTION_TYPE:
            if (vn >= RGD_U8_BYTES) {
                out->junction_type = v[0];
                out->present |= RGD_MAN_JUNCTION_TYPE;
            }
            break;
        case IAP2_RGD_MANEUVER_JUNCTION_ANGLE:
            /* Repeated TLV: one angle per instance, accumulated. */
            for (size_t i = 0;
                 i + RGD_U16_BYTES <= vn && out->junction_angle_count < RGD_MAX_JUNCTION_ANGLES;
                 i += RGD_U16_BYTES) {
                out->junction_angles[out->junction_angle_count++] = (int16_t)rd16(v + i);
            }
            out->present |= RGD_MAN_JUNCTION_ANGLES;
            break;
        case IAP2_RGD_MANEUVER_EXIT_ANGLE:
            if (vn >= RGD_U16_BYTES) {
                out->exit_angle = (int16_t)rd16(v);
                out->present |= RGD_MAN_EXIT_ANGLE;
            }
            break;
        case IAP2_RGD_MANEUVER_LINKED_LANE_GUIDANCE:
            /* Lane events are keyed by their own index (0x5201/0x5204); the
             * per-maneuver link is not needed by the consumer. */
            break;
        case IAP2_RGD_MANEUVER_EXIT_INFO:
            out->exit_info_bytes = (uint16_t)vn;
            copy_printable(out->exit_info, sizeof(out->exit_info), v, vn);
            out->present |= RGD_MAN_EXIT_INFO;
            break;
        default:
            ++unknown; /* forward-compatible */
            break;
        }
    }
    /* Preserve wire presence. Presentation fallbacks must not manufacture an
     * explicit phone angle for map matching or diagnostic logs. */
    return (int)unknown;
}

int rgd_parse_lane_guidance(const unsigned char *m, size_t n, struct rgd_lane_guidance *out) {
    unsigned unknown = 0, tag = 0;
    const unsigned char *v = NULL;
    size_t vn = 0;
    memset(out, 0, sizeof(*out));
    if (!message_valid(m, n, IAP2_MSG_LANE_GUIDANCE_UPDATE)) {
        return -1;
    }
    out->complete = 1;
    struct tlv_cursor c = {m, n, IAP2_CONTROL_CSM_HEADER_BYTES};
    while (next_tlv(&c, &tag, &v, &vn)) {
        switch (tag) {
        case IAP2_RGD_LANE_COMPONENT:
            read_u16_list(v, vn, out->component_ids, &out->component_count, RGD_MAX_COMPONENTS);
            out->present |= RGD_LANE_COMPONENT_IDS;
            break;
        case IAP2_RGD_LANE_INDEX:
            if (vn >= RGD_U16_BYTES) {
                out->index = (uint16_t)rd16(v);
                out->present |= RGD_LANE_GUIDANCE_INDEX;
            } else if (vn >= RGD_U8_BYTES) {
                out->index = v[0];
                out->present |= RGD_LANE_GUIDANCE_INDEX;
            }
            break;
        case IAP2_RGD_LANE_INFORMATION:
            out->present |= RGD_LANE_INFORMATIONS;
            if (out->lane_count < RGD_MAX_LANES) {
                out->lane_count = (uint8_t)(out->lane_count +
                                            parse_lane_information(
                                                v, vn, out->lanes + out->lane_count,
                                                RGD_MAX_LANES - out->lane_count, &out->complete));
            } else if (vn) {
                out->complete = 0;
            }
            break;
        case IAP2_RGD_LANE_DESCRIPTION:
            copy_text(out->description, sizeof(out->description), v, vn);
            out->present |= RGD_LANE_GUIDANCE_DESC;
            break;
        default:
            ++unknown; /* forward-compatible */
            break;
        }
    }
    return (int)unknown;
}
