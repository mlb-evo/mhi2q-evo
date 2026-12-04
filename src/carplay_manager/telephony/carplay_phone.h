#ifndef CM_CARPLAY_PHONE_H
#define CM_CARPLAY_PHONE_H
#include <stddef.h>
struct carplay_phone;
struct iap2_phone_state;
typedef void (*carplay_phone_publish_fn)(void *, unsigned type, const char *, size_t);
struct carplay_phone *carplay_phone_start(carplay_phone_publish_fn, void *context);
void carplay_phone_stop(struct carplay_phone *);
void carplay_phone_reset(struct carplay_phone *);
void carplay_phone_update(struct carplay_phone *, const struct iap2_phone_state *);
void carplay_phone_receive_lists(struct carplay_phone *, const unsigned char *, size_t);
size_t carplay_phone_command(const unsigned char *, size_t, unsigned char *, size_t);
#endif
