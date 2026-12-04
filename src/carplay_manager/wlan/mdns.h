#ifndef WLAN_MDNS_H
#define WLAN_MDNS_H
#include <stdint.h>
#include <netinet/in.h>
#include <sys/select.h>
struct wm_client;
/* Owns DNS-SD registrations and only the foreground daemon child it starts.
 * No multicast sockets or DNS packet encoding in the receiver. */
struct wm_client *wm_open(struct in_addr address, unsigned port, const char *device_id,
                          const char *pairing_id, const unsigned char pk[32]);
void wm_tick(struct wm_client *, int authorised, uint64_t now_ms);
int wm_select(struct wm_client *, fd_set *, int *max_fd);
void wm_process(struct wm_client *, const fd_set *);
int wm_control_configure(struct wm_client *, const char *gate, const char *token,
                         const char *device);
void wm_control_tick(struct wm_client *, int authorised, int busy, uint64_t now);
void wm_control_select(struct wm_client *, fd_set *, fd_set *, int *);
void wm_control_process(struct wm_client *, const fd_set *, const fd_set *, int busy);
void wm_close(struct wm_client *);
#endif
