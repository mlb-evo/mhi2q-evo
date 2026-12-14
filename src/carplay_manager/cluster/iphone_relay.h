#ifndef CP_IPHONE_RELAY_H
#define CP_IPHONE_RELAY_H
#include "../airplay/playback_reply.h"
struct iphone_relay;
enum { IPHONE_LOCAL_URL = 128 };
int iphone_streaming(const struct bp_view *, unsigned, const unsigned char *, size_t);
struct iphone_relay *iphone_open(const unsigned char *, size_t, char[IPHONE_LOCAL_URL]);
void iphone_close(struct iphone_relay **);
void iphone_tick(struct iphone_relay *, uint64_t);
size_t iphone_request(struct iphone_relay *, const struct ap_playback_scalar *, unsigned char *,
                      size_t);
unsigned iphone_response(struct iphone_relay *, const struct bp_view *);
#endif
