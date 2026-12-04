#ifndef CARPLAY_COVERART_H
#define CARPLAY_COVERART_H
#include <stddef.h>
#include <stdint.h>
#include "../../common/iap2/iap2_file_transfer.h"
struct dsicarplay_provider;
struct carplay_coverart;
/* One parent transport adapter owns the worker for its entire process lifetime. */
struct carplay_coverart *carplay_coverart_start(struct dsicarplay_provider *);
void carplay_coverart_data(void *, unsigned session, const unsigned char *, size_t);
int carplay_coverart_reply(void *, unsigned *session, unsigned char[IAP2_FILE_HEADER_BYTES]);
void carplay_coverart_begin(struct carplay_coverart *, uint64_t epoch);
void carplay_coverart_reset(struct carplay_coverart *);
void carplay_coverart_stop(struct carplay_coverart *);
#endif
