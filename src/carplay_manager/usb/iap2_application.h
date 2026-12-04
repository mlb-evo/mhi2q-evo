#ifndef CM_USB_IAP2_APPLICATION_H
#define CM_USB_IAP2_APPLICATION_H
#include "worker_ipc.h"
#include "../iap2/iap2_scheduler.h"
#include "../profile/modes.h"
#include "../iap2/iap2_application_router.h"
#include "../vehicle_session.h"
struct dsicarplay_provider;
struct carplay_coverart;
struct carplay_cluster;
struct cm_usb_iap2_application {
    struct cm_vehicle_session vehicle;
    struct dsicarplay_provider *provider;
    struct carplay_coverart *artwork;
    struct carplay_cluster *cluster;
    struct iap2_app_router app;
    int fd;
    struct iap2_scheduler scheduler;
    unsigned hello, connected, file_session, rejected;
    unsigned next_token, pending_token, dispatched;
    struct cua_message outgoing;
    uint64_t epoch, deadline;
    uint64_t diagnostic_now, diagnostic_report_at, diagnostic_tick_max_ms;
    uint64_t ipc_received, last_ipc_ms, np_received, last_np_ms;
    uint64_t np_rejected, np_applied, np_dsi_accepted, np_dsi_failed;
};
int cm_usb_iap2_application_start(struct cm_usb_iap2_application *, int fd,
                                  struct dsicarplay_provider *, uint64_t now);
int cm_usb_iap2_application_tick(struct cm_usb_iap2_application *, uint64_t now);
void cm_usb_iap2_application_stop(struct cm_usb_iap2_application *);
int cm_usb_iap2_application_busy(const struct cm_usb_iap2_application *, uint64_t now);
#endif
