#include "iap2_control_codec.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <string.h>

static int iap2_control_text_valid(struct iap2_control_text t, size_t max) {
    size_t i = 0;
    if (!t.data || !t.size || t.size > max)
        return 0;
    while (i < t.size) {
        unsigned c = t.data[i++], need, min, code;
        if (!c)
            return 0;
        if (c < 128)
            continue;
        if (c >= 0xc2 && c <= 0xdf) {
            need = 1;
            min = 0x80;
            code = c & 31;
        } else if (c >= 0xe0 && c <= 0xef) {
            need = 2;
            min = 0x800;
            code = c & 15;
        } else if (c >= 0xf0 && c <= 0xf4) {
            need = 3;
            min = 0x10000;
            code = c & 7;
        } else
            return 0;
        if (need > t.size - i)
            return 0;
        while (need--) {
            c = t.data[i++];
            if ((c & 0xc0) != 0x80)
                return 0;
            code = (code << 6) | (c & 63);
        }
        if (code < min || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            return 0;
    }
    return 1;
}
static int iap2_control_address_valid(struct iap2_control_text t) {
    char text[46];
    unsigned char b[16];
    unsigned i, any = 0;
    if (!iap2_control_text_valid(t, 45))
        return 0;
    memcpy(text, t.data, t.size);
    text[t.size] = 0;
    if (inet_pton(AF_INET, text, b) == 1)
        return (b[0] || b[1] || b[2] || b[3]) && b[0] != 127 && b[0] < 224;
    if (inet_pton(AF_INET6, text, b) != 1 || b[0] == 255)
        return 0;
    for (i = 0; i < 15; i++)
        any |= b[i];
    if (!any && b[15] <= 1)
        return 0;
    /* Reject mapped IPv4 to avoid bypassing the IPv4 restrictions. */
    any = 0;
    for (i = 0; i < 10; i++)
        any |= b[i];
    return any || b[10] != 255 || b[11] != 255;
}
static void iap2_control_write_u16(unsigned char *p, unsigned n) {
    p[0] = (unsigned char)(n >> 8);
    p[1] = (unsigned char)n;
}
static unsigned iap2_control_read_u16(const unsigned char *p) {
    return (unsigned)p[0] << 8 | p[1];
}
int iap2_control_decode_wifi(const unsigned char *p, size_t n,
                             struct iap2_control_endpoint *endpoint) {
    struct iap2_control_endpoint candidate;
    unsigned seen = 0;
    size_t at = IAP2_CONTROL_CSM_HEADER_BYTES;
    unsigned char check[IAP2_CONTROL_MAX_FRAME];
    if (!p || !endpoint || n < at || n > IAP2_CONTROL_MAX_FRAME || p[0] != '@' || p[1] != '@' ||
        iap2_control_read_u16(p + 2) != n ||
        iap2_control_read_u16(p + IAP2_CONTROL_CSM_MESSAGE_ID_OFFSET) != IAP2_CONTROL_WIFI_RESPONSE)
        return 0;
    candidate = *endpoint;
    while (at < n) {
        unsigned size, tag;
        size_t bytes;
        const unsigned char *value;
        if (n - at < IAP2_CONTROL_TLV_HEADER_BYTES)
            return 0;
        size = iap2_control_read_u16(p + at);
        tag = iap2_control_read_u16(p + at + sizeof(uint16_t));
        if (size < IAP2_CONTROL_TLV_HEADER_BYTES || size > n - at || tag < IAP2_CONTROL_WIFI_SSID ||
            tag > IAP2_CONTROL_WIFI_CHANNEL || (seen & (1u << tag)))
            return 0;
        seen |= 1u << tag;
        bytes = size - IAP2_CONTROL_TLV_HEADER_BYTES;
        value = p + at + IAP2_CONTROL_TLV_HEADER_BYTES;
        if (tag == IAP2_CONTROL_WIFI_SSID || tag == IAP2_CONTROL_WIFI_PASSPHRASE) {
            struct iap2_control_text *text =
                tag == IAP2_CONTROL_WIFI_SSID ? &candidate.ssid : &candidate.passphrase;
            if (!bytes || value[bytes - 1])
                return 0;
            text->data = value;
            text->size = bytes - 1;
        } else {
            if (bytes != sizeof(unsigned char))
                return 0;
            if (tag == IAP2_CONTROL_WIFI_SECURITY) {
                if (*value != IAP2_CONTROL_SECURITY_WPA_WPA2)
                    return 0;
            } else
                candidate.channel = *value;
        }
        at += size;
    }
    if (seen != ((1u << IAP2_CONTROL_WIFI_SSID) | (1u << IAP2_CONTROL_WIFI_PASSPHRASE) |
                 (1u << IAP2_CONTROL_WIFI_SECURITY) | (1u << IAP2_CONTROL_WIFI_CHANNEL)) ||
        !iap2_control_encode(IAP2_CONTROL_WIFI_RESPONSE, &candidate, check, sizeof(check)))
        return 0;
    *endpoint = candidate;
    return 1;
}
static size_t iap2_control_write_parameter(unsigned char *p, unsigned tag, const void *data,
                                           size_t n) {
    iap2_control_write_u16(p, (unsigned)n + IAP2_CONTROL_TLV_HEADER_BYTES);
    iap2_control_write_u16(p + 2, tag);
    if (n)
        memcpy(p + IAP2_CONTROL_TLV_HEADER_BYTES, data, n);
    return n + IAP2_CONTROL_TLV_HEADER_BYTES;
}
static size_t iap2_control_write_string_parameter(unsigned char *p, unsigned tag,
                                                  struct iap2_control_text text) {
    size_t n = iap2_control_write_parameter(p, tag, text.data, text.size);
    p[n] = 0;
    iap2_control_write_u16(p, (unsigned)n + 1);
    return n + 1;
}
size_t iap2_control_encode(unsigned message, const struct iap2_control_endpoint *e,
                           unsigned char *out, size_t capacity) {
    unsigned char b[IAP2_CONTROL_MAX_FRAME], v[4];
    size_t n = IAP2_CONTROL_CSM_HEADER_BYTES, start, i;
    if (!out)
        return 0;
    memset(out, 0, capacity);
    if (!e || (message != IAP2_CONTROL_WIFI_RESPONSE && message != IAP2_CONTROL_CARPLAY_START) ||
        !iap2_control_text_valid(e->ssid, IAP2_CONTROL_SSID_MAX_BYTES) ||
        !iap2_control_text_valid(e->passphrase, IAP2_CONTROL_PASSPHRASE_MAX_BYTES) ||
        e->passphrase.size < IAP2_CONTROL_PASSPHRASE_MIN_BYTES || !e->channel || e->channel > 255)
        return 0;
    for (i = 0; i < e->passphrase.size; i++)
        if (e->passphrase.data[i] > 127)
            return 0;
    if (message == IAP2_CONTROL_CARPLAY_START) {
        if (!e->port || e->port > 65535 || !e->address_count ||
            e->address_count > IAP2_CONTROL_MAX_ADDRESSES ||
            !iap2_control_text_valid(e->device_id, 128) ||
            !iap2_control_text_valid(e->public_key, 128) ||
            !iap2_control_text_valid(e->source_version, 64))
            return 0;
        for (i = 0; i < e->address_count; i++)
            if (!iap2_control_address_valid(e->addresses[i]))
                return 0;
        start = n;
        n += IAP2_CONTROL_TLV_HEADER_BYTES;
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_WIRELESS_SSID, e->ssid);
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_WIRELESS_PASSPHRASE,
                                                 e->passphrase);
        v[0] = (unsigned char)e->channel;
        n += iap2_control_write_parameter(b + n, IAP2_CONTROL_WIRELESS_CHANNEL, v, 1);
        for (i = 0; i < e->address_count; i++)
            n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_WIRELESS_ADDRESS,
                                                     e->addresses[i]);
        v[0] = IAP2_CONTROL_SECURITY_WPA_WPA2;
        n += iap2_control_write_parameter(b + n, IAP2_CONTROL_WIRELESS_SECURITY, v, 1);
        iap2_control_write_u16(b + start, (unsigned)(n - start));
        iap2_control_write_u16(b + start + 2, IAP2_CONTROL_START_WIRELESS);
        v[0] = v[1] = 0;
        iap2_control_write_u16(v + 2, e->port);
        n += iap2_control_write_parameter(b + n, IAP2_CONTROL_START_PORT, v, 4);
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_START_DEVICE_ID, e->device_id);
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_START_PUBLIC_KEY,
                                                 e->public_key);
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_START_SOURCE_VERSION,
                                                 e->source_version);
    } else {
        n += iap2_control_write_string_parameter(b + n, IAP2_CONTROL_WIFI_SSID, e->ssid);
        n +=
            iap2_control_write_string_parameter(b + n, IAP2_CONTROL_WIFI_PASSPHRASE, e->passphrase);
        v[0] = IAP2_CONTROL_SECURITY_WPA_WPA2;
        n += iap2_control_write_parameter(b + n, IAP2_CONTROL_WIFI_SECURITY, v, 1);
        v[0] = (unsigned char)e->channel;
        n += iap2_control_write_parameter(b + n, IAP2_CONTROL_WIFI_CHANNEL, v, 1);
    }
    /* Validated field maxima bound the largest frame to 768 bytes. */
    if (n > capacity)
        return 0;
    b[0] = b[1] = '@';
    iap2_control_write_u16(b + 2, (unsigned)n);
    iap2_control_write_u16(b + 4, message);
    memcpy(out, b, n);
    return n;
}
