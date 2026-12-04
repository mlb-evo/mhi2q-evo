#ifndef CM_USB_RUNTIME_H
#define CM_USB_RUNTIME_H
struct cm_manager;
struct dsicarplay_provider;
struct cm_usb_runtime;
/* Parent-owned wired sockets share the manager's existing native provider.
 * The USB worker owns driver/iAP2/MFi and ACK/retry state; the parent owns
 * application subscriptions, metadata, media requests and artwork publication. */
struct cm_usb_runtime *cm_usb_runtime_create(struct cm_manager *, struct dsicarplay_provider *);
void cm_usb_runtime_close(struct cm_usb_runtime **);
#endif
