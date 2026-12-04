#ifndef VS_RECEIVER_H
#define VS_RECEIVER_H
#include <stdint.h>
typedef struct VSReceiver VSReceiver;
VSReceiver *vs_receiver_open(void);
void vs_receiver_close(VSReceiver *);
/* Transient roller burst; checks the cluster epoch under its teardown lock. */
int vs_receiver_zoom(void *, uint64_t epoch, int steps);
/* Epoch is nonzero only with a connected phone. No endpoint-file discovery. */
uint64_t vs_receiver_active_epoch(VSReceiver *);
/* Valid AVC video owner, independent of transport; not a GPU presentation counter. */
uint64_t vs_receiver_video_epoch(VSReceiver *);
/* Valid native cluster owner: wireless or explicit-peer wired AES.
 * Legacy wildcard USB requests still require Java connection state. */
uint64_t vs_receiver_presentation_epoch(VSReceiver *);
/* BT splash owner or accepted native type111 SETUP; independent of frame readiness. */
int vs_receiver_splash_active(VSReceiver *);
/* Graphical main owner only; false for cluster or a disabled main receiver. */
int vs_receiver_main_presenting(VSReceiver *);
/* Creates a private APV1 socketpair; consumes server end internally. */
int vs_receiver_attach_decoder(VSReceiver *, uint64_t epoch);
#endif
