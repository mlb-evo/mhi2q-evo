#include "carplay_bt_bootstrap.h"
#include "utf8.h"
#include <string.h>
static void put16(unsigned char *p, unsigned value) {
    p[0] = value >> CP_BT_OCTET_BITS;
    p[1] = value;
}
static unsigned get16(const unsigned char *p) {
    return (unsigned)p[0] << CP_BT_OCTET_BITS | p[1];
}
static void put64(unsigned char *p, uint64_t value) {
    for (unsigned i = 0; i < sizeof(value); ++i)
        p[sizeof(value) - 1 - i] = (unsigned char)(value >> (i * CP_BT_OCTET_BITS));
}
static uint64_t get64(const unsigned char *p) {
    uint64_t value = 0;
    for (unsigned i = 0; i < sizeof(value); ++i)
        value = value << CP_BT_OCTET_BITS | p[i];
    return value;
}
static int nonzero(const unsigned char *p, size_t size) {
    unsigned value = 0;
    for (size_t i = 0; i < size; ++i)
        value |= p[i];
    return value != 0;
}
int cp_bt_listener_valid(const struct cp_bt_listener *l, unsigned ready) {
    if (!l || ready > 1 || l->pid <= 1 || l->pid > INT32_MAX || !l->launch)
        return 0;
    return ready ? l->port && l->port <= CP_BT_PORT_MAX &&
                       nonzero(l->public_key, sizeof(l->public_key))
                 : !l->port && !nonzero(l->public_key, sizeof(l->public_key));
}
int cp_bt_listener_same(const struct cp_bt_listener *a, const struct cp_bt_listener *b) {
    return a && b && a->pid == b->pid && a->launch == b->launch && a->port == b->port &&
           !memcmp(a->public_key, b->public_key, sizeof(a->public_key));
}
int cp_bt_listener_transition(const struct cp_bt_listener *previous, unsigned was_ready,
                              const struct cp_bt_listener *next, unsigned ready) {
    if (!previous || !cp_bt_listener_valid(next, ready) || next->launch < previous->launch)
        return 0;
    if (next->launch > previous->launch)
        return 1;
    return previous->pid == next->pid && !(ready && !was_ready) &&
           (!ready || cp_bt_listener_same(previous, next));
}
int cp_bt_bootstrap_valid(const struct cp_bt_bootstrap *b) {
    if (!b || !b->serial_size ||
        b->serial_size > sizeof(b->serial) || b->name_size > sizeof(b->name) ||
        memchr(b->serial, 0, b->serial_size) || memchr(b->name, 0, b->name_size) ||
        !wcp_utf8_valid(b->name, b->name_size) || !nonzero(b->ip, sizeof(b->ip)) ||
        !nonzero(b->device, sizeof(b->device)) || !nonzero(b->address, sizeof(b->address)))
        return 0;
    for (size_t i = 0; i < sizeof(b->token); ++i)
        if (!((b->token[i] >= '0' && b->token[i] <= '9') ||
              (b->token[i] >= 'a' && b->token[i] <= 'f')))
            return 0;
    return 1;
}
size_t cp_bt_encode(const struct cp_bt_message *m, unsigned char *out, size_t capacity) {
    if (!m || !out || !m->generation || !m->sequence ||
        (m->opcode != CP_BT_OFFER && m->opcode != CP_BT_HEARTBEAT && m->opcode != CP_BT_ACCEPTED &&
         m->opcode != CP_BT_LISTENING && m->opcode != CP_BT_WITHDRAWN))
        return 0;
    size_t size = CP_BT_HEADER_BYTES;
    if (m->opcode == CP_BT_OFFER) {
        if (!cp_bt_bootstrap_valid(&m->bootstrap))
            return 0;
        size = CP_BT_SERIAL_OFFSET + m->bootstrap.serial_size + m->bootstrap.name_size;
    }
    if (m->opcode == CP_BT_LISTENING || m->opcode == CP_BT_WITHDRAWN) {
        if (!cp_bt_listener_valid(&m->listener, m->opcode == CP_BT_LISTENING))
            return 0;
        size = CP_BT_LISTENER_WIRE_BYTES;
    }
    if (capacity < size)
        return 0;
    memset(out, 0, size);
    memcpy(out, CP_BT_MAGIC, CP_BT_MAGIC_BYTES);
    out[CP_BT_VERSION_OFFSET] = CP_BT_VERSION;
    out[CP_BT_OPCODE_OFFSET] = m->opcode;
    put64(out + CP_BT_GENERATION_OFFSET, m->generation);
    put64(out + CP_BT_SEQUENCE_OFFSET, m->sequence);
    if (m->opcode == CP_BT_OFFER) {
        const struct cp_bt_bootstrap *b = &m->bootstrap;
        put16(out + CP_BT_SERIAL_LENGTH_OFFSET, b->serial_size);
        put16(out + CP_BT_NAME_LENGTH_OFFSET, b->name_size);
        memcpy(out + CP_BT_TOKEN_OFFSET, b->token, sizeof(b->token));
        memcpy(out + CP_BT_IP_OFFSET, b->ip, sizeof(b->ip));
        memcpy(out + CP_BT_DEVICE_OFFSET, b->device, sizeof(b->device));
        memcpy(out + CP_BT_ADDRESS_OFFSET, b->address, sizeof(b->address));
        memcpy(out + CP_BT_SERIAL_OFFSET, b->serial, b->serial_size);
        memcpy(out + CP_BT_SERIAL_OFFSET + b->serial_size, b->name, b->name_size);
    }
    if (m->opcode == CP_BT_LISTENING || m->opcode == CP_BT_WITHDRAWN) {
        const struct cp_bt_listener *l = &m->listener;
        for (unsigned i = 0; i < CP_BT_PID_BYTES; ++i)
            out[CP_BT_LISTENER_PID_OFFSET + i] =
                (unsigned char)(l->pid >> ((CP_BT_PID_BYTES - 1 - i) * CP_BT_OCTET_BITS));
        put64(out + CP_BT_LISTENER_LAUNCH_OFFSET, l->launch);
        put16(out + CP_BT_LISTENER_PORT_OFFSET, l->port);
        memcpy(out + CP_BT_LISTENER_KEY_OFFSET, l->public_key, sizeof(l->public_key));
    }
    return size;
}
int cp_bt_decode(const unsigned char *in, size_t size, struct cp_bt_message *out,
                 size_t *consumed) {
    if (!in || !out || !consumed)
        return CP_BT_INVALID;
    if (size < CP_BT_HEADER_BYTES)
        return CP_BT_INCOMPLETE;
    struct cp_bt_message m;
    memset(&m, 0, sizeof(m));
    m.opcode = in[CP_BT_OPCODE_OFFSET];
    m.generation = get64(in + CP_BT_GENERATION_OFFSET);
    m.sequence = get64(in + CP_BT_SEQUENCE_OFFSET);
    m.bootstrap.serial_size = get16(in + CP_BT_SERIAL_LENGTH_OFFSET);
    m.bootstrap.name_size = get16(in + CP_BT_NAME_LENGTH_OFFSET);
    if (memcmp(in, CP_BT_MAGIC, CP_BT_MAGIC_BYTES) || in[CP_BT_VERSION_OFFSET] != CP_BT_VERSION ||
        !m.generation || !m.sequence ||
        (m.opcode != CP_BT_OFFER && m.opcode != CP_BT_HEARTBEAT && m.opcode != CP_BT_ACCEPTED &&
         m.opcode != CP_BT_LISTENING && m.opcode != CP_BT_WITHDRAWN) ||
        m.bootstrap.serial_size > CP_BT_SERIAL_MAX_BYTES ||
        m.bootstrap.name_size > CP_BT_NAME_MAX_BYTES)
        return CP_BT_INVALID;
    size_t frame = CP_BT_HEADER_BYTES;
    if (m.opcode == CP_BT_OFFER) {
        if (!m.bootstrap.serial_size)
            return CP_BT_INVALID;
        frame = CP_BT_SERIAL_OFFSET + m.bootstrap.serial_size + m.bootstrap.name_size;
        if (size < frame)
            return CP_BT_INCOMPLETE;
        memcpy(m.bootstrap.token, in + CP_BT_TOKEN_OFFSET, sizeof(m.bootstrap.token));
        memcpy(m.bootstrap.ip, in + CP_BT_IP_OFFSET, sizeof(m.bootstrap.ip));
        memcpy(m.bootstrap.device, in + CP_BT_DEVICE_OFFSET, sizeof(m.bootstrap.device));
        memcpy(m.bootstrap.address, in + CP_BT_ADDRESS_OFFSET, sizeof(m.bootstrap.address));
        memcpy(m.bootstrap.serial, in + CP_BT_SERIAL_OFFSET, m.bootstrap.serial_size);
        memcpy(m.bootstrap.name, in + CP_BT_SERIAL_OFFSET + m.bootstrap.serial_size,
               m.bootstrap.name_size);
        if (!cp_bt_bootstrap_valid(&m.bootstrap))
            return CP_BT_INVALID;
    } else if (m.bootstrap.serial_size || m.bootstrap.name_size)
        return CP_BT_INVALID;
    if (m.opcode == CP_BT_LISTENING || m.opcode == CP_BT_WITHDRAWN) {
        frame = CP_BT_LISTENER_WIRE_BYTES;
        if (size < frame)
            return CP_BT_INCOMPLETE;
        for (unsigned i = 0; i < CP_BT_PID_BYTES; ++i)
            m.listener.pid =
                (m.listener.pid << CP_BT_OCTET_BITS) | in[CP_BT_LISTENER_PID_OFFSET + i];
        m.listener.launch = get64(in + CP_BT_LISTENER_LAUNCH_OFFSET);
        m.listener.port = get16(in + CP_BT_LISTENER_PORT_OFFSET);
        memcpy(m.listener.public_key, in + CP_BT_LISTENER_KEY_OFFSET,
               sizeof(m.listener.public_key));
        if (!cp_bt_listener_valid(&m.listener, m.opcode == CP_BT_LISTENING))
            return CP_BT_INVALID;
    }
    *out = m;
    *consumed = frame;
    return CP_BT_COMPLETE;
}
